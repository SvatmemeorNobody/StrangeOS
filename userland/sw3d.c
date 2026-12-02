 

#include "lib/libstrange.h"

 
#define PROT_READ   1
#define PROT_WRITE  2
#define MAP_PRIVATE 0x02
#define MAP_ANONYMOUS 0x20

typedef unsigned int u32;

 
typedef void (*sw3d_begin_frame_fn)(u32 *fb, u32 stride, float *zb,
                                    int W, int H, u32 bg);
typedef void (*sw3d_render_cube_fn)(u32 *fb, u32 stride, float *zb,
                                    int W, int H, float angle);

static int g_checked = 0;
static int g_run = 0;       

static int check(const char *what, int ok) {
     
    printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) g_checked = 1;
    return ok;
}

void _start(void) {
    g_run++;
    printf("=== sw3d: software 3D from a packed .so === (run %d)\n\n", g_run);

     
    printf("1. dyn_bind -- the library is a real ET_DYN ELF\n");
    sw3d_begin_frame_fn begin_frame =
        (sw3d_begin_frame_fn)st_dyn_bind("sw3d_begin_frame");
    sw3d_render_cube_fn render_cube =
        (sw3d_render_cube_fn)st_dyn_bind("sw3d_render_cube");

    if (!check("dyn_bind(sw3d_begin_frame) != 0",  begin_frame  != 0)) return;
    if (!check("dyn_bind(sw3d_render_cube) != 0",  render_cube != 0)) return;
    check("a name the library does not export gives 0",
          st_dyn_bind("sw3d_not_a_real_symbol") == 0);

     
    printf("\n2. screen size\n");
    int W = SYS->gfx_width();
    int H = SYS->gfx_height();
    printf("   %d x %d\n", W, H);
    if (!check("screen has pixels", W > 0 && H > 0)) return;

     
     
    u32 fbbytes = (u32)((unsigned long)W * (unsigned long)H * 4u);
    unsigned long zbytes = (unsigned long)W * (unsigned long)H * sizeof(float);
    u32 *fb = (u32 *)SYS->mmap(0, fbbytes, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS);
    float *zb = (float *)SYS->mmap(0, zbytes, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS);
    printf("\n3. mmap -- %d bytes colour + %d bytes depth\n",
           (int)fbbytes, (int)zbytes);
    printf("   fb=%p zb=%p\n", (void *)fb, (void *)zb);
    if (!check("colour buffer mapped", fb != 0 && fb != (void *)-1)) return;
    if (!check("depth buffer mapped", zb != 0 && zb != (void *)-1)) return;
    check("the two mappings are distinct", (void *)fb != (void *)zb);

     
    printf("\n4. rendering into the program's own memory\n");
    u32 bg = RGB(10, 12, 28);

    for (int i = 0; i < 4; i++) {
        begin_frame(fb, (u32)W, zb, W, H, bg);
        render_cube(fb, (u32)W, zb, W, H, (float)i * 0.9f);

         
        u32 lit = 0;
        for (int p = 0; p < W * H; p += 7) {          /* stride-sample it */
            u32 c = fb[p];
            if (((c >> 16) & 0xFF) > 40) lit++;
        }
        printf("   frame %d: %d sampled pixels lit\n", i, (int)lit);
        if (i == 3) check("the cube actually covered pixels", lit > 500);
    }

     
    printf("\n5. gfx_upload -- the kernel does the copy\n");
    int rows = SYS->gfx_upload(fb, W, H, W);
    SYS->gfx_present();               
    printf("   rows copied: %d of %d\n", rows, H);
    if (!check("every row was copied", rows == H)) return;

     
    check("a pointer outside the program's windows is refused",
          SYS->gfx_upload((void *)0x10, W, H, W) == 0);
    check("stride smaller than width is refused",
          SYS->gfx_upload(fb, W, H, 1) == 0);
    check("a zero-sized upload is refused",
          SYS->gfx_upload(fb, 0, H, W) == 0);

     
    begin_frame(fb, (u32)W, zb, W, H, bg);
    render_cube(fb, (u32)W, zb, W, H, 0.35f);
    SYS->gfx_upload(fb, W, H, W);
    SYS->gfx_present();

    printf("\nsw3d:%s\n", g_checked ? "FAILURES" : "ALL PASS");

     
    SYS->prog_exit();
}