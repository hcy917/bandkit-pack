#include <assert.h>
#include <string.h>
/* A host process has no Supervisor context at constructor time. */
#include "canopus_module_entry.h"
#undef CANOPUS_MODULE_ENTRY
#define CANOPUS_MODULE_ENTRY(descriptor_)
#define BP_P65_043 1
#define CANOPUS_TARGET_ID "redmi-watch-6-3.100.043"
#include "../src/bandhost.c"
static unsigned hits;
static int fail;
static int next_open(void *drv, const char *path, int mode) {
    (void)drv;
    if (seq(path,"data/bandkit_pack/themes/test/access_card_01.bin")) {
        assert(mode==2); hits++; return fail ? -1 : 42;
    }
    return 7;
}
int main(void) {
    int driver;
    s_driver=&driver; s_armed=1; s_orig=(uintptr_t)next_open; s_ready_mask=1;
    strcpy(s_src[0],"/resource/app/nfccard/access_card_01.bin");
    strcpy(s_dst[0],"/data/bandkit_pack/themes/test/access_card_01.bin");
    assert(bp_open(&driver,s_src[0]+1,2)==42);
    assert(bp_open(&driver,s_src[0]+1,1)==7);
    assert(bp_open(&driver,"other/access_card_01.bin",2)==7);
    assert(bp_open(NULL,s_src[0]+1,2)==7 && hits==1);
    fail=1;assert(bp_open(&driver,s_src[0]+1,2)==7 && hits==2);
    s_armed=0;assert(bp_open(&driver,s_src[0]+1,2)==7 && hits==2);
}
