/* Real Windows save writes: commit, existing readers, crash remnants, backup activity, and writes that fail. */
#include "../src/runtime.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* A full disk or a lost drive: the call `fault` names fails (SHORT_WRITE: half of it is written) once `fault_skip`
 * calls of it went through. */
enum { NO_FAULT, WRITE, SHORT_WRITE, PWRITE, SHORT_PWRITE, FTRUNCATE, TRUNCATE, FSYNC };
static int fault, fault_skip;
static int faulty(int what) { return fault==what && fault_skip--<=0; }
static int no_space(void) { errno=ENOSPC; return -1; }
static ssize_t test_write(int fd,const void *b,size_t n) {
    return faulty(WRITE) ? no_space() : write(fd,b,(unsigned)(faulty(SHORT_WRITE) ? (n+1)/2 : n));
}
static int64_t test_pwrite(int fd,const void *b,size_t n,int64_t at) {
    return faulty(PWRITE) ? no_space() : runtime_win_pwrite(fd,b,faulty(SHORT_PWRITE) ? (n+1)/2 : n,at);
}
static int test_ftruncate(int fd,int64_t n) { return faulty(FTRUNCATE) ? no_space() : _chsize_s(fd,n) ? -1 : 0; }
static int test_truncate(const char *path,int64_t n) { return faulty(TRUNCATE) ? no_space() : truncate(path,n); }
static int test_fsync(int fd) { return faulty(FSYNC) ? no_space() : _commit(fd); }
#undef write
#undef pwrite
#undef ftruncate
#undef truncate
#undef fsync
#define write test_write
#define pwrite test_pwrite
#define ftruncate test_ftruncate
#define truncate test_truncate
#define fsync test_fsync
#include "../src/runtime_file.c"
#undef write
#undef truncate

static int32_t guest_errno;
int runtime_memory_guest_writable(uintptr_t address,uint64_t size) { (void)address; (void)size; return 1; }
int32_t *runtime_errno(void) { return &guest_errno; }
int32_t runtime_guest_errno(int error) { return error; }
void runtime_memory_note_write(uintptr_t address,uint64_t size) { (void)address; (void)size; }
/* The guest-save world-state fix (runtime_savepolicy.c): nothing to fix, or `fix_result`; -4: stopped while it rewrote. */
static int fix_result;
int runtime_savepolicy_world_fix_file(const char *temp,const char *target) {
    (void)target;
    if (fix_result==-4) { FILE *f=fopen(temp,"r+b"); assert(f); fputs("XX",f); fclose(f); }
    return fix_result;
}
/* Lantern's streaming statistics and prefetch (runtime_file.c): no loader threads here, and no
 * prefetch thread is ever started. */
int runtime_thread_is_loader(void) { return 0; }
uint64_t host_monotonic_ns(void) { return 0; }
int host_thread_start(HostThread *thread,size_t stack,void *(*entry)(void *),void *argument) {
    (void)thread; (void)stack; (void)entry; (void)argument; return -1;
}
void host_thread_detach(HostThread thread) { (void)thread; }
void bbnet_configure(const char *app0,const char *user) { (void)app0; (void)user; }
uintptr_t runtime_lookup(const RuntimeExport *table,size_t size,const char *name) {
    for (size_t i=0;i<size;++i) if (!strcmp(table[i].name,name)) return (uintptr_t)table[i].function;
    return 0;
}
static void expect_file(const char *path,const char *expected) {
    char value[64]={0}; FILE *file=fopen(path,"rb"); assert(file);
    fread(value,1,sizeof(value)-1,file); fclose(file); assert(!strcmp(value,expected));
}
static void put_file(const char *path,const char *text) {
    FILE *file=fopen(path,"wb"); assert(file); fputs(text,file); assert(!fclose(file));
}
static int temps_in(const char *root) {
    int n=0; DIR *dir=opendir(root); assert(dir);
    for (struct dirent *entry;(entry=readdir(dir));) n+=temp_name(entry->d_name);
    closedir(dir); return n;
}
/* A save whose writing failed anywhere never replaces the good one, and the next save works again. */
static void failed_writes(const char *root) {
    static const char *const names[]={"","write","short write","pwrite","short pwrite","ftruncate","truncate by path","fsync"};
    char save[600],backup[600];
    snprintf(save,sizeof(save),"%s/userdata0000",root); snprintf(backup,sizeof(backup),"%s/backup0000",root);
    for (int what=WRITE;what<=FSYNC;++what) for (int truncating=0;truncating<2;++truncating) for (int skip=0;skip<2;++skip) {
        put_file(save,"original");
        int fd=(int)do_open("/savedata0/userdata0000",2|(truncating ? 0x400 : 0),0); assert(fd>=3);
        fault=what; fault_skip=skip;
        int failed=0; /* the game's calls: each one of the kind twice, good ones after the bad one too */
        for (int i=0;i<2;++i) {
            failed|=do_write(fd,"abcd",4)!=4;
            failed|=do_pwrite(fd,"efgh",4,4)!=4;
            failed|=do_ftruncate(fd,8)!=0;
            failed|=do_truncate("/savedata0/userdata0000",8)!=0;
            failed|=do_fsync(fd)!=0;
        }
        fault=NO_FAULT;
        assert(failed);
        assert(do_write(fd,"more",4)==4);
        const int64_t closed=do_close(fd);
        if (closed>=0) { printf("FAIL: a save went over the good one after a failed %s (%d good before it)\n",names[what],skip); exit(1); }
        expect_file(save,"original"); assert(!temps_in(root));
        fd=(int)do_open("/savedata0/userdata0000",2|0x400,0); assert(fd>=3);
        assert(do_write(fd,"next",4)==4 && !do_close(fd)); expect_file(save,"next");
    }
    /* The copy of the old file at the open: refused there, nothing left behind. */
    static const int copy_faults[]={WRITE,SHORT_WRITE};
    for (int i=0;i<2;++i) {
        put_file(save,"original"); fault=copy_faults[i]; fault_skip=0;
        int fd=(int)do_open("/savedata0/userdata0000",2,0); fault=NO_FAULT;
        /* half a write goes on with the rest: the copy is whole */
        if (copy_faults[i]==WRITE) assert(fd==-ENOSPC); else { assert(fd>=3); assert(!do_close(fd)); }
        expect_file(save,"original"); assert(!temps_in(root));
    }
    /* The game's own order (0x2842B80): the backup goes, the save becomes the backup, then the new save is written. It
     * looks at the writes, not at the close, and reads the backup when the save is missing (0x283FF80). After a failed
     * save the good one is the backup; the next save finds no save to rename and leaves that backup alone. */
    put_file(save,"original"); unlink(backup);
    assert(!do_rename("/savedata0/userdata0000","/savedata0/backup0000"));
    int fd=(int)do_open("/savedata0/userdata0000",1|0x200|0x400,0644); assert(fd>=3);
    assert(do_write(fd,"to",2)==2);
    fault=WRITE; fault_skip=0; assert(do_write(fd,"rn",2)==-ENOSPC); fault=NO_FAULT;
    assert(do_close(fd)<0);
    GuestStat st;
    assert(do_stat("/savedata0/userdata0000",&st)==-ENOENT); expect_file(backup,"original");
    fd=(int)do_open("/savedata0/userdata0000",1|0x200|0x400,0644); assert(fd>=3);
    assert(do_write(fd,"next",4)==4 && !do_close(fd));
    expect_file(save,"next"); expect_file(backup,"original"); assert(!temps_in(root));
    unlink(save); unlink(backup);
    puts("PASS: a save whose writing failed never replaces the good one");
}
/* Only a fix that broke the copy (-4) stops the save; "does not apply" (-3..-1), "nothing to do" and "done" do not. */
static void world_fix_results(const char *root) {
    char save[600]; snprintf(save,sizeof(save),"%s/userdata0000",root);
    for (fix_result=-4;fix_result<=1;++fix_result) {
        put_file(save,"original");
        int fd=(int)do_open("/savedata0/userdata0000",2|0x400,0); assert(fd>=3);
        assert(do_write(fd,"complete",8)==8);
        const int64_t closed=do_close(fd);
        if ((closed<0)!=(fix_result==-4)) { printf("FAIL: world fix %d, close %lld\n",fix_result,(long long)closed); exit(1); }
        expect_file(save,fix_result==-4 ? "original" : "complete"); assert(!temps_in(root));
    }
    fix_result=0; unlink(save);
    puts("PASS: a world fix that broke the copy keeps the old save");
}
/* save_commit_async=1: a file closed a moment ago is still on its way to its name. Whatever comes next by path sees it. */
static int async_child(const char *root) {
    _putenv("BB_SAVE_COMMIT_ASYNC=1"); _putenv("BB_SAVE_IO_DELAY_MS=300");
    runtime_file_configure(root,root);
    assert(!runtime_file_mount("/savedata0",root));
    char save[600],backup[600]; snprintf(save,sizeof(save),"%s/pair",root); snprintf(backup,sizeof(backup),"%s/pair-old",root);
    put_file(save,"AB");
    int fd=(int)do_open("/savedata0/pair",2,0); assert(fd>=3 && do_pwrite(fd,"X",1,0)==1 && !do_close(fd));
    fd=(int)do_open("/savedata0/pair",2,0); assert(fd>=3 && do_pwrite(fd,"Y",1,1)==1 && !do_close(fd));
    char got[8]={0};
    fd=(int)do_open("/savedata0/pair",0,0); assert(fd>=3 && do_read(fd,got,2)==2 && !do_close(fd));
    if (strcmp(got,"XY")) { printf("FAIL: two saves in a row in the background gave %s\n",got); return 1; }
    fd=(int)do_open("/savedata0/pair",2|0x400,0); assert(fd>=3 && do_write(fd,"new",3)==3 && !do_close(fd));
    assert(!do_rename("/savedata0/pair","/savedata0/pair-old")); expect_file(backup,"new");
    runtime_savecommit_flush();
    assert(access(save,0)); /* nothing comes back under the old name */
    fd=(int)do_open("/savedata0/pair",2|0x200,0644); assert(fd>=3 && do_write(fd,"n",1)==1 && !do_close(fd));
    assert(!path_op("/savedata0/pair",2,0)); runtime_savecommit_flush(); assert(access(save,0));
    unlink(backup);
    return 0;
}
int main(int argc,char **argv) {
    char root[512],save[600];
    if (argc==3) return async_child(argv[2]);
    if (argc==2) {
        runtime_file_configure(argv[1],argv[1]);
        assert(!runtime_file_mount("/savedata0",argv[1]));
        int fd=(int)do_open("/savedata0/slot",2,0); assert(fd>=3);
        assert(do_pwrite(fd,"partial",7,0)==7);
        _exit(0); /* Skip the guest close and simulate process termination during a save. */
    }
    char temp[MAX_PATH]; assert(GetTempPathA(sizeof(temp),temp));
    snprintf(root,sizeof(root),"%sbb-atomic-save-%lu",temp,(unsigned long)GetCurrentProcessId());
    assert(!mkdir(root,0755));
    snprintf(save,sizeof(save),"%s/slot",root);
    FILE *file=fopen(save,"wb"); assert(file); fputs("original",file); fclose(file);
    runtime_file_configure(root,root);
    assert(!runtime_file_mount("/savedata0",root));
    int reader=(int)do_open("/savedata0/slot",0,0); assert(reader>=3);
    int writer=(int)do_open("/savedata0/slot",2,0); assert(writer>=3);
    uint64_t generation; int open_writes;
    runtime_file_save_activity(&generation,&open_writes); assert(open_writes==1);
    assert(do_pwrite(writer,"complete",8,0)==8);
    expect_file(save,"original");
    assert(!do_close(writer));
    expect_file(save,"complete");
    char old[16]={0}; assert(do_read(reader,old,8)==8 && !strcmp(old,"original"));
    assert(!do_close(reader));
    runtime_file_save_activity(&generation,&open_writes); assert(open_writes==0);
    writer=(int)do_open("/savedata0/slot",2,0); assert(writer>=3);
    assert(!do_close(writer)); expect_file(save,"complete");
    char exe[MAX_PATH],command[1300]; assert(GetModuleFileNameA(NULL,exe,sizeof(exe)));
    snprintf(command,sizeof(command),"\"%s\" \"%s\"",exe,root);
    STARTUPINFOA startup={.cb=sizeof(startup)}; PROCESS_INFORMATION child;
    assert(CreateProcessA(NULL,command,NULL,NULL,FALSE,CREATE_NO_WINDOW,NULL,NULL,&startup,&child));
    assert(WaitForSingleObject(child.hProcess,10000)==WAIT_OBJECT_0);
    DWORD status; assert(GetExitCodeProcess(child.hProcess,&status) && !status);
    CloseHandle(child.hThread); CloseHandle(child.hProcess);
    expect_file(save,"complete");
    int remnants=0; DIR *dir=opendir(root); assert(dir);
    for (struct dirent *entry;(entry=readdir(dir));) remnants+=temp_name(entry->d_name);
    closedir(dir); assert(remnants==1);
    runtime_file_unmount("/savedata0");
    assert(!runtime_file_mount("/savedata0",root));
    dir=opendir(root); assert(dir);
    for (struct dirent *entry;(entry=readdir(dir));) assert(!temp_name(entry->d_name));
    closedir(dir); expect_file(save,"complete");
    writer=(int)do_open("/savedata0/slot",2|0x400,0); assert(writer>=3);
    assert(!do_close(writer)); expect_file(save,"");
    writer=(int)do_open("/savedata0/new-empty",2|0x200,0644); assert(writer>=3);
    assert(!do_close(writer));
    char created[600]; snprintf(created,sizeof(created),"%s/new-empty",root); expect_file(created,"");
    failed_writes(root);
    world_fix_results(root);
    snprintf(command,sizeof(command),"\"%s\" --async \"%s\"",exe,root);
    startup.dwFlags=STARTF_USESTDHANDLES; startup.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE); startup.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    fflush(stdout);
    assert(CreateProcessA(NULL,command,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,NULL,&startup,&child));
    assert(WaitForSingleObject(child.hProcess,20000)==WAIT_OBJECT_0);
    assert(GetExitCodeProcess(child.hProcess,&status) && !status);
    CloseHandle(child.hThread); CloseHandle(child.hProcess);
    assert(!runtime_win_remove_tree(root));
    puts("PASS: atomic save commit, existing reader, interrupted write, stale cleanup and backup activity");
}
