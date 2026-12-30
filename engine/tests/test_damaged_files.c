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
static void forget(void) { noted_count=skipped_count=0; stuck_certain=0; damaged_count=0; memset(damaged,0,sizeof(damaged)); stuck_noted=0; stuck_path[0]=0; }
/* A converted copy: while it is in use the file's opens go to `converted_to` (bbport_zstd_files.cpp Redirect / Drop). */
static char converted_to[900];
static int converted_drops;
static int to_converted(const char *rest,char *host,size_t size) {
    if (!converted_to[0] || !strstr(rest,"c.emevd.dcx")) return 0;
    snprintf(host,size,"%s",converted_to); return 1;
}
static int drop_converted(const char *name) {
    if (!converted_to[0] || !strstr(name,"c.emevd.dcx")) return 0;
    converted_to[0]=0; ++converted_drops; return 1;
}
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

    /* which files the game may go on without: only picture, whatever way the name is written */
    {
        static const char *const picture[]={"/app0/dvdroot_ps4/map/m24_01_00_00/m24_01_00_00_001228.flver.dcx","map:/m24/x.FLVER",
            "maptpf:/m24/m24_9999.tpf","tpfbnd:/a_l.tpf","parts:/HD_M_1000.partsbnd","sfxbnd:/FRPG_SfxBnd_m24.ffxbnd","gparam:/m24.gparam"};
        static const char *const stop[]={"/app0/dvdroot_ps4/event/m24_00_00_00.emevd.dcx","hkxbnd:/h24_01_00_00/h24_01_00_00_000100.hkx",
            "chr:/c0000.chrbnd","chranibnd:/c0000.anibnd","objbnd:/o000100.objbnd","mapstudio:/m24_00_00_00.msb","param:/GameParam/GameParam.parambnd",
            "msg:/engus/item.msgbnd","map:/m24_00_00_00/m24_00_00_00.nva","aiscript:/aiCommon.luabnd","remo:/s24.remobnd","sound:/x.fsb",
            "shader:/GXShader.shaderbnd","x.dcx","tpf","",".tpf","/savedata/userdata0000"};
        for (size_t i=0;i<sizeof(picture)/sizeof(picture[0]);++i) assert(dcx_picture_only(picture[i]));
        for (size_t i=0;i<sizeof(stop)/sizeof(stop[0]);++i) assert(!dcx_picture_only(stop[i]));
    }
    /* a plain file under a .dcx name is a mod's business; zeros count only when nothing else is there */
    {
        uint8_t h[DCX_HEADER]={0};
        assert(dcx_state(h,0,0)==DCX_EMPTY && dcx_state(h,DCX_HEADER,5000)==DCX_ZEROS);
        h[70]=1; assert(dcx_state(h,DCX_HEADER,5000)==DCX_FINE);
        memcpy(h,"BND4",4); assert(dcx_state(h,64,64)==DCX_FINE);
    }
    /* a picture file is left out, noted once; an event file cut short opens, holds its load and is the note's file */
    forget();
    {
        uint8_t h[DCX_HEADER+100]={'D','C','X',0,0,1,0,0,0,0,0,0x18,0,0,0,0x24,0,0,0,0x44,0,0,0,0x4c,'D','C','S',0,0,0,2,0,0,0,0,100};
        runtime_dcx_unpacks=NULL;
        static const char *const name[]={"b.flver.dcx","b.emevd.dcx"};
        for (int i=0;i<2;++i) {
            snprintf(path,sizeof(path),"%s/%s",map,name[i]);
            FILE *f=fopen(path,"wb"); assert(f); assert(fwrite(h,1,DCX_HEADER+50,f)==DCX_HEADER+50); assert(!fclose(f));
        }
        for (int i=0;i<3;++i) assert(do_open("/app0/dvdroot_ps4/map/b.flver.dcx",0,0)==-ENOENT);
        assert(!strcmp(runtime_file_skipped(0),"b.flver.dcx") && !runtime_file_skipped(1));
        expect("a picture file cut short",NULL);
        const int fd=(int)do_open("/app0/dvdroot_ps4/map/b.emevd.dcx",0,0); assert(fd>=3); assert(!do_close(fd));
        expect("an event file cut short","/app0/dvdroot_ps4/map/b.emevd.dcx");
        assert(runtime_file_damaged_certain() && !runtime_file_skipped(1));
        for (int i=0;i<2*DAMAGED_MAX;++i) {  /* more than the table holds: still left out */
            char many[64]; snprintf(many,sizeof(many),"map:/m24/n%d.flver.dcx",i);
            assert(runtime_file_note_damaged(many,"does not unpack")==1);
        }
        assert(runtime_file_skipped(DAMAGED_MAX-2) && !runtime_file_skipped(DAMAGED_MAX-1));
        for (int i=0;i<2;++i) { snprintf(path,sizeof(path),"%s/%s",map,name[i]); remove(path); }
    }
    forget();
    /* a converted copy whose header is no packed file's (the game would never finish loading it): the original, at the same
     * open and without a word on the screen; one that is whole is used; the same bytes in the game folder are left alone */
    {
        uint8_t h[DCX_HEADER+100]={'D','C','X',0,0,1,0,0,0,0,0,0x18,0,0,0,0x24,0,0,0,0x44,0,0,0,0x4c,'D','C','S',0,0,0,2,0,0,0,0,100};
        const char *guest="/app0/dvdroot_ps4/map/c.emevd.dcx";
        char copy[900]; snprintf(copy,sizeof(copy),"%s/converted.bin",root);
        snprintf(path,sizeof(path),"%s/c.emevd.dcx",map);
        h[DCX_HEADER]=1;
        FILE *f=fopen(path,"wb"); assert(f); assert(fwrite(h,1,sizeof(h),f)==sizeof(h)); assert(!fclose(f));
        runtime_file_redirect=to_converted; runtime_file_redirect_drop=drop_converted;
        for (int i=0;i<7;++i) {
            uint8_t c[DCX_HEADER+100]; memcpy(c,h,sizeof(c)); c[DCX_HEADER]=2;
            if (i==1) c[0]=0x7f;                        /* not DCX */
            if (i==2) c[0x19]=9;                        /* not DCS */
            if (i==3) c[5]=2;                           /* a version the game refuses */
            if (i==4) c[0x23]=99;                       /* shorter than the file */
            if (i==5) memset(c,0,DCX_HEADER);
            if (i==6) memset(c,0xe5,sizeof(c));
            f=fopen(copy,"wb"); assert(f); assert(fwrite(c,1,sizeof(c),f)==sizeof(c)); assert(!fclose(f));
            snprintf(converted_to,sizeof(converted_to),"%s",copy); converted_drops=0;
            for (int again=0;again<2;++again) {
                const int fd=(int)do_open(guest,0,0); assert(fd>=3);
                assert(do_pread(fd,b,1,DCX_HEADER)==1 && b[0]==(i ? 1 : 2));
                assert(!do_close(fd));
            }
            assert(converted_drops==(i ? 1 : 0));
            expect("a converted copy with a refused header",NULL);
            assert(!runtime_file_skipped(0) && !noted_count);
        }
        converted_to[0]=0; h[0]=0x7f;                   /* a mod's or the game's own file: opened as it is */
        f=fopen(path,"wb"); assert(f); assert(fwrite(h,1,sizeof(h),f)==sizeof(h)); assert(!fclose(f));
        const int fd=(int)do_open(guest,0,0); assert(fd>=3); assert(!do_close(fd));
        runtime_file_redirect=NULL; runtime_file_redirect_drop=NULL;
        remove(path); remove(copy);
    }
    /* an open refused for another reason than "not found" is named, the first 16 times (a file held by another program) */
    {
        snprintf(path,sizeof(path),"%s/whole.bin",map);
        HANDLE held=CreateFileA(path,GENERIC_READ,0,NULL,OPEN_EXISTING,0,NULL); assert(held!=INVALID_HANDLE_VALUE);
        char out[900]; snprintf(out,sizeof(out),"%s/log.txt",root);
        fflush(stdout); const int keep=dup(1), to=open(out,O_WRONLY|O_CREAT|O_TRUNC,0644); assert(keep>=0 && to>=0); dup2(to,1);
        for (int i=0;i<40;++i) assert(do_open(whole,0,0)==-EACCES);
        assert(do_open("/app0/dvdroot_ps4/map/none.bin",0,0)==-ENOENT);
        fflush(stdout); dup2(keep,1); close(keep); close(to); CloseHandle(held);
        char line[1024]; int named=0; FILE *f=fopen(out,"r"); assert(f);
        while (fgets(line,sizeof(line),f)) named+=strstr(line,"map/whole.bin) failed: ")!=NULL;
        fclose(f); remove(out);
        printf("refused opens named: %d\n",named); assert(named==16);
    }

    snprintf(path,sizeof(path),"%s/whole.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/empty.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/other.bin",map); remove(path);
    snprintf(path,sizeof(path),"%s/empty.txt",game); remove(path);
    rmdir(map); rmdir(dvd); rmdir(user); rmdir(game); rmdir(root);
    puts("damaged files test passed");
    return 0;
}
