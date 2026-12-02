 
#include "lib/libstrange.h"

static int fails = 0;
static void ok(int cond, const char *what) {
    printf("  [%s] %s\n", cond ? "ok" : "FAIL", what);
    if (!cond) fails++;
}

void _start(void) {
    int W = SYS->gfx_width(), H = SYS->gfx_height();
    unsigned long fbbytes = (unsigned long)W * H * 4u;
    unsigned long zbytes  = (unsigned long)W * H * 4u;

    unsigned char *fb = SYS->mmap(0, fbbytes, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS);
    unsigned char *zb = SYS->mmap(0, zbytes, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS);
    printf("t_mmap2: colour=%p depth=%p\n", fb, zb);
    ok(fb != 0 && fb != (void *)-1, "colour mapping");
    ok(zb != 0 && zb != (void *)-1, "depth mapping");

    if (fb && fb != (void *)-1) {
         
        fb[0] = 0xA5;
        fb[fbbytes - 1] = 0x5A;
        ok(fb[0] == 0xA5 && fb[fbbytes - 1] == 0x5A,
           "both ends of the colour mapping are writable");
        ok(fb[fbbytes / 2] == 0, "the middle is still zero -- no aliasing");
        ok(SYS->munmap(fb, fbbytes) == 0, "munmap the colour mapping");
    }

    printf("t_mmap2:%s\n", fails ? "FAIL" : "ok");

     
    SYS->spawn_next("t_map.self");
    st_exit();
}