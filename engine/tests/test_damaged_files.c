/* A damaged game copy (clinic NW-9c4f91d): each empty game file, or one read past its end, is named once (the
 * "Game files:" lines); the one the game keeps reopening (its load never ends) is kept for the overlay's note
 * (runtime_file_damaged). A whole file read to its end, a file opened once or twice, or a file outside
 * dvdroot_ps4 is not that one. */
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
static int unpacks_answer;
static size_t unpacks_size;
static uint32_t unpacks_to;
static int unpacks(const uint8_t *packed,size_t size,uint32_t to) { (void)packed; unpacks_size=size; unpacks_to=to; return unpacks_answer; }
static void forget(void) { damaged_count=0; memset(damaged,0,sizeof(damaged)); stuck_noted=0; stuck_path[0]=0; }
static unsigned seen(const char *guest) {
    for (unsigned i=0;i<damaged_count;++i) if (!strcmp(damaged[i].path,guest)) return damaged[i].seen;
    return 0;
}
static void expect(const char *what, const char *path) {
    const char *got=runtime_file_damaged();
    printf("%s: %s\n",what,got ? got : "(none)");
    if (!path) assert(!got);
    else assert(got && !strcmp(got,path));
}
/* The game's retry: open, a read that brings nothing, close. */
static void reopen(const char *guest, int64_t at) {
    unsigned char b[64];
    int fd=(int)do_open(guest,0,0); assert(fd>=3);
    assert((at<0 ? do_read(fd,b,sizeof(b)) : do_pread(fd,b,sizeof(b),at))==0);
    assert(!do_close(fd));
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
    snprintf(path,sizeof(path),"%s/other.bin",map); put(path,0);
    snprintf(path,sizeof(path),"%s/empty.txt",game); put(path,0);
    runtime_file_configure(game,user);
    unsigned char b[8192];
    const char *whole="/app0/dvdroot_ps4/map/whole.bin", *empty="/app0/dvdroot_ps4/map/empty.bin",
               *other="/app0/dvdroot_ps4/map/other.bin";

    /* a whole file read to its end, in chunks and once past the end: nothing to say, again and again */
    for (int n=0;n<2*DAMAGED_STUCK;++n) {
        int fd=(int)do_open(whole,0,0); assert(fd>=3);
        assert(do_read(fd,b,3000)==3000);
        assert(do_read(fd,b,3000)==1096);
        assert(do_read(fd,b,3000)==0);
        assert(do_pread(fd,b,64,4096)==0);
        assert(!do_close(fd));
    }
    assert(!seen(whole));
    expect("whole file read to its end",NULL);

    /* an empty file outside dvdroot_ps4: not the game's data */
    for (int n=0;n<2*DAMAGED_STUCK;++n) reopen("/app0/empty.txt",-1);
    assert(!damaged_count);
    expect("empty file outside dvdroot_ps4",NULL);

    /* an empty game file the game skips (opened twice): named in the log, not the stuck one */
    reopen(other,-1); reopen(other,-1);
    assert(seen(other)==2);
    expect("empty game file opened twice",NULL);

    /* the empty game file the game reopens every frame: counted once per open (not again for its read) */
    for (int n=1;n<DAMAGED_STUCK;++n) reopen(empty,-1);
    assert(seen(empty)==DAMAGED_STUCK-1);
    expect("empty game file opened 15 times",NULL);
    reopen(empty,-1);
    expect("empty game file opened 16 times",empty);
    /* only the first stuck file is kept */
    for (int n=0;n<DAMAGED_STUCK;++n) reopen(other,-1);
    expect("another one reopened afterwards",empty);

    /* a game file read past its end (an archive cut short), by pread and by lseek + read */
    forget();
    for (int n=0;n<DAMAGED_STUCK;++n) reopen(whole,1<<20);
    expect("pread past the end, 16 times",whole);
    forget();
    for (int n=0;n<DAMAGED_STUCK;++n) {
        int fd=(int)do_open(whole,0,0); assert(fd>=3);
        assert(do_lseek(fd,8192,0)==8192);
        assert(do_read(fd,b,64)==0);
        assert(!do_close(fd));
    }
    expect("lseek + read past the end, 16 times",whole);

    /* a packed file (.dcx) as long as its header says opens; a shorter one is a missing file for the game (it would wait
     * for the rest for ever); the same bytes under another name are not looked at */
    {
        const char *dcx="/app0/dvdroot_ps4/map/a.flver.dcx";
        uint8_t h[DCX_HEADER+100]={'D','C','X',0,0,1,0,0,0,0,0,0x18,0,0,0,0x24,0,0,0,0x44,0,0,0,0x4c,'D','C','S',0,0,0,2,0,0,0,0,100};
        assert(dcx_length(h,sizeof(h))==DCX_HEADER+100 && dcx_length(h,20)==0);
        const size_t sizes[]={DCX_HEADER+100,DCX_HEADER+99,DCX_HEADER,40,0,DCX_HEADER+100};
        for (int i=0;i<6;++i) {
            if (i==5) memset(h,0,sizeof(h));  /* reserved, never filled */
            snprintf(path,sizeof(path),"%s/a.flver.dcx",map);
            FILE *f=fopen(path,"wb"); assert(f); assert(fwrite(h,1,sizes[i],f)==sizes[i]); assert(!fclose(f));
            const int fd=(int)do_open(dcx,0,0);
            if (i==0) { assert(fd>=3); assert(do_read(fd,b,sizeof(b))==(int64_t)sizes[0]); assert(!do_close(fd)); }
            else assert(fd==-ENOENT);
            remove(path);
        }
        /* a mod's file whose header claims more than there is, but which unpacks in full, is not damaged */
        for (int i=0;i<2;++i) {
            runtime_dcx_unpacks=unpacks; unpacks_answer=i;
            snprintf(path,sizeof(path),"%s/a.flver.dcx",map);
            FILE *f=fopen(path,"wb"); assert(f);
            memcpy(h,"DCX",4); memcpy(h+0x18,"DCS",4); h[0x1f]=77; h[0x23]=100;
            assert(fwrite(h,1,DCX_HEADER+60,f)==DCX_HEADER+60); assert(!fclose(f));
            const int fd=(int)do_open(dcx,0,0);
            assert(unpacks_size==60 && unpacks_to==77);
            if (i) { assert(fd>=3); assert(!do_close(fd)); } else assert(fd==-ENOENT);
            remove(path);
        }
        snprintf(path,sizeof(path),"%s/a.bin",map);
        FILE *f=fopen(path,"wb"); assert(f); assert(fwrite(h,1,90,f)==90); assert(!fclose(f));
        const int fd=(int)do_open("/app0/dvdroot_ps4/map/a.bin",0,0); assert(fd>=3); assert(!do_close(fd));
        remove(path);
    }

    snprintf(path,sizeof(path),"%s/whole.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/empty.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/other.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/empty.txt",game); remove(path);
    rmdir(map); rmdir(dvd); rmdir(user); rmdir(game); rmdir(root);
    puts("damaged files test passed");
    return 0;
}
