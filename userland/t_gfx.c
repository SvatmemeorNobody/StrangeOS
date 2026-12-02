#include "lib/libstrange.h"

 

#define BG_R 8
#define BG_G 16
#define BG_B 24
#define FG_R 255
#define FG_G 64
#define FG_B 0
#define TX   40          /* draw origin x */
#define TY   40          /* draw origin y */
#define SCALE 4
static const char kMsg[] = "S3 gfx!";

void _start(void) {
    SYS->puts("t_gfx:begin\n");
    printf("t_gfx:W=%d H=%d\n", SYS->gfx_width(), SYS->gfx_height());

    SYS->gfx_fill_rect(0, 0, SYS->gfx_width(), SYS->gfx_height(),
                       RGB(BG_R, BG_G, BG_B));
    SYS->gfx_draw_string_scaled(kMsg, TX, TY, SCALE, RGB(FG_R, FG_G, FG_B));
    SYS->gfx_present();

     

    wait_key();
}