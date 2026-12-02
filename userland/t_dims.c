#include "lib/libstrange.h"

 

void _start(void) {
    int w = SYS->gfx_width();
    int h = SYS->gfx_height();

    SYS->puts("t_dims:ver=");
    printf("%d", (int)SYS->version);
    SYS->puts("\n");

    printf("t_dims:%dx%d\n", w, h);
    printf("t_dims:W=%d H=%d\n", w, h);

    SYS->gfx_present();
    wait_key();
}
