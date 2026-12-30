/* The save's description, icon and save memory (src/runtime_savedata.c) when a write fails: the description and the icon stay
 * as they were, a failed close of the save memory is reported. Temporary folder only.
 * ninja -C out/gpu save-metadata-test && out/gpu/save-metadata-test */
#include "../src/runtime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* A full disk: small writes sit in the stream's buffer, so the flush or the close reports it and the data is lost. */
static int full_disk;
static FILE *test_fopen(const char *path,const char *mode) { return fopen(path,mode); }
static int lose(FILE *f) { (void)f; return EOF; }
static size_t test_fwrite(const void *p,size_t one,size_t n,FILE *f) { return full_disk ? n : fwrite(p,one,n,f); }
static int test_fflush(FILE *f) { return full_disk ? lose(f) : fflush(f); }
static int test_fclose(FILE *f) { const int r=fclose(f); return full_disk ? EOF : r; }
#define fopen test_fopen
#define fwrite test_fwrite
#define fflush test_fflush
#define fclose test_fclose
#include "../src/runtime_savedata.c"
#undef fopen
#undef fwrite
#undef fflush
#undef fclose

static char user[512];
const char *runtime_file_user_dir(void) { return user; }
const char *runtime_savepolicy_dir(void) { return "savedata"; }
void runtime_savepolicy_start(void) {}
int runtime_savepolicy_side_files(const char *u,const char *f) { (void)u; (void)f; return 0; }
int runtime_file_mount(const char *guest,const char *host) { (void)guest; (void)host; return 0; }
void runtime_file_unmount(const char *guest) { (void)guest; }
uintptr_t runtime_lookup(const RuntimeExport *table,size_t size,const char *name) { (void)table; (void)size; (void)name; return 0; }

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
int main(void) {
    char temp[MAX_PATH]; assert(GetTempPathA(sizeof(temp),temp));
    snprintf(user,sizeof(user),"%sbb-save-metadata-%lu",temp,(unsigned long)GetCurrentProcessId());
    assert(!mkdir(user,0755));
    runtime_savedata_configure("CUSA00207");
    assert(!save_initialize(NULL));
    DirName dir={"SPRJ0005"}; MountResult mounted;
    assert(!save_mount2(&(Mount2){.user=1,.dir=&dir,.mode=MODE_CREATE2},&mounted));
    Param p; const char *meta=slots[0].meta;
    CHECK(!save_set_param(&mounted.point,1,"Bloodstained",12) && !read_param(meta,&p) && !strcmp(p.title,"Bloodstained"));
    const Icon first={"first icon",10,10}, second={"other icon",10,10};
    CHECK(!save_icon(&mounted.point,&first));
    full_disk=1;
    save_set_param(&mounted.point,1,"Lost",4);
    const int32_t icon=save_icon(&mounted.point,&second);
    full_disk=0;
    CHECK(!read_param(meta,&p) && !strcmp(p.title,"Bloodstained"));
    CHECK(icon==ERR_INTERNAL);
    char path[700],got[16]={0}; snprintf(path,sizeof(path),"%s/icon0.png",meta);
    FILE *f=fopen(path,"rb"); CHECK(f && fread(got,1,15,f)==10 && !strcmp(got,"first icon")); fclose(f);
    CHECK(!save_set_param(&mounted.point,1,"Next",4) && !read_param(meta,&p) && !strcmp(p.title,"Next"));
    CHECK(!memory_setup(1,64,NULL) && !memory_set(1,"data",4,0));
    full_disk=1; const int32_t memory=memory_set(1,"lost",4,0); full_disk=0;
    CHECK(memory==ERR_INTERNAL);
    CHECK(!memory_get(1,got,4,0));
    assert(!runtime_win_remove_tree(user));
    puts("PASS: a save's description and icon stay when writing them fails");
    return 0;
}
