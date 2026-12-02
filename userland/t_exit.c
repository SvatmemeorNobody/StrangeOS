 
#include "../userland/lib/libstrange.h"

void _start(void) {
    SYS->puts("t_exit:one\n");
    SYS->puts("t_exit:two\n");
    st_exit();

     
    SYS->puts("t_exit:BUG exit returned\n");
    for (;;) SYS->gfx_present();
}
