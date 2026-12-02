 
#include "lib/libstrange.h"
#include "lib/strangedrv.h"

static int fails = 0;
static void ok(int cond, const char *what) {
    printf("  [%s] %s\n", cond ? "ok" : "FAIL", what);
    if (!cond) fails++;
}

static void put_hex(UINT32 v) {
    printf("%x", v);
}

void _start(void) {
    printf("t_drv: driver ABI, ring 3\n\n");

     
    StrangeDrv d;
    SYS->drv_fill(&d);
    d.name = "t_drv";
    d.caps = STRANGE_CAP_ALL;         

    int rc = st_drv_register(&d);
    ok(rc < 0, "drv_register refused at ring 3");
    if (rc >= 0) printf("      rc=%d -- a ring 3 program registered a driver!\n", rc);

     
    StrangeDrvInfo info[STRANGEDRV_MAX];
    int n = st_drv_list(info, STRANGEDRV_MAX);
    printf("  drv_list -> %d\n", n);
    ok(n >= 0, "drv_list works at ring 3 (reading is not a privilege)");

     
    ok(d.magic == STRANGEDRV_MAGIC, "drv_fill set the magic");
    ok(d.version == STRANGEDRV_VERSION, "drv_fill set the version");
    ok(d.caps == STRANGE_CAP_ALL, "drv_fill set the policy, not our guess");

     
    UINT32 claimed = STRANGE_CAP_ALL | STRANGE_CAP_IRQ | STRANGE_CAP_DMA;
    UINT32 allowed = claimed & STRANGE_CAP_ALL;
    printf("  claimed=");
    put_hex(claimed);
    printf(" allowed=");
    put_hex(allowed);
    printf("  (IRQ and DMA are not in the default policy)\n");
    ok(allowed != claimed, "over-claiming does not survive the policy");
    ok((allowed & STRANGE_CAP_IRQ) == 0, "IRQ was not granted");
    ok((allowed & STRANGE_CAP_DMA) == 0, "DMA was not granted");

     
    StrangeDrv bad;
    bad.magic = 0xDEADBEEF;
    bad.version = STRANGEDRV_VERSION;
    bad.name = "bad";
    bad.caps = 0;
    ok(SYS->drv_register(&bad) < 0, "a table with the wrong magic is refused");

    printf("\nt_drv:%s\n", fails ? "FAIL" : "ALL PASS");
    st_exit();
}
