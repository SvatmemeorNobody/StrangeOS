#include "lib/libstrange.h"

void _start(void) {
     
    printf("entry: %p\n", (void *)_start);

    static const char msg[] = "hello from .self\n";
    printf("msg:   %p\n", (void *)msg);

    SYS->puts(msg);
    SYS->puts("second line\n");

    SYS->gfx_fill_rect(0, 0, SYS->gfx_width(), SYS->gfx_height(), RGB(20, 40, 20));
    SYS->gfx_draw_string_scaled("self is running", 60, 60, 3, RGB(255,255,255));
    SYS->gfx_present();

    wait_key();
}
