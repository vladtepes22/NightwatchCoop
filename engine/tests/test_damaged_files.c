/* A damaged game copy (clinic NW-9c4f91d): an empty game file, or one read past its end, is named once
 * (runtime_file_damaged, the "Game files:" line); a whole file read to its end, a save or a file outside
 * dvdroot_ps4 is not. */
#include "../src/runtime_file.c"
#include <assert.h>
static int32_t guest_errno;
int32_t *runtime_errno(void) { return &guest_errno; }
int32_t runtime_guest_errno(int e) { return e; }
void runtime_memory_note_write(uintptr_t address, uint64_t size) { (void)address; (void)size; }
uint64_t host_monotonic_ns(void) { return 0; }
void bbnet_configure(const char *a, const char *b) { (void)a; (void)b; }
int runtime_memory_guest_writable(uintptr_t a, uint64_t s) { (void)a; (void)s; return 1; }
int runtime_thread_is_loader(void) { return 1; }
int runtime_savepolicy_world_fix_file(const char *t, const char *g) { (void)t; (void)g; return 0; }
int host_thread_start(HostThread *t, size_t s, void *(*e)(void *), void *a) { (void)t; (void)s; (void)e; (void)a; return -1; }
void host_thread_detach(HostThread t) { (void)t; }
uintptr_t runtime_lookup(const RuntimeExport *table,size_t n,const char *name) {
    for (size_t i=0;i<n;++i) if (!strcmp(table[i].name,name)) return (uintptr_t)table[i].function;
    return 0;
}
static void put(const char *path, size_t size) {
    FILE *f=fopen(path,"wb"); assert(f);
    for (size_t i=0;i<size;++i) assert(fputc((int)(i&0xff),f)!=EOF);
    assert(!fclose(f));
}
static void forget(void) { damaged_noted=0; damaged_path[0]=0; }
static void expect(const char *what, const char *path) {
    const char *got=runtime_file_damaged();
    printf("%s: %s\n",what,got ? got : "(none)");
    if (!path) assert(!got);
    else assert(got && !strcmp(got,path));
}
int main(void) {
    char temp_dir[MAX_PATH], root[512], game[600], user[600], dvd[700], map[800], path[900];
    GetTempPathA(sizeof(temp_dir), temp_dir);
    snprintf(root,sizeof(root),"%sbbport-damaged-%lu",temp_dir,(unsigned long)GetCurrentProcessId());
    snprintf(game,sizeof(game),"%s/game",root); snprintf(user,sizeof(user),"%s/user",root);
    snprintf(dvd,sizeof(dvd),"%s/dvdroot_ps4",game); snprintf(map,sizeof(map),"%s/map",dvd);
    mkdir(root,0755); mkdir(game,0755); mkdir(dvd,0755); mkdir(map,0755); mkdir(user,0755);
    snprintf(path,sizeof(path),"%s/whole.bin",map); put(path,4096);
    snprintf(path,sizeof(path),"%s/empty.bin",map); put(path,0);
    snprintf(path,sizeof(path),"%s/empty.txt",game); put(path,0);
    runtime_file_configure(game,user);
    unsigned char b[8192];

    /* a whole file read to its end, in chunks and in one read past the end: nothing to say */
    int fd=(int)do_open("/app0/dvdroot_ps4/map/whole.bin",0,0); assert(fd>=3);
    assert(do_read(fd,b,3000)==3000);
    assert(do_read(fd,b,3000)==1096);
    assert(do_read(fd,b,3000)==0);
    assert(do_pread(fd,b,64,4096)==0);
    assert(!do_close(fd));
    expect("whole file read to its end",NULL);

    /* an empty file outside dvdroot_ps4: not the game's data */
    fd=(int)do_open("/app0/empty.txt",0,0); assert(fd>=3);
    assert(do_read(fd,b,16)==0);
    assert(!do_close(fd));
    expect("empty file outside dvdroot_ps4",NULL);

    /* an empty game file: named at its open */
    fd=(int)do_open("/app0/dvdroot_ps4/map/empty.bin",0,0); assert(fd>=3);
    expect("empty game file",  "/app0/dvdroot_ps4/map/empty.bin");
    assert(do_read(fd,b,16)==0);
    assert(!do_close(fd));
    /* only the first one is kept */
    fd=(int)do_open("/app0/dvdroot_ps4/map/whole.bin",0,0); assert(fd>=3);
    assert(do_pread(fd,b,64,1<<20)==0);
    assert(!do_close(fd));
    expect("after a second damaged read","/app0/dvdroot_ps4/map/empty.bin");

    /* a read past the end of a game file (an archive cut short): named, by pread and by lseek + read */
    forget();
    fd=(int)do_open("/app0/dvdroot_ps4/map/whole.bin",0,0); assert(fd>=3);
    assert(do_pread(fd,b,64,1<<20)==0);
    assert(!do_close(fd));
    expect("pread past the end","/app0/dvdroot_ps4/map/whole.bin");
    forget();
    fd=(int)do_open("/app0/dvdroot_ps4/map/whole.bin",0,0); assert(fd>=3);
    assert(do_lseek(fd,8192,0)==8192);
    assert(do_read(fd,b,64)==0);
    assert(!do_close(fd));
    expect("lseek + read past the end","/app0/dvdroot_ps4/map/whole.bin");

    snprintf(path,sizeof(path),"%s/whole.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/empty.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/empty.txt",game); remove(path);
    rmdir(map); rmdir(dvd); rmdir(user); rmdir(game); rmdir(root);
    puts("damaged files test passed");
    return 0;
}
