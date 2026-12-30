#define _GNU_SOURCE
#include "runtime.h"
#include "dcx_check.h"
#include "../gpu/bbnet.h"
#include "save_policy.h"
#include "runtime_savecommit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#ifndef _WIN32
#include <pthread.h>
#endif
#include <unistd.h>
#include <sys/stat.h>
#ifdef _WIN32
typedef struct _stat64 HostStat;
#define host_stat _stat64
#define host_fstat _fstat64
#define lseek _lseeki64
#else
typedef struct stat HostStat;
#define host_stat stat
#define host_fstat fstat
#endif
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
#define MAX_FILES 1024
#define MAX_MOUNTS 64

typedef struct { int64_t sec, nsec; } GuestTimespec;
typedef struct {
    uint32_t dev, ino;
    uint16_t mode, nlink;
    uint32_t uid, gid, rdev;
    GuestTimespec atime, mtime, ctime;
    int64_t size, blocks;
    uint32_t blksize, flags, gen;
    int32_t lspare;
    GuestTimespec birthtime;
} GuestStat;
_Static_assert(sizeof(GuestStat)==120,"FreeBSD stat layout");

typedef struct { char *names; size_t count, *offsets; unsigned char *types; } Listing;
/* opened_ns/loader: a game file a resource loader thread opened (streaming statistics).
 * commit/temp/dirty: a save file written through its copy (open_for_commit); failed: the errno of the first write to
 * that copy that failed or stopped short (it never replaces the save then). */
typedef struct { int used, host, dirty, failed; Listing *dir; size_t position; uint64_t opened_ns; int loader; char path[512]; char *commit, *temp; } File;
typedef struct { char guest[64]; char host[512]; } Mount;
static File files[MAX_FILES];
static Mount mounts[MAX_MOUNTS];
static size_t mount_count, opens, reads, writes, missing;
static uint64_t bytes_read, read_ns; /* read_ns: wall time inside the host read calls (visy BB_LOAD_TRACE) */
/* The newest opens (guest path, host clock), for the loading screen watchdog's report (BB_LOAD_TRACE): a file
 * opened again and again with nothing read is what a stuck load shows. Filled under `lock` at every open. */
#define OPEN_RING 256
static struct { char path[120]; uint64_t ns; } open_ring[OPEN_RING];
static unsigned open_ring_next;
static HostMutex lock=HOST_MUTEX_INIT;

static int save_path(const char *p) { return p && !strncmp(p,"/savedata",9); }
/* Save activity for the backups (save_policy.h): bumped by every change under /savedataN. */
static uint64_t save_generation;
static int pending_save_commits;
static void save_changed(void) { __atomic_add_fetch(&save_generation,1,__ATOMIC_SEQ_CST); }
static int temp_name(const char *name) {
    size_t n=strlen(name);
    return n>6 && !strcmp(name+n-6,".bbtmp");
}
/* Copies left by a crash (none of them open): removed when their directory is mounted. */
static void remove_stale_temps(const char *dir,int depth) {
    DIR *d=opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e=readdir(d));) {
        if (e->d_name[0]=='.') continue;
        char path[1024];
        if ((size_t)snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)>=sizeof(path)) continue;
        if (temp_name(e->d_name)) {
            int open_now=0;
            for (int i=3;i<MAX_FILES;++i) if (files[i].used && files[i].temp && !strcmp(files[i].temp,path)) open_now=1;
            if (runtime_savecommit_owns_temp(path)) open_now=1;
            if (!open_now && !unlink(path)) printf("Runtime: removed %s (a save interrupted earlier; the file it would have replaced is intact)\n",path);
        } else if (depth<4) {
#ifdef _WIN32
            struct _stat64 st; /* no d_type in MinGW's dirent */
            if (!_stat64(path,&st) && S_ISDIR(st.st_mode)) remove_stale_temps(path,depth+1);
#else
            if (e->d_type==DT_DIR) remove_stale_temps(path,depth+1);
#endif
        }
    }
    closedir(d);
}

int runtime_file_mount(const char *guest,const char *host) {
    host_lock(&lock);
    for (size_t i=0;i<mount_count;++i) if (!strcmp(mounts[i].guest,guest)) {
        snprintf(mounts[i].host,sizeof(mounts[i].host),"%s",host);
        host_unlock(&lock); return 0;
    }
    if (mount_count==MAX_MOUNTS || strlen(guest)>=64 || strlen(host)>=512) { host_unlock(&lock); return -1; }
    snprintf(mounts[mount_count].guest,64,"%s",guest);
    snprintf(mounts[mount_count].host,512,"%s",host);
    ++mount_count;
    if (save_path(guest)) remove_stale_temps(host,0);
    host_unlock(&lock);
    return 0;
}
void runtime_file_unmount(const char *guest) {
    host_lock(&lock);
    for (size_t i=0;i<mount_count;++i) if (!strcmp(mounts[i].guest,guest)) {
        mounts[i]=mounts[--mount_count]; break;
    }
    host_unlock(&lock);
}
static char user_root[512]="user";
void runtime_file_save_activity(uint64_t *generation,int *open_writes) {
    int n=0;
    host_lock(&lock);
    for (int i=3;i<MAX_FILES;++i) if (files[i].used && files[i].commit) ++n;
    host_unlock(&lock);
    n+=runtime_savecommit_pending();
    *generation=__atomic_load_n(&save_generation,__ATOMIC_SEQ_CST);
    *open_writes=n+__atomic_load_n(&pending_save_commits,__ATOMIC_SEQ_CST);
}
const char *runtime_file_user_dir(void) { return user_root; }
static void stream_configure(const char *app0);

typedef struct { char *key, *host; } ModFile;
static ModFile *mod_files;
static size_t mod_file_count;
static void fold_path(char *s) {
    for (; *s; ++s) *s=*s=='\\' ? '/' : (*s>='A' && *s<='Z') ? (char)(*s-'A'+'a') : *s;
}
static int mod_file_compare(const void *a,const void *b) {
    return strcmp(((const ModFile *)a)->key,((const ModFile *)b)->key);
}
static void mod_files_load(void) {
    const char *list=getenv("BB_MOD_FILES");
    FILE *f=list && *list ? fopen(list,"rb") : NULL;
    if (!f) return;
    char line[2048];
    size_t capacity=0;
    while (fgets(line,sizeof(line),f)) {
        line[strcspn(line,"\r\n")]=0;
        char *tab=strchr(line,'\t');
        if (!tab || tab==line || !tab[1]) continue;
        *tab=0;
        if (mod_file_count==capacity) {
            capacity=capacity ? capacity*2 : 256;
            ModFile *grown=realloc(mod_files,capacity*sizeof(*grown));
            if (!grown) break;
            mod_files=grown;
        }
        mod_files[mod_file_count].key=strdup(line);
        mod_files[mod_file_count].host=strdup(tab+1);
        if (!mod_files[mod_file_count].key || !mod_files[mod_file_count].host) break;
        fold_path(mod_files[mod_file_count].key);
        ++mod_file_count;
    }
    fclose(f);
    qsort(mod_files,mod_file_count,sizeof(*mod_files),mod_file_compare);
    printf("Runtime: %zu mod files read in place (%s)\n",mod_file_count,list);
}
static const char *mod_file_for(const char *guest) {
    if (!mod_file_count) return NULL;
    const char *rest=!strncmp(guest,"/app0/",6) ? guest+6 : !strncmp(guest,"/hostapp/",9) ? guest+9 : NULL;
    if (!rest || strlen(rest)>=1024) return NULL;
    char key[1024];
    snprintf(key,sizeof(key),"%s",rest);
    fold_path(key);
    const ModFile probe={key,NULL};
    const ModFile *found=bsearch(&probe,mod_files,mod_file_count,sizeof(*mod_files),mod_file_compare);
    return found ? found->host : NULL;
}
static void file_fixes_load(void) {
    const char *list=getenv("BB_FILE_FIXES");
    FILE *f=list && *list ? fopen(list,"rb") : NULL;
    if (!f) return;
    char line[2048],guest[1100];
    int mounted=0;
    while (fgets(line,sizeof(line),f)) {
        line[strcspn(line,"\r\n")]=0;
        char *tab=strchr(line,'\t');
        if (!tab || tab==line || !tab[1]) continue;
        *tab=0;
        snprintf(guest,sizeof(guest),"/app0/%s",line);
        if (!runtime_file_mount(guest,tab+1)) ++mounted;
        else printf("Runtime: the fixed %s cannot be mounted\n",line);
    }
    fclose(f);
    if (mounted) printf("Runtime: %d game files fixed (BB_FILE_FIXES)\n",mounted);
}
void runtime_file_configure(const char *app0,const char *user) {
    bbnet_configure(app0,user);
    char path[600];
    stream_configure(app0);
    mod_files_load();
    snprintf(user_root,sizeof(user_root),"%s",user);
    runtime_file_mount("/app0",app0);
    runtime_file_mount("/hostapp",app0);
    file_fixes_load();
    const char *writable[]={"temp0","download0","data"};
    mkdir(user,0755);
    snprintf(path,sizeof(path),"%s/.write-test",user);
    FILE *probe=fopen(path,"wb");
    if (probe) { fclose(probe); remove(path); }
    else printf("Saves: the saves folder %s cannot be written (%s): the game cannot create or keep "
                "saves. Pick another saves folder in the launcher%s\n",user,strerror(errno),
#ifdef _WIN32
                ", or allow bb-probe.exe in Windows Security > Ransomware protection > "
                "Controlled folder access"
#else
                ""
#endif
                );
    for (int i=0;i<3;++i) {
        snprintf(path,sizeof(path),"%s/%s",user,writable[i]);
        mkdir(path,0755);
        char guest[32]; snprintf(guest,sizeof(guest),"/%s",writable[i]);
        runtime_file_mount(guest,path);
    }
}
/* zstd081: set by the shim when a folder of converted game files is in use (bbport_zstd_files.cpp). Called for a path under
 * /app0 or /hostapp with the guest path after the mount ("/dvdroot_ps4/chr/x.dcx") and the host path made for it; it
 * may rewrite the host path to the converted file. */
int (*runtime_file_redirect)(const char *rest,char *host,size_t size)=NULL;
/* The converted copy of this file is damaged (a path of the game's): 1 = it was in use and is dropped, so the next open
 * finds the original; 0 = the original (or a mod's file) was read. Once per file. */
int (*runtime_file_redirect_drop)(const char *name)=NULL;
/* Resolve a guest path to a host path; returns 0 or a host errno. *converted: it is a converted copy. */
static int translate_to(const char *guest,char *out,size_t size,int *converted) {
    *converted=0;
    if (!guest || !*guest) return ENOENT;
    char buffer[1024];
    if (guest[0]!='/') snprintf(buffer,sizeof(buffer),"/app0/%s",guest);
    else snprintf(buffer,sizeof(buffer),"%s",guest);

    for (const char *p=buffer;(p=strstr(p,".."));p+=2)
        if ((p==buffer || p[-1]=='/') && (p[2]==0 || p[2]=='/')) return EACCES;
    const char *mod=mod_file_for(buffer);
    if (mod) return (size_t)snprintf(out,size,"%s",mod)>=size ? ENAMETOOLONG : 0;
    host_lock(&lock);
    size_t best=0; const Mount *m=NULL;
    for (size_t i=0;i<mount_count;++i) {
        size_t n=strlen(mounts[i].guest);
        if (!strncmp(buffer,mounts[i].guest,n) && (buffer[n]=='/' || !buffer[n]) && n>best) { best=n; m=&mounts[i]; }
    }
    int result=0;
    int on_app0=m && (!strcmp(m->guest,"/app0") || !strcmp(m->guest,"/hostapp"));
    if (!m) result=ENOENT;
    else if ((size_t)snprintf(out,size,"%s%s",m->host,buffer+best)>=size) result=ENAMETOOLONG;
    host_unlock(&lock);
    if (result==0 && on_app0 && runtime_file_redirect) *converted=runtime_file_redirect(buffer+best,out,size); /* visy 0.8.1 zstd081 */
    if (result==ENOENT) fprintf(stderr,"Runtime: no mount for guest path %s\n",guest);
    return result;
}
static int translate(const char *guest,char *out,size_t size) { int converted; return translate_to(guest,out,size,&converted); }
static int host_flags(int flags) {
    int r;
    switch (flags&3) { case 0: r=O_RDONLY; break; case 1: r=O_WRONLY; break; default: r=O_RDWR; }
    if (flags&0x4) r|=O_NONBLOCK;
    if (flags&0x8) r|=O_APPEND;
    if (flags&0x80) r|=O_SYNC;
    if (flags&0x200) r|=O_CREAT;
    if (flags&0x400) r|=O_TRUNC;
    if (flags&0x800) r|=O_EXCL;
    if (flags&0x20000) r|=O_DIRECTORY;
#ifdef _WIN32
    r|=O_BINARY;
#endif
    return r|O_CLOEXEC;
}
static void free_listing(Listing *l) { if (l) { free(l->names); free(l->offsets); free(l->types); free(l); } }
static Listing *list_directory(const char *path) {
    runtime_savecommit_wait_dir(path); /* a save file renamed in the background shows up in the listing */
    DIR *d=opendir(path);
    if (!d) return NULL;
    Listing *l=calloc(1,sizeof(*l));
    size_t capacity=0,bytes=0,cap_names=0;
    struct dirent *e;
    while (l && (e=readdir(d))) {
        if (temp_name(e->d_name)) continue;
        size_t n=strlen(e->d_name)+1;
        if (l->count==capacity) {
            capacity=capacity ? capacity*2 : 64;
            l->offsets=realloc(l->offsets,capacity*sizeof(size_t));
            l->types=realloc(l->types,capacity);
        }
        if (bytes+n>cap_names) { cap_names=(bytes+n)*2; l->names=realloc(l->names,cap_names); }
        if (!l->offsets || !l->types || !l->names) { fputs("Out of memory listing directory\n",stderr); exit(1); }
        memcpy(l->names+bytes,e->d_name,n);
        l->offsets[l->count]=bytes;
#ifdef _WIN32
        char child[1300]; HostStat entry;
        snprintf(child,sizeof(child),"%s/%s",path,e->d_name);
        l->types[l->count]=host_stat(child,&entry) ? 0 : S_ISDIR(entry.st_mode) ? 4 : S_ISREG(entry.st_mode) ? 8 : 0;
#else
        unsigned char type=e->d_type;
        if (type==DT_LNK || type==DT_UNKNOWN) {
            struct stat entry;
            if (!fstatat(dirfd(d),e->d_name,&entry,0))
                type=S_ISDIR(entry.st_mode) ? DT_DIR : S_ISREG(entry.st_mode) ? DT_REG : type;
        }
        l->types[l->count]=type==DT_DIR ? 4 : type==DT_REG ? 8 : type==DT_LNK ? 10 : 0;
#endif
        ++l->count; bytes+=n;
    }
    closedir(d);
    return l;
}
static void convert_stat(const HostStat *s,GuestStat *g) {
    memset(g,0,sizeof(*g));
    g->dev=(uint32_t)s->st_dev; g->ino=(uint32_t)s->st_ino;
    g->nlink=(uint16_t)s->st_nlink;
    g->size=s->st_size;
#ifdef _WIN32
    g->mode=(uint16_t)((S_ISDIR(s->st_mode) ? 0040000 : 0100000) | ((s->st_mode & 0700) * 0111 & 0777));
    g->blocks=(s->st_size+511)/512; g->blksize=65536;
    g->atime=(GuestTimespec){s->st_atime,0};
    g->mtime=(GuestTimespec){s->st_mtime,0};
    g->ctime=(GuestTimespec){s->st_ctime,0};
#else
    g->mode=(uint16_t)s->st_mode;
    g->blocks=s->st_blocks; g->blksize=(uint32_t)s->st_blksize;
    g->atime=(GuestTimespec){s->st_atim.tv_sec,s->st_atim.tv_nsec};
    g->mtime=(GuestTimespec){s->st_mtim.tv_sec,s->st_mtim.tv_nsec};
    g->ctime=(GuestTimespec){s->st_ctim.tv_sec,s->st_ctim.tv_nsec};
#endif
    g->birthtime=g->ctime;
}
static File *get(int fd) {
    if (fd<3 || fd>=MAX_FILES || !files[fd].used) return NULL;
    return &files[fd];
}
static int audio_trace(void) { static int v=-1; if (v<0) { const char *e=getenv("BB_AUDIO_TRACE"); v=e && e[0]=='1'; } return v; }
static int game_path(const char *p) {
    if (!p || !*p) return 0;
    if (*p!='/') return 1;
    return (!strncmp(p,"/app0",5) && (!p[5] || p[5]=='/')) ||
           (!strncmp(p,"/hostapp",8) && (!p[8] || p[8]=='/'));
}
/* bbport (clinic NW-9c4f91d): a damaged game copy. A complete dump has no empty file, and a game file read past
 * its end was cut short by a copy that stopped half way. Each such file the game touches is named once. Some the
 * game only skips (an empty texture archive of another area), but one it needs it opens again every frame behind
 * a loading screen that never ends, nothing logged: a file reopened DAMAGED_STUCK times is that one, named again
 * and kept for the overlay's note (runtime_file_damaged). Only the game's data (/app0/dvdroot_ps4, mods laid over
 * it included): never a save. */
#define DAMAGED_MAX 16
#define DAMAGED_STUCK 16
static struct { char path[256]; unsigned seen; } damaged[DAMAGED_MAX];
static unsigned damaged_count;
static char stuck_path[256];
static int stuck_noted;
static void note_damaged(const char *guest,int64_t size,int64_t offset) {
    if (!guest || strncmp(guest,"/app0/dvdroot_ps4/",18) || __atomic_load_n(&stuck_noted,__ATOMIC_RELAXED)) return;
    unsigned seen=0;
    int stuck=0;
    host_lock(&lock);
    unsigned i=0;
    while (i<damaged_count && strncmp(damaged[i].path,guest,sizeof(damaged[0].path)-1)) ++i;
    if (i==damaged_count && damaged_count<DAMAGED_MAX) snprintf(damaged[damaged_count++].path,sizeof(damaged[0].path),"%s",guest);
    if (i<damaged_count) {
        seen=++damaged[i].seen;
        if (seen==DAMAGED_STUCK && !stuck_noted) {
            snprintf(stuck_path,sizeof(stuck_path),"%s",guest);
            __atomic_store_n(&stuck_noted,1,__ATOMIC_RELEASE);
            stuck=1;
        }
    }
    host_unlock(&lock);
    if (seen==1) {
        if (size==0)
            printf("Game files: %s is empty (or holds only zeros): the game copy is incomplete. An area that needs this file loads "
                   "without it or never finishes loading. Copy the game again from your dump (base game plus the 1.09 "
                   "update).\n",guest);
        else
            printf("Game files: %s is cut short (%lld bytes, read at %lld): the game copy is incomplete. An area that "
                   "needs this file loads without it or never finishes loading. Copy the game again from your dump (base "
                   "game plus the 1.09 update).\n",guest,(long long)size,(long long)offset);
    }
    if (stuck)
        printf("Game files: the game keeps reopening %s (%s, %u times): this load never finishes (an endless loading "
               "screen). Copy the game again from your dump (base game plus the 1.09 update).\n",
               guest,size==0 ? "empty" : "cut short",seen);
}
/* A damaged packed file, by its path of the game's (at its open here, or while it unpacks: bbport_load_speed.cpp). The game
 * takes files out of its queues in order, so one that never finishes holds back every file behind it. One that is only
 * picture (dcx_check.h) is left out: 1 returned, and the overlay says so once per file (runtime_file_skipped). For any
 * other the load stops where it is: 0 returned, and the overlay's note names the file (runtime_file_damaged). Each
 * file is named once in the log. Any thread. */
static char skipped[DAMAGED_MAX][64];
static unsigned skipped_count;
static char noted_names[DAMAGED_MAX][160];
static unsigned noted_count;
static int stuck_certain;
int runtime_file_note_damaged(const char *name,const char *what) {
    const int without=dcx_picture_only(name);
    int first=0,full=0;
    host_lock(&lock);
    unsigned i=0;
    while (i<noted_count && strncmp(noted_names[i],name,sizeof(noted_names[0])-1)) ++i;
    if (i==noted_count) {
        if ((full=noted_count==DAMAGED_MAX)==0) {
            snprintf(noted_names[noted_count++],sizeof(noted_names[0]),"%s",name);
            first=1;
            if (without) {
                const char *base=strrchr(name,'/');
                snprintf(skipped[skipped_count],sizeof(skipped[0]),"%s",base ? base+1 : name);
                __atomic_store_n(&skipped_count,skipped_count+1,__ATOMIC_RELEASE);
            }
        }
        if (!without && !stuck_noted) {
            snprintf(stuck_path,sizeof(stuck_path),"%s",name);
            __atomic_store_n(&stuck_certain,1,__ATOMIC_RELAXED);
            __atomic_store_n(&stuck_noted,1,__ATOMIC_RELEASE);
            first=1;
        }
    }
    host_unlock(&lock);
    static int more;
    if (first && without)
        printf("Game files: %s %s: it is damaged. The game goes on without this file, so something may look wrong or be "
               "missing. Copy the game again from your dump (base game plus the 1.09 update), or the mod that brings the "
               "file. (A note on the screen names it.)\n",name,what);
    else if (first)
        printf("Game files: %s %s: it is damaged, and the game cannot safely go on without it, so this load never finishes. "
               "Quit the game and copy it again from your dump (base game plus the 1.09 update), or the mod that brings the "
               "file. (A note on the screen names it.)\n",name,what);
    else if (full && !__atomic_exchange_n(&more,1,__ATOMIC_RELAXED))
        printf("Game files: more than %d files are damaged; the others are not named\n",DAMAGED_MAX);
    if (first || full) fflush(stdout);
    return without;
}
/* The names of the files left out so far, in order; NULL past the last. */
const char *runtime_file_skipped(unsigned i) { return i<__atomic_load_n(&skipped_count,__ATOMIC_ACQUIRE) ? skipped[i] : NULL; }
/* runtime_file_damaged's file is known to hold its load for ever (not only seen again and again). */
int runtime_file_damaged_certain(void) { return __atomic_load_n(&stuck_certain,__ATOMIC_RELAXED); }
/* Set by the loader hooks (bbport_load_speed.cpp): whether these packed bytes unpack to the full size after all. */
int (*runtime_dcx_unpacks)(const uint8_t *packed,size_t size,uint32_t unpacked);
/* A mod's tool may have written a wrong packed size into a file that is whole: only one that really ends early counts. */
static int dcx_whole_after_all(const uint8_t *header,int host,int64_t size) {
    if (!runtime_dcx_unpacks || size<=DCX_HEADER) return 0;
    const size_t n=(size_t)(size-DCX_HEADER);
    uint8_t *packed=malloc(n);
    if (!packed) return 0;
    const uint32_t unpacked=((uint32_t)header[0x1c]<<24)|((uint32_t)header[0x1d]<<16)|((uint32_t)header[0x1e]<<8)|header[0x1f];
    size_t got=0;
    for (int64_t r;got<n && (r=pread(host,packed+got,n-got,DCX_HEADER+(int64_t)got))>0;) got+=(size_t)r;
    const int whole=got==n && runtime_dcx_unpacks(packed,n,unpacked);
    free(packed);
    return whole;
}
/* A .dcx the game opens, looked at by its first 0x4c bytes: 0 = open it, 1 = open it as a missing file (the game knows
 * those and goes on), -1 = the converted copy of it is damaged and was dropped: open again, which finds the original.
 * BB_DCX_CHECK=0: opened as it is. */
static int dcx_damaged(const char *guest,int host,int64_t size,int converted) {
    static int on=-1;
    if (on<0) { const char *e=getenv("BB_DCX_CHECK"); on=!(e && e[0]=='0'); }
    if (!on || !dcx_name(guest) || strncmp(guest,"/app0/dvdroot_ps4/",18)) return 0;
    uint8_t header[DCX_HEADER]={0};
    const int64_t n=size>0 ? pread(host,header,sizeof(header),0) : 0;
    if (n<0) return 0;
    /* A converted copy with anything but a packed file's header: the original (the game would never finish loading it). */
    if (converted && n==(int64_t)sizeof(header) && !dcx_converted_whole(header,(size_t)n,size) &&
        runtime_file_redirect_drop && runtime_file_redirect_drop(guest)) return -1;
    const int state=dcx_state(header,(size_t)n,size);
    if (state==DCX_FINE || (state==DCX_SHORT && dcx_whole_after_all(header,host,size))) return 0;
    if (runtime_file_redirect_drop && runtime_file_redirect_drop(guest)) return -1;
    char what[96];
    if (state==DCX_EMPTY) snprintf(what,sizeof(what),"is empty (0 bytes)");
    else if (state==DCX_ZEROS) snprintf(what,sizeof(what),"holds no data (it starts with zeros)");
    else {
        const int64_t want=dcx_length(header,(size_t)n);
        snprintf(what,sizeof(what),"is cut short (%lld of %lld bytes)",(long long)size,(long long)(want ? want : DCX_HEADER));
    }
    if (dcx_picture_only(guest) || state==DCX_SHORT) return runtime_file_note_damaged(guest,what);
    /* The game only skips some empty files: note_damaged waits until one is opened again and again. */
    if (state==DCX_ZEROS) note_damaged(guest,0,0);
    return 0;
}
/* The damaged game file the game keeps reopening (guest path; its load never finishes), or NULL. Any thread. */
const char *runtime_file_damaged(void) { return __atomic_load_n(&stuck_noted,__ATOMIC_ACQUIRE) ? stuck_path : NULL; }
static int save_trace(void) { const char *v=getenv("BB_SAVE_TRACE"); return v && v[0]=='1'; }
/* Save-file steps that block the calling (game) thread: logged when one takes over BB_SLOW_IO_MS (default
 * 100 ms; 0 = never). Slow disks, sync clients and low memory show here as a frozen guest. */
static uint64_t slow_io_ns(void) {
    static int64_t v=-2;
    if (v==-2) { const char *e=getenv("BB_SLOW_IO_MS"); v=e && *e ? atoll(e) : 100; }
    return v>0 ? (uint64_t)v*1000000ull : 0;
}
static void slow_io_note(const char *what,const char *path,uint64_t t0,uint64_t t1) {
    uint64_t lim=slow_io_ns();
    if (lim && t1-t0>=lim) {
        const char *b=path ? strrchr(path,'/') : NULL;
        if (!b) b=path ? strrchr(path,'\\') : NULL;
        printf("Slow save IO: %s %s took %.1f ms\n",what,b ? b+1 : path ? path : "",(double)(t1-t0)/1e6);
        fflush(stdout);
    }
}
static int open_host(const char *path,int flags,int mode,int shared) {
#ifdef _WIN32
    return shared ? runtime_win_open_shared(path,flags,mode) : open(path,flags,mode);
#else
    (void)shared; return open(path,flags,mode);
#endif
}
static unsigned temp_serial;
static int copy_contents(int from,int to) {
    char buffer[65536];
    for (;;) {
        ssize_t n=read(from,buffer,sizeof(buffer));
        if (n<0 && errno==EINTR) continue;
        if (n<=0) return n<0 ? -1 : 0;
        for (ssize_t done=0; done<n;) {
            ssize_t w=write(to,buffer+done,(size_t)(n-done));
            if (w<0 && errno==EINTR) continue;
            if (w<=0) return -1;
            done+=w;
        }
    }
}
/* A save file open for writing is its copy to the operations by path too (the game stats the
 * file it is writing, which may not exist yet: it renames the old one to its backup first). */
static int current_copy(char *path,size_t size,int write) { /* the copy's descriptor, or -1 */
    int fd=-1;
    runtime_savecommit_wait_file(path); /* closed a moment ago and still being committed in the background */
    host_lock(&lock);
    for (int i=3;i<MAX_FILES;++i)
        if (files[i].used && files[i].commit && !strcmp(files[i].commit,path)) { snprintf(path,size,"%s",files[i].temp); files[i].dirty|=write; fd=i; break; }
    host_unlock(&lock);
    return fd;
}
/* Returns the descriptor of the copy, or -(errno). */
static int open_for_commit(const char *path,const char *source,int flags,int mode,char **commit,char **temp) {
    int hf=host_flags(flags);
    HostStat s;
    int exists=!host_stat(source,&s);
    if (exists && !S_ISREG(s.st_mode)) { int h=open_host(path,hf,mode ? mode : 0644,1); return h<0 ? -errno : h; }
    if (exists && (hf&O_CREAT) && (hf&O_EXCL)) return -EEXIST;
    if (!exists && !(hf&O_CREAT)) return -ENOENT;
    size_t n=strlen(path)+32;
    char *t=malloc(n), *c=strdup(path);
    if (!t || !c) { free(t); free(c); return -ENOMEM; }
    snprintf(t,n,"%s.%u.bbtmp",path,__atomic_add_fetch(&temp_serial,1,__ATOMIC_RELAXED));
    int out=open_host(t,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_BINARY,exists ? (int)(s.st_mode&07777) : mode ? mode : 0644,1);
    int e=out<0 ? errno : 0;
    if (!e && exists && !(hf&O_TRUNC)) {
        int in=open_host(source,O_RDONLY|O_CLOEXEC|O_BINARY,0,1);
        if (in<0 || copy_contents(in,out)) e=errno ? errno : EIO;
        if (in>=0) close(in);
    }
    if (out>=0 && close(out) && !e) e=errno ? errno : EIO;
    int host=e ? -1 : open_host(t,hf&~(O_CREAT|O_EXCL|O_TRUNC),0,1);
    if (host<0) {
        if (!e) e=errno;
        unlink(t); free(t); free(c);
        return -e;
    }
    *commit=c; *temp=t;
    return host;
}
static void sync_directory(const char *file) {
#ifdef _WIN32
    (void)file; return; /* the rename itself is MOVEFILE_WRITE_THROUGH (runtime_win_rename) */
#endif
    char dir[1024];
    snprintf(dir,sizeof(dir),"%s",file);
    char *slash=strrchr(dir,'/');
    if (!slash) return;
    *slash=0;
    int d=open(dir,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (d>=0) { fsync(d); close(d); }
}
static int not_replaced(const File *f,int e) {
    fprintf(stderr,"Runtime: save file %s not replaced (%s); the old one is kept\n",f->path,strerror(e));
    unlink(f->temp);
    return -e;
}
/* On an error the good save stays: under its own name, or as backupNNNN when the game renamed it there before it wrote
 * (it does so for every save, looks only at the writes' results, not at the close's, and reads backupNNNN when
 * userdataNNNN is missing: 0x2842B80, 0x283FF80). Its next save finds no userdataNNNN to rename and keeps that backup. */
static int commit_file(const File *f) {
    if (!f->dirty) { close(f->host); unlink(f->temp); return 0; } /* opened for writing, not written */
    if (f->failed) { close(f->host); return not_replaced(f,f->failed); } /* part of the save is missing in the copy */
    if (runtime_savecommit_enabled()) {
        static int configured;
        if (!configured) {
            runtime_savecommit_configure(&(SaveCommitOps){.fix=runtime_savepolicy_world_fix_file,.note=slow_io_note,.now=host_monotonic_ns});
            configured=1;
        }
        /* BB_SAVE_COMMIT_ASYNC=1, in the background: the flush to disk and the rename can take seconds on a
         * slow or synced folder. Looking at the file by path waits for them; the process end flushes them. */
        char *temp=strdup(f->temp), *commit=strdup(f->commit);
        if (!temp || !commit) { free(temp); free(commit); return runtime_savecommit_run(f->host,f->temp,f->commit); }
        return runtime_savecommit_submit(f->host,temp,commit);
    }
    uint64_t t0=host_monotonic_ns();
    int e=fsync(f->host) ? errno : 0;
    close(f->host);
    uint64_t t1=host_monotonic_ns();
    slow_io_note("commit: flush to disk",f->commit,t0,t1);
    /* A party guest's character save written in the host's world keeps the own world's state. */
    if (!e && runtime_savepolicy_world_fix_file(f->temp,f->commit)==WORLD_FIX_BROKEN) e=EIO; /* the copy is half rewritten */
    uint64_t t2=host_monotonic_ns();
    slow_io_note("commit: party world fix",f->commit,t1,t2);
    if (!e && rename(f->temp,f->commit)) e=errno;
    uint64_t t3=host_monotonic_ns();
    slow_io_note("commit: rename",f->commit,t2,t3);
    if (e) return not_replaced(f,e);
    sync_directory(f->commit);
    return 0;
}
/* ---- bbport: streaming (the game's resource loader threads, Core.Res.*) ----
 * Bloodborne streams map parts, textures and characters on Core.Res.CacheableFileLoader with
 * blocking reads, one file after another; Core.Res.PostProcessor_N decompress (DCX) in guest code.
 * Sampled in play (user log, beta 8): CacheableFileLoader 75-100% of its time in NtReadFile for
 * minutes while walking, the PostProcessors 85-99% idle: reads, not the CPU, hold streaming up.
 * On a hard disk each file is a seek (~10 ms); the PS4 read its packed image with fewer.
 *
 * BB_FILE_SEQUENTIAL (auto: on when the game's disk has a seek penalty, i.e. a hard disk; 0/1):
 *   game files opened read-only with the sequential-scan hint: Windows reads ahead more and
 *   earlier (the archives' neighbouring entries come with one seek).
 * BB_FILE_PREFETCH (auto: on a hard disk; 0/1): when a loader opens a file in a map area folder
 *   (map/mAA_BB_CC_DD, map/mAA), one background thread reads that folder's files (each up to
 *   BB_FILE_PREFETCH_FILE_MB, 32; up to BB_FILE_PREFETCH_MB a folder, 1024) in name order into
 *   the system file cache, once a session, with low memory priority (its pages are dropped from
 *   the cache first). Big sequential reads instead of one seek per part: the loader's own reads
 *   of that area are then cache hits. It waits up to 4 ms before each 1 MiB read while a loader
 *   read is in flight, so the game's reads go first.
 * Frame stats (BB_FRAME_STATS): the "Streaming:" line, every window with loader file activity. */
static int stream_hdd=-1; /* the game's disk: 1 seek penalty (hard disk), 0 none, -1 unknown */
static int stream_sequential, stream_prefetch;
static uint64_t st_reads, st_bytes, st_read_ns, st_read_max_ns, st_fast_reads, st_opens, st_open_ns,
                st_requests, st_request_ns, st_request_max_ns, st_other_bytes, st_inflight,
                pf_files, pf_bytes, pf_dirs, st_window_start;
static void atomic_max_u64(uint64_t *p,uint64_t v) {
    uint64_t c=__atomic_load_n(p,__ATOMIC_RELAXED);
    while (v>c && !__atomic_compare_exchange_n(p,&c,v,1,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) {}
}
static int env_mode(const char *name,int automatic) {
    const char *e=getenv(name);
    if (e && e[0]=='0') return 0;
    if (e && e[0]=='1') return 1;
    return automatic;
}
#ifdef _WIN32
#include <winioctl.h>
static uint64_t env_mb(const char *name,uint64_t fallback) {
    const char *e=getenv(name);
    return (e && *e ? strtoull(e,NULL,10) : fallback)<<20;
}
typedef struct { DWORD property, query; BYTE extra[4]; } SeekPenaltyQuery;
typedef struct { DWORD version, size; BOOLEAN incurs_seek_penalty; } SeekPenaltyAnswer;
static int seek_penalty(const char *path) {
    char volume[MAX_PATH];
    if (!GetVolumePathNameA(path,volume,sizeof(volume))) return -1;
    size_t n=strlen(volume);
    if (n && (volume[n-1]=='\\' || volume[n-1]=='/')) volume[--n]=0;
    if (n!=2 || volume[1]!=':') return -1;
    const char device[]={'\\','\\','.','\\',volume[0],':',0};
    HANDLE h=CreateFileA(device,0,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,NULL);
    if (h==INVALID_HANDLE_VALUE) return -1;
    SeekPenaltyQuery query={7,0,{0}};
    SeekPenaltyAnswer answer={0,0,0};
    DWORD got=0;
    BOOL ok=DeviceIoControl(h,IOCTL_STORAGE_QUERY_PROPERTY,&query,sizeof(query),&answer,sizeof(answer),&got,NULL);
    CloseHandle(h);
    return ok && got>offsetof(SeekPenaltyAnswer,incurs_seek_penalty) ? answer.incurs_seek_penalty!=0 : -1;
}

enum { PF_QUEUE=32, PF_SEEN=1024, PF_CHUNK=1<<20 };
static HostMutex pf_lock=HOST_MUTEX_INIT;
static HostCond pf_cond=HOST_COND_INIT;
static char pf_queue[PF_QUEUE][520];
static unsigned pf_head, pf_tail, pf_seen_count;
static uint64_t pf_seen[PF_SEEN], pf_dir_cap, pf_file_cap;
static int pf_started;
static void prefetch_dir(const char *dir,unsigned char *buffer) {
    char pattern[600];
    snprintf(pattern,sizeof(pattern),"%s\\*",dir);
    WIN32_FIND_DATAA e;
    HANDLE find=FindFirstFileA(pattern,&e);
    if (find==INVALID_HANDLE_VALUE) return;
    uint64_t total=0;
    const DWORD skip=FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_OFFLINE|0x00400000  ;
    do {
        if (e.dwFileAttributes & skip) continue;
        const uint64_t size=((uint64_t)e.nFileSizeHigh<<32)|e.nFileSizeLow;
        if (!size || size>pf_file_cap) continue;
        if (total+size>pf_dir_cap) break;
        char path[900];
        snprintf(path,sizeof(path),"%s\\%s",dir,e.cFileName);
        HANDLE f=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,
                             OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,NULL);
        if (f==INVALID_HANDLE_VALUE) continue;
        for (;;) {
            for (int i=0;i<4 && __atomic_load_n(&st_inflight,__ATOMIC_RELAXED);++i) Sleep(1);
            DWORD n=0;
            if (!ReadFile(f,buffer,PF_CHUNK,&n,NULL) || !n) break;
            __atomic_add_fetch(&pf_bytes,n,__ATOMIC_RELAXED);
            if (n<PF_CHUNK) break;
        }
        CloseHandle(f);
        __atomic_add_fetch(&pf_files,1,__ATOMIC_RELAXED);
        total+=size;
    } while (FindNextFileA(find,&e));
    FindClose(find);
    __atomic_add_fetch(&pf_dirs,1,__ATOMIC_RELAXED);
}
static void *prefetch_main(void *unused) {
    (void)unused;
    runtime_win_set_thread_name("bb:Prefetch");
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    typedef BOOL (WINAPI *SetInfo)(HANDLE,int,LPVOID,DWORD);
    SetInfo set_info=(SetInfo)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"),"SetThreadInformation");
    if (set_info) { ULONG priority=2; set_info(GetCurrentThread(),0,&priority,sizeof(priority)); }
    unsigned char *buffer=malloc(PF_CHUNK);
    if (!buffer) return NULL;
    char dir[520];
    for (;;) {
        host_lock(&pf_lock);
        while (pf_head==pf_tail) host_cond_wait(&pf_cond,&pf_lock);
        memcpy(dir,pf_queue[pf_head%PF_QUEUE],sizeof(dir));
        ++pf_head;
        host_unlock(&pf_lock);
        prefetch_dir(dir,buffer);
    }
    return NULL;
}
static void prefetch_note(const char *guest,const char *host) {
    const char *m=strstr(guest,"/map/m");
    if (!m || !strchr(m+5,'/')) return;
    const char *slash=strrchr(host,'/'), *back=strrchr(host,'\\');
    if (back>slash) slash=back;
    if (!slash || (size_t)(slash-host)>=sizeof(pf_queue[0])) return;
    uint64_t h=0xcbf29ce484222325ull;
    for (const char *p=host;p<slash;++p) h=(h^(unsigned char)(*p=='/' ? '\\' : *p))*0x100000001b3ull;
    host_lock(&pf_lock);
    for (unsigned i=0;i<pf_seen_count;++i) if (pf_seen[i]==h) { host_unlock(&pf_lock); return; }
    if (pf_seen_count==PF_SEEN || pf_tail-pf_head==PF_QUEUE) { host_unlock(&pf_lock); return; }
    pf_seen[pf_seen_count++]=h;
    char *slot=pf_queue[pf_tail%PF_QUEUE];
    memcpy(slot,host,(size_t)(slash-host)); slot[slash-host]=0;
    for (char *p=slot;*p;++p) if (*p=='/') *p='\\';
    ++pf_tail;
    int start=!pf_started; pf_started=1;
    host_cond_signal(&pf_cond);
    host_unlock(&pf_lock);
    if (start) {
        HostThread t;
        if (!host_thread_start(&t,256*1024,prefetch_main,NULL)) host_thread_detach(t);
    }
}
#else
static int seek_penalty(const char *path) { (void)path; return -1; }
static void prefetch_note(const char *guest,const char *host) { (void)guest; (void)host; }
#endif
static void stream_configure(const char *app0) {
    stream_hdd=seek_penalty(app0);
    stream_sequential=env_mode("BB_FILE_SEQUENTIAL",stream_hdd==1);
    stream_prefetch=env_mode("BB_FILE_PREFETCH",stream_hdd==1);
#ifdef _WIN32
    pf_dir_cap=env_mb("BB_FILE_PREFETCH_MB",1024);
    pf_file_cap=env_mb("BB_FILE_PREFETCH_FILE_MB",32);
#else
    stream_sequential=stream_prefetch=0;
#endif
    st_window_start=host_monotonic_ns();
    printf("Streaming: game files on %s; read-ahead hint %s (BB_FILE_SEQUENTIAL), map area prefetch %s (BB_FILE_PREFETCH)\n",
           stream_hdd==1 ? "a hard disk (seek penalty): models and textures load late while walking; an SSD loads them several times faster"
           : stream_hdd==0 ? "a solid-state disk" : "a disk of unknown type",
           stream_sequential ? "on" : "off", stream_prefetch ? "on" : "off");
}
void runtime_file_stream_report(void) {
    const uint64_t now=host_monotonic_ns();
    const uint64_t start=__atomic_exchange_n(&st_window_start,now,__ATOMIC_RELAXED);
    const double window=start && now>start ? (now-start)/1e9 : 5.0;
    const uint64_t reads=__atomic_exchange_n(&st_reads,0,__ATOMIC_RELAXED),
                   bytes=__atomic_exchange_n(&st_bytes,0,__ATOMIC_RELAXED),
                   read_ns=__atomic_exchange_n(&st_read_ns,0,__ATOMIC_RELAXED),
                   read_max=__atomic_exchange_n(&st_read_max_ns,0,__ATOMIC_RELAXED),
                   fast=__atomic_exchange_n(&st_fast_reads,0,__ATOMIC_RELAXED),
                   opens=__atomic_exchange_n(&st_opens,0,__ATOMIC_RELAXED),
                   open_ns=__atomic_exchange_n(&st_open_ns,0,__ATOMIC_RELAXED),
                   requests=__atomic_exchange_n(&st_requests,0,__ATOMIC_RELAXED),
                   request_ns=__atomic_exchange_n(&st_request_ns,0,__ATOMIC_RELAXED),
                   request_max=__atomic_exchange_n(&st_request_max_ns,0,__ATOMIC_RELAXED),
                   other=__atomic_exchange_n(&st_other_bytes,0,__ATOMIC_RELAXED),
                   prefetched=__atomic_exchange_n(&pf_bytes,0,__ATOMIC_RELAXED),
                   prefetched_files=__atomic_exchange_n(&pf_files,0,__ATOMIC_RELAXED);
    if (!reads && !opens && !prefetched) return;
    printf("Streaming: loaders read %.1f MB/s (%llu reads, %.0f KiB avg, %.2f ms avg, longest %.1f ms, %.0f%% under 1 ms; "
           "reading %.0f%% of the time); %llu files opened (%.2f ms to open), %llu closed %.1f ms after opening (longest %.0f ms); "
           "other threads %.1f MB/s; prefetch %.1f MB/s (%llu files, %llu folders so far)%s\n",
           bytes/(window*1e6),(unsigned long long)reads,reads ? bytes/1024.0/reads : 0.0,reads ? read_ns/1e6/reads : 0.0,
           read_max/1e6,reads ? 100.0*fast/reads : 0.0,100.0*read_ns/(window*1e9),
           (unsigned long long)opens,opens ? open_ns/1e6/opens : 0.0,
           (unsigned long long)requests,requests ? request_ns/1e6/requests : 0.0,request_max/1e6,
           other/(window*1e6),prefetched/(window*1e6),(unsigned long long)prefetched_files,
           (unsigned long long)__atomic_load_n(&pf_dirs,__ATOMIC_RELAXED),
           stream_hdd==1 ? "; game on a hard disk" : "");
}
static uint64_t stream_read_begin(int loader) {
    if (!loader) return 0;
    __atomic_add_fetch(&st_inflight,1,__ATOMIC_RELAXED);
    return host_monotonic_ns();
}
static void stream_read_end(int loader,uint64_t start,int64_t n) {
    if (!loader) { if (n>0) __atomic_add_fetch(&st_other_bytes,(uint64_t)n,__ATOMIC_RELAXED); return; }
    const uint64_t ns=host_monotonic_ns()-start;
    __atomic_sub_fetch(&st_inflight,1,__ATOMIC_RELAXED);
    __atomic_add_fetch(&st_reads,1,__ATOMIC_RELAXED);
    if (n>0) __atomic_add_fetch(&st_bytes,(uint64_t)n,__ATOMIC_RELAXED);
    __atomic_add_fetch(&st_read_ns,ns,__ATOMIC_RELAXED);
    if (ns<1000000) __atomic_add_fetch(&st_fast_reads,1,__ATOMIC_RELAXED);
    atomic_max_u64(&st_read_max_ns,ns);
}
static int fd_is_loader(int fd) { File *f=get(fd); return f && f->loader; }

/* Randomized world (BB_RANDO=1: the start found randomizer_manifest.json in a loaded mod, engine/start/mods.cpp).
 * "[rando] map m22_00" when another map layout opens, "[rando] load c2620 (last map file m22_00)" once per map and
 * model, and the last of each for the fault report (probe.c). Only file opens pay for it, never a frame; without a
 * randomized world it is one cached flag test per open. */
char runtime_rando_map[16], runtime_rando_chr[8];
static int rando_on(void) {
    static int v=-1;
    if (v<0) { const char *e=getenv("BB_RANDO"); v=e && e[0]=='1'; }
    return v;
}
static void rando_note(const char *guest,uint64_t at_ns) {
    enum { SLOTS=4096, MAX_LINES=3000 };
    static unsigned seen[SLOTS];
    static unsigned lines;
    static uint64_t base;  /* seconds count from the first game file this world opened */
    uint64_t zero=0;
    __atomic_compare_exchange_n(&base,&zero,at_ns,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
    const double s=(double)(at_ns-__atomic_load_n(&base,__ATOMIC_RELAXED))/1e9;
    const char *m=strstr(guest,"/mapstudio/m");
    if (m) {
        char map[16];
        snprintf(map,sizeof(map),"%.6s",m+11);
        if (strcmp(map,runtime_rando_map)) {
            memcpy(runtime_rando_map,map,sizeof(map));
            if (__atomic_fetch_add(&lines,1,__ATOMIC_RELAXED)<MAX_LINES) printf("[rando] %.1f s map %s\n",s,map);
        }
        return;
    }
    const char *c=strstr(guest,"/chr/c");
    if (!c || !strstr(c,".chrbnd")) return;
    char chr[8];
    snprintf(chr,sizeof(chr),"%.5s",c+5);
    memcpy(runtime_rando_chr,chr,sizeof(chr));
    const unsigned map_number=(unsigned)atoi(runtime_rando_map+1)*100+(unsigned)atoi(runtime_rando_map+4);
    const unsigned key=map_number*10000u+(unsigned)atoi(chr+1)+1u;
    for (unsigned i=key*2654435761u%SLOTS,n=0;n<SLOTS;++n,i=(i+1)%SLOTS) {
        unsigned cur=__atomic_load_n(&seen[i],__ATOMIC_RELAXED);
        if (cur==key) return;
        if (!cur && __atomic_compare_exchange_n(&seen[i],&cur,key,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED)) break;
        if (cur==key) return;
    }
    if (__atomic_fetch_add(&lines,1,__ATOMIC_RELAXED)<MAX_LINES)
        printf("[rando] %.1f s load %s (last map file %s)\n",s,chr,runtime_rando_map[0] ? runtime_rando_map : "none");
}
/* An open that failed for another reason than "not found" (no access, held by another program, too many files): the game
 * asks for such a file again and again and says nothing. The first 16 are named. */
static void note_open_failure(const char *guest,int error) {
    static unsigned noted;
    const unsigned n=__atomic_fetch_add(&noted,1,__ATOMIC_RELAXED);
    if (n<16) {
        printf("Runtime: open(%s) failed: %s (error %d)%s\n",guest,strerror(error),error,
               n==15 ? "; further ones are not named" : "");
        fflush(stdout);
    }
}
static int64_t do_open(const char *guest,int flags,int mode) {
    if (game_path(guest) && (flags & (3|0x8|0x200|0x400|0x800))) return -EROFS;
    char path[1024];
    int converted=0;
    int e=translate_to(guest,path,sizeof(path),&converted);
    if (e) { if (e!=ENOENT) note_open_failure(guest,e); return -e; }
    char current[1024], *commit=NULL, *temp=NULL;
    snprintf(current,sizeof(current),"%s",path);
    if (save_path(guest)) current_copy(current,sizeof(current),0);
    HostStat s;
    Listing *dir=NULL;
    int host=-1;
    const int dirty_on_open = (flags&0x400) || ((flags&0x200) && host_stat(current,&s));
    const int game_read=game_path(guest) && !(flags&3);
    const int loader=game_read && runtime_thread_is_loader();
    const uint64_t open_start=host_monotonic_ns();
#ifdef _WIN32
    /* Windows cannot open a directory as a descriptor: list it, keep no host descriptor. */
    if (!host_stat(current,&s) && S_ISDIR(s.st_mode)) {
        if (flags&3) return -EISDIR;
        if (!(dir=list_directory(path))) return -errno;
    } else
#endif
    {
    if (save_path(guest) && (flags&3)) {
        uint64_t commit_t0=host_monotonic_ns();
        host=open_for_commit(path,current,flags,mode,&commit,&temp);
        slow_io_note("open (copy of the old file)",path,commit_t0,host_monotonic_ns());
        save_changed();
        if (host<0) { errno=-host; host=-1; }
    } else {
        int hflags=host_flags(flags);
#ifdef _O_SEQUENTIAL
        if (game_read && stream_sequential) hflags|=_O_SEQUENTIAL;
#endif
        host=open_host(current,hflags,mode ? mode : 0644,save_path(guest));
    }
    if (host<0) {
        e=errno;
        if (e==ENOENT) { ++missing; printf("Runtime: open(%s) -> not found\n",guest); }
        else if (e!=EEXIST) note_open_failure(guest,e);
        return -e;
    }
    if (!host_fstat(host,&s)) {
        if (S_ISDIR(s.st_mode)) dir=list_directory(path);
        else if (game_read && (e=dcx_damaged(guest,host,(int64_t)s.st_size,converted))) {
            close(host);
            if (e<0) return do_open(guest,flags,mode);
            ++missing; return -ENOENT;
        }
        else if (game_read && s.st_size==0) note_damaged(guest,0,0);
    }
    }
    if (loader && !dir) {
        __atomic_add_fetch(&st_opens,1,__ATOMIC_RELAXED);
        __atomic_add_fetch(&st_open_ns,host_monotonic_ns()-open_start,__ATOMIC_RELAXED);
        if (stream_prefetch) prefetch_note(guest,path);
    }
    host_lock(&lock);
    int fd=-1;
    for (int i=3;i<MAX_FILES;++i) if (!files[i].used) { fd=i; break; }
    if (fd<0) { host_unlock(&lock); if (host>=0) close(host); free_listing(dir); if (temp) unlink(temp); free(commit); free(temp); note_open_failure(guest,EMFILE); return -EMFILE; }
    files[fd]=(File){.used=1,.host=host,.dir=dir,.opened_ns=open_start,.loader=loader && !dir,.commit=commit,.temp=temp,.dirty=!!dirty_on_open};
    snprintf(files[fd].path,sizeof(files[fd].path),"%s",guest);
    ++opens;
    snprintf(open_ring[open_ring_next%OPEN_RING].path,sizeof(open_ring[0].path),"%s",guest);
    open_ring[open_ring_next%OPEN_RING].ns=host_monotonic_ns();
    ++open_ring_next;
    host_unlock(&lock);
    if (audio_trace() && strstr(guest,"sound/")) printf("Audio trace: open(%s) -> fd %d, %lld bytes\n",guest,fd,(long long)s.st_size);
    /* BB_DEBUG_CHRLOAD=1: every open of a file the randomizer cares about, with its time and size
     * (map tiles are left out: thousands of them, and the randomizer never writes one). */
    static int chrload=-1;
    if (chrload<0) { const char *v=getenv("BB_DEBUG_CHRLOAD"); chrload=v && v[0]=='1'; }
    if (chrload && !dir && game_path(guest) && (!strstr(guest,"/map/") || strstr(guest,"/mapstudio/")))
        printf("ChrLoad: %.3f s open %s %lld\n",(double)open_start/1e9,guest,(long long)s.st_size);
    if (!dir && rando_on() && game_path(guest)) rando_note(guest,open_start);
    const char *mod_trace=getenv("BB_MOD_TRACE"), *mod_root=getenv("BB_MODS_DIR");
    if (mod_trace && mod_trace[0]=='1' && mod_root) {
        char actual[PATH_MAX],root[PATH_MAX];
        static unsigned traced;
        if (realpath(path,actual) && realpath(mod_root,root)) {
            size_t n=strlen(root);
            if (!strncmp(actual,root,n) && (actual[n]=='/' || actual[n]=='\\') &&
                __atomic_fetch_add(&traced,1,__ATOMIC_RELAXED)<32)
                printf("Mods: open %s -> %s\n",guest,actual);
        }
    }
    return fd;
}
static int64_t do_close(int fd) {
    if (fd>=0 && fd<3) return 0;
    host_lock(&lock);
    File *f=get(fd);
    if (!f) { host_unlock(&lock); return -EBADF; }
    File closed=*f;
    if (closed.temp) __atomic_add_fetch(&pending_save_commits,1,__ATOMIC_SEQ_CST);
    if (f->loader) {
        const uint64_t ns=host_monotonic_ns()-f->opened_ns;
        __atomic_add_fetch(&st_requests,1,__ATOMIC_RELAXED);
        __atomic_add_fetch(&st_request_ns,ns,__ATOMIC_RELAXED);
        atomic_max_u64(&st_request_max_ns,ns);
    }
    *f=(File){0};
    host_unlock(&lock);
    free_listing(closed.dir);
    int result=0;
    if (closed.temp) {
        result=commit_file(&closed);
        save_changed();
        __atomic_sub_fetch(&pending_save_commits,1,__ATOMIC_SEQ_CST);
    }
    else if (closed.host>=0) close(closed.host);
    if (save_trace() && save_path(closed.path))
        printf("Save trace: close(fd %d, %s)%s -> %d\n",fd,closed.path,closed.temp ? closed.dirty ? " commit" : " unwritten" : "",result);
    free(closed.commit); free(closed.temp);
    return result;
}
static int host_fd(int fd) {
    if (fd>=0 && fd<3) return fd;
    File *f=get(fd);
    return f ? f->host : -1;
}
static int host_fd_written(int fd) {
    if (fd>=0 && fd<3) return fd;
    File *f=get(fd);
    if (!f) return -1;
    if (!f->dirty && save_trace() && save_path(f->path)) printf("Save trace: first write to fd %d (%s)\n",fd,f->path);
    f->dirty=1;
    return f->host;
}
static void write_failed(int fd,int error) {
    File *f=get(fd);
    if (f && f->temp && !f->failed) f->failed=error ? error : EIO;
}
/* The GPU side is told of the write first (runtime_memory_note_write: its tracking unprotects the
 * range). Pages protected again meanwhile would make the kernel's copy fail with EFAULT instead
 * of faulting to our handler: a user-mode write to each page first goes through the handler. */
static void touch_for_write(void *buffer,uint64_t size) {
    if (!size) return;
    uintptr_t p=(uintptr_t)buffer & ~(uintptr_t)4095, end=(uintptr_t)buffer+size;
    for (; p<end; p+=4096) {
        volatile unsigned char *b=(volatile unsigned char *)(p<(uintptr_t)buffer ? (uintptr_t)buffer : p);
        *b=*b;
    }
}
/* Credit: Jgamrot/yharnam-pc 1e6fb99 (GPL-2.0-or-later), ported by intent (visy 0.8.2). On Windows pread/pwrite
 * move the descriptor's file offset and put it back (win32_compat.c positional()); a read, write or lseek of
 * another thread in between used or lost the wrong offset, and the game reads its archives both ways (map pieces
 * loaded without model or collision). Everything that uses the offset holds the descriptor's lock.
 * BB_FILE_OFFSET_LOCK=0 restores the old unlocked behaviour. */
#ifdef _WIN32
static SRWLOCK offset_locks[MAX_FILES];
static int offset_lock_on(void) {
    static int on=-1;
    if (on<0) { const char *e=getenv("BB_FILE_OFFSET_LOCK"); on=!(e && e[0]=='0'); }
    return on;
}
static int offset_lock(int fd) {
    if (fd<3 || fd>=MAX_FILES || !offset_lock_on()) return 0;
    AcquireSRWLockExclusive(&offset_locks[fd]);
    return 1;
}
static void offset_unlock(int fd,int held) { if (held) ReleaseSRWLockExclusive(&offset_locks[fd]); }
#else
static int offset_lock(int fd) { (void)fd; return 0; }
static void offset_unlock(int fd,int held) { (void)fd; (void)held; }
#endif
static ssize_t read_bounced(int h,void *buffer,uint64_t size,int64_t offset) {
    enum { BOUNCE=1<<20 };
    unsigned char *bounce=malloc(size<BOUNCE ? size : BOUNCE);
    if (!bounce) { errno=ENOMEM; return -1; }
    uint64_t done=0;
    while (done<size) {
        const uint64_t chunk=size-done<BOUNCE ? size-done : BOUNCE;
        const ssize_t n=offset<0 ? read(h,bounce,chunk) : pread(h,bounce,chunk,offset+(int64_t)done);
        if (n<0) {
            if (done) break;
            int e=errno; free(bounce); errno=e;
            return -1;
        }
        memcpy((unsigned char *)buffer+done,bounce,(size_t)n);
        done+=(uint64_t)n;
        if ((uint64_t)n<chunk) break;
    }
    free(bounce);
    static unsigned notes;
    if (__atomic_fetch_add(&notes,1,__ATOMIC_RELAXED)<4)
        printf("Runtime: a file read into guest memory failed (a page protected again); read through a host buffer\n");
    return (ssize_t)done;
}
static void note_read_failure(int fd,uint64_t size,int64_t offset,int error) {
    static unsigned noted;
    if (__atomic_fetch_add(&noted,1,__ATOMIC_RELAXED)>=16) return;
    File *f=get(fd);
    printf("Runtime: reading %s (%llu bytes at %lld) failed: %s\n",f ? f->path : "?",
           (unsigned long long)size,(long long)offset,strerror(error));
}
/* A read that returned nothing at an offset past the end of a non-empty game file (note_damaged). Called with
 * the descriptor's offset lock held, so `offset` -1 (a plain read) is the descriptor's own offset. */
static void note_read_past_end(int fd,int h,int64_t offset) {
    if (__atomic_load_n(&stuck_noted,__ATOMIC_RELAXED)) return;
    File *f=get(fd);
    HostStat st;
    if (!f || f->dir || host_fstat(h,&st) || st.st_size==0) return;  /* an empty file: counted at its open */
    if (offset<0) offset=lseek(h,0,SEEK_CUR);
    if (offset>(int64_t)st.st_size) note_damaged(f->path,(int64_t)st.st_size,offset);
}
static int64_t do_read(int fd,void *buffer,uint64_t size) {
    int h=host_fd(fd);
    if (h<0) return get(fd) ? -EISDIR : -EBADF;
    runtime_memory_note_write((uintptr_t)buffer,size);
    touch_for_write(buffer,size);
    const int loader=fd_is_loader(fd);
    const uint64_t start=stream_read_begin(loader);
    const uint64_t t0=host_monotonic_ns();
    const int held=offset_lock(fd);
    ssize_t n=read(h,buffer,size);
    if (n<0 && size && runtime_memory_guest_writable((uintptr_t)buffer,size)) n=read_bounced(h,buffer,size,-1);
    if (n==0 && size) note_read_past_end(fd,h,-1);
    { const int e=errno; offset_unlock(fd,held); errno=e; }
    stream_read_end(loader,start,n);
    __atomic_add_fetch(&read_ns,host_monotonic_ns()-t0,__ATOMIC_RELAXED);
    if (n<0) { int e=errno; note_read_failure(fd,size,-1,e); return -e; }
    if (n>0) runtime_memory_note_write((uintptr_t)buffer,(uint64_t)n);
    __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_pread(int fd,void *buffer,uint64_t size,int64_t offset) {
    int h=host_fd(fd);
    if (h<0) return get(fd) ? -EISDIR : -EBADF;
    runtime_memory_note_write((uintptr_t)buffer,size);
    touch_for_write(buffer,size);
    const int loader=fd_is_loader(fd);
    const uint64_t start=stream_read_begin(loader);
    const uint64_t t0=host_monotonic_ns();
    const int held=offset_lock(fd);
    ssize_t n=pread(h,buffer,size,offset);
    if (n<0 && size && offset>=0 && runtime_memory_guest_writable((uintptr_t)buffer,size)) n=read_bounced(h,buffer,size,offset);
    if (n==0 && size) note_read_past_end(fd,h,offset);
    { const int e=errno; offset_unlock(fd,held); errno=e; }
    stream_read_end(loader,start,n);
    __atomic_add_fetch(&read_ns,host_monotonic_ns()-t0,__ATOMIC_RELAXED);
    if (n<0) { int e=errno; note_read_failure(fd,size,offset,e); return -e; }
    if (n>0) runtime_memory_note_write((uintptr_t)buffer,(uint64_t)n);
    __atomic_add_fetch(&reads,1,__ATOMIC_RELAXED); __atomic_add_fetch(&bytes_read,(uint64_t)n,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_write(int fd,const void *buffer,uint64_t size) {
    int h=host_fd_written(fd);
    if (h<0) return -EBADF;
    const int held=offset_lock(fd);
    ssize_t n=write(h,buffer,size);
    int e=errno;
    offset_unlock(fd,held);
    if (n<0 || (uint64_t)n!=size) write_failed(fd,n<0 ? e : ENOSPC);
    if (n<0) return -e;
    __atomic_add_fetch(&writes,1,__ATOMIC_RELAXED);
    return n;
}
static int64_t do_pwrite(int fd,const void *buffer,uint64_t size,int64_t offset) {
    int h=host_fd_written(fd);
    if (h<0) return -EBADF;
    const int held=offset_lock(fd);
    ssize_t n=pwrite(h,buffer,size,offset);
    int e=errno;
    offset_unlock(fd,held);
    if (n<0 || (uint64_t)n!=size) write_failed(fd,n<0 ? e : ENOSPC);
    return n<0 ? -e : n;
}
static int64_t do_lseek(int fd,int64_t offset,int whence) {
    File *f=get(fd);
    if (!f) return -EBADF;
    if (whence<0 || whence>2) return -EINVAL;
    if (f->dir) {
        if (whence==0 && offset>=0) { f->position=(size_t)offset; return offset; }
        return -EINVAL;
    }
    const int held=offset_lock(fd);
    int64_t r=lseek(f->host,offset,whence);
    const int e=errno;
    offset_unlock(fd,held);
    return r<0 ? -e : r;
}
static int64_t do_stat(const char *guest,GuestStat *out);
static int64_t do_fstat(int fd,GuestStat *out) {
    int h=host_fd(fd);
    if (h<0) {
        File *f=get(fd);
        return f && f->dir ? do_stat(f->path,out) : -EBADF;
    }
    if (!out) return -EFAULT;
    HostStat s;
    if (host_fstat(h,&s)) return -errno;
    convert_stat(&s,out); return 0;
}
static int64_t do_stat(const char *guest,GuestStat *out) {
    char path[1024]; HostStat s;
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (save_path(guest)) { current_copy(path,sizeof(path),0); }
    if (!out) return -EFAULT;
    if (host_stat(path,&s)) return -errno;
    convert_stat(&s,out); return 0;
}
static int64_t do_getdents(int fd,char *buffer,uint64_t size,int64_t *basep) {
    host_lock(&lock);
    File *f=get(fd);
    int64_t result=0;
    if (!f) result=-EBADF;
    else if (!f->dir) result=-EINVAL;
    else if (!buffer) result=-EFAULT;
    else if (size<512) result=-EINVAL;
    else {
        if (basep) *basep=(int64_t)f->position;
        uint64_t written=0;
        while (f->position<f->dir->count) {
            const char *name=f->dir->names+f->dir->offsets[f->position];
            size_t n=strlen(name); if (n>255) n=255;
            uint16_t reclen=(uint16_t)((8+n+1+7)&~(size_t)7);
            if (written+reclen>size) break;
            char *p=buffer+written;
            memset(p,0,reclen);
            uint32_t ino=(uint32_t)f->position+1;
            memcpy(p,&ino,4); memcpy(p+4,&reclen,2);
            p[6]=(char)f->dir->types[f->position]; p[7]=(char)n;
            memcpy(p+8,name,n);
            written+=reclen; ++f->position;
        }
        result=(int64_t)written;
    }
    host_unlock(&lock);
    return result;
}
static int64_t path_op(const char *guest,int op,int mode) {
    if (game_path(guest)) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (save_path(guest)) runtime_savecommit_wait_dir(path);
    int r= op==0 ? mkdir(path,mode ? mode : 0755) : op==1 ? rmdir(path) : unlink(path);
    if (!r && save_path(guest)) save_changed();
    return r ? -errno : 0;
}
static int64_t do_rename(const char *from,const char *to) {
    if (game_path(from) || game_path(to)) return -EROFS;
    char a[1024],b[1024];
    int e=translate(from,a,sizeof(a));
    if (!e) e=translate(to,b,sizeof(b));
    if (e) return -e;
    if (save_path(from)) runtime_savecommit_wait_dir(a);
    if (save_path(to)) runtime_savecommit_wait_dir(b);
    uint64_t t0=host_monotonic_ns();
    int result=rename(a,b) ? -errno : 0;
    if (save_path(from) || save_path(to)) slow_io_note("rename",a,t0,host_monotonic_ns());
    if (!result && (save_path(from) || save_path(to))) save_changed();
    return result;
}
static int64_t do_ftruncate(int fd,int64_t length) {
    int h=host_fd_written(fd);
    if (h<0) return -EBADF;
    if (!ftruncate(h,length)) return 0;
    const int e=errno;
    write_failed(fd,e);
    return -e;
}
static int64_t do_truncate(const char *guest,int64_t length) {
    if (game_path(guest)) return -EROFS;
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    int copy=-1;
    if (save_path(guest)) { copy=current_copy(path,sizeof(path),1); save_changed(); }
    if (!truncate(path,length)) return 0;
    e=errno;
    if (copy>=0) write_failed(copy,e);
    return -e;
}
static int64_t do_fsync(int fd) {
    int h=host_fd(fd);
    if (h<0) return -EBADF;
    if (!fsync(h)) return 0;
    const int e=errno;
    write_failed(fd,e);
    return -e;
}
static int64_t do_access(const char *guest,int mode) {
    char path[1024];
    int e=translate(guest,path,sizeof(path));
    if (e) return -e;
    if (save_path(guest)) { current_copy(path,sizeof(path),0); }
#ifdef _WIN32
    return access(path,mode&6) ? -errno : 0;
#else
    return access(path,mode&7) ? -errno : 0;
#endif
}

static int64_t sce(int64_t r) { return r<0 ? ERR(runtime_guest_errno((int)-r)) : r; }
static int64_t posix(int64_t r) { if (r<0) { *runtime_errno()=runtime_guest_errno((int)-r); return -1; } return r; }
#define PAIR(name,params,args) \
    static ABI int64_t sce_##name params { return sce(do_##name args); } \
    static ABI int64_t posix_##name params { return posix(do_##name args); }
PAIR(open,(const char *p,int f,int m),(p,f,m))
PAIR(close,(int fd),(fd))
PAIR(read,(int fd,void *b,uint64_t n),(fd,b,n))
PAIR(pread,(int fd,void *b,uint64_t n,int64_t o),(fd,b,n,o))
PAIR(write,(int fd,const void *b,uint64_t n),(fd,b,n))
PAIR(pwrite,(int fd,const void *b,uint64_t n,int64_t o),(fd,b,n,o))
PAIR(lseek,(int fd,int64_t o,int w),(fd,o,w))
PAIR(fstat,(int fd,GuestStat *s),(fd,s))
PAIR(stat,(const char *p,GuestStat *s),(p,s))
PAIR(getdents,(int fd,char *b,uint64_t n,int64_t *base),(fd,b,n,base))
PAIR(rename,(const char *a,const char *b),(a,b))
PAIR(ftruncate,(int fd,int64_t l),(fd,l))
PAIR(truncate,(const char *p,int64_t l),(p,l))
PAIR(fsync,(int fd),(fd))
static ABI int64_t posix_access(const char *p,int m) { return posix(do_access(p,m)); }
static ABI int64_t sce_mkdir(const char *p,int m) { return sce(path_op(p,0,m)); }
static ABI int64_t posix_mkdir(const char *p,int m) { return posix(path_op(p,0,m)); }
static ABI int64_t sce_rmdir(const char *p) { return sce(path_op(p,1,0)); }
static ABI int64_t posix_rmdir(const char *p) { return posix(path_op(p,1,0)); }
static ABI int64_t sce_unlink(const char *p) { return sce(path_op(p,2,0)); }
static ABI int64_t posix_unlink(const char *p) { return posix(path_op(p,2,0)); }
static ABI int32_t sce_check_reachability(const char *p) {
    GuestStat s; return (int32_t)sce(do_stat(p,&s));
}

static const RuntimeExport exports[]={
    {"sceKernelOpen",sce_open}, {"open",posix_open}, {"_open",posix_open},
    {"sceKernelClose",sce_close}, {"close",posix_close}, {"_close",posix_close},
    {"sceKernelRead",sce_read}, {"read",posix_read}, {"_read",posix_read},
    {"sceKernelPread",sce_pread}, {"pread",posix_pread},
    {"sceKernelWrite",sce_write}, {"write",posix_write}, {"_write",posix_write},
    {"sceKernelPwrite",sce_pwrite}, {"pwrite",posix_pwrite},
    {"sceKernelLseek",sce_lseek}, {"lseek",posix_lseek},
    {"sceKernelFstat",sce_fstat}, {"fstat",posix_fstat},
    {"sceKernelStat",sce_stat}, {"stat",posix_stat},
    {"sceKernelGetdirentries",sce_getdents}, {"getdirentries",posix_getdents},
    {"sceKernelRename",sce_rename}, {"rename",posix_rename},
    {"sceKernelFtruncate",sce_ftruncate}, {"ftruncate",posix_ftruncate},
    {"sceKernelTruncate",sce_truncate}, {"truncate",posix_truncate},
    {"sceKernelFsync",sce_fsync}, {"fsync",posix_fsync},
    {"access",posix_access}, {"sceKernelCheckReachability",sce_check_reachability},
    {"sceKernelMkdir",sce_mkdir}, {"mkdir",posix_mkdir},
    {"sceKernelRmdir",sce_rmdir}, {"rmdir",posix_rmdir},
    {"sceKernelUnlink",sce_unlink}, {"unlink",posix_unlink},
};
uintptr_t runtime_file_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
int64_t runtime_file_open(const char *p,int f,int m) { return do_open(p,f,m); }
int64_t runtime_file_close(int fd) { return do_close(fd); }
int64_t runtime_file_read(int fd,void *b,uint64_t n) { return do_read(fd,b,n); }
int64_t runtime_file_pread(int fd,void *b,uint64_t n,int64_t o) { return do_pread(fd,b,n,o); }
int64_t runtime_file_write(int fd,const void *b,uint64_t n) { return do_write(fd,b,n); }
int64_t runtime_file_lseek(int fd,int64_t o,int w) { return do_lseek(fd,o,w); }
int64_t runtime_file_stat(const char *p,void *s) { return do_stat(p,s); }
int64_t runtime_file_fstat(int fd,void *s) { return do_fstat(fd,s); }
int64_t runtime_file_getdents(int fd,char *b,uint64_t n,int64_t *base) { return do_getdents(fd,b,n,base); }
int runtime_file_translate(const char *guest,char *out,size_t size) { return translate(guest,out,size); }
/* Counters for the load trace (BB_LOAD_TRACE): opens, reads, bytes read, wall time inside the host reads. */
void runtime_file_io_stats(uint64_t *opens_,uint64_t *reads_,uint64_t *bytes_,uint64_t *read_ns_) {
    if (opens_) *opens_=__atomic_load_n(&opens,__ATOMIC_RELAXED);
    if (reads_) *reads_=__atomic_load_n(&reads,__ATOMIC_RELAXED);
    if (bytes_) *bytes_=__atomic_load_n(&bytes_read,__ATOMIC_RELAXED);
    if (read_ns_) *read_ns_=__atomic_load_n(&read_ns,__ATOMIC_RELAXED);
}
/* The newest opens, newest first: up to `max` (at most OPEN_RING) paths of 120 bytes with their age in ms. */
size_t runtime_file_recent_opens(char (*paths)[120],uint64_t *age_ms,size_t max) {
    uint64_t now=host_monotonic_ns();
    host_lock(&lock);
    size_t have=open_ring_next<OPEN_RING ? open_ring_next : OPEN_RING, n=have<max ? have : max;
    for (size_t i=0;i<n;++i) {
        unsigned at=(open_ring_next-1-(unsigned)i)%OPEN_RING;
        memcpy(paths[i],open_ring[at].path,sizeof(open_ring[0].path));
        age_ms[i]=now>=open_ring[at].ns ? (now-open_ring[at].ns)/1000000u : 0;
    }
    host_unlock(&lock);
    return n;
}
void runtime_file_report(void) {
    printf("Runtime: files opened=%zu, reads=%zu (%llu bytes), writes=%zu, not found=%zu\n",
           opens,reads,(unsigned long long)bytes_read,writes,missing);
}
