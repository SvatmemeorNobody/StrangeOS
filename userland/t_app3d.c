 
#include "lib/libstrange.h"

 
#define PROT_READ     1
#define PROT_WRITE    2
#define MAP_PRIVATE   0x02
#define MAP_ANONYMOUS 0x20

typedef unsigned int u32;

 
typedef void (*sw3d_begin_frame_fn)(u32 *fb, u32 stride, float *zb,
                                    int W, int H, u32 bg);
typedef void (*sw3d_render_cube_fn)(u32 *fb, u32 stride, float *zb,
                                    int W, int H, float angle);

static sw3d_begin_frame_fn begin_frame;
static sw3d_render_cube_fn  render_cube;

static int fails = 0;
static void ok(int cond, const char *what) {
    printf("  [%s] %s\n", cond ? "ok" : "FAIL", what);
    if (!cond) fails++;
}

void _start(void) {
     
    const int W = 320, H = 240;
    u32 fbbytes = (u32)(W * H * 4);
    u32 zbytes  = (u32)(W * H * 4);

    u32 *fb = (u32 *)SYS->mmap(0, fbbytes, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS);
    float *zb = (float *)SYS->mmap(0, zbytes, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS);
    ok(fb != 0 && fb != (u32 *)-1, "mmap colour buffer");
    ok(zb != 0 && zb != (float *)-1, "mmap depth buffer");
    if (!fb || !zb) { printf("t_app3d:FAIL\n"); st_exit(); }
    printf("  fb=%p zb=%p %dx%d\n", (void *)fb, (void *)zb, W, H);

    begin_frame = (sw3d_begin_frame_fn)SYS->dyn_bind("sw3d_begin_frame");
    render_cube = (sw3d_render_cube_fn)SYS->dyn_bind("sw3d_render_cube");
    ok(begin_frame != 0, "dyn_bind(sw3d_begin_frame)");
    ok(render_cube != 0, "dyn_bind(sw3d_render_cube)");
    ok(SYS->dyn_bind("sw3d_no_such_symbol") == 0, "unknown symbol binds to 0");
    if (!begin_frame || !render_cube) { printf("t_app3d:FAIL\n"); st_exit(); }

    u32 bg = 0x1a1a2e;                 /* dark blue-grey, same as sw3d.c */

    begin_frame(fb, (u32)W, zb, W, H, bg);
    render_cube(fb, (u32)W, zb, W, H, 0.35f);

     
    int lit = 0, bg_seen = 0;
    for (int i = 0; i < W * H; i++) {
        u32 p = fb[i];
        if (p == bg) bg_seen++;
        else if ((p & 0xFFFFFF) != 0) lit++;
    }
    printf("  lit=%d bg=%d of %d\n", lit, bg_seen, W * H);

    ok(lit > 1000, "cube drew a plausible number of pixels");
    ok(bg_seen > 1000, "background survived (cube is not full-screen)");

    int rows = SYS->gfx_upload(fb, W, H, W);
    ok(rows == H, "gfx_upload copied every row");
    SYS->gfx_present();                 

     
    ok(SYS->gfx_upload((void *)0x10, W, H, W) == 0, "gfx_upload refuses a bad pointer");

    printf("t_app3d:%s\n", fails ? "FAIL" : "ALL PASS");
    st_exit();
}
