#include "lib/libstrange.h"

 

void _start(void) {
    volatile unsigned long long *cc = (volatile unsigned long long *)0x50000200ULL;

    SYS->puts("t_sysv2:start\n");
    unsigned long long p0 = cc[0];
    SYS->puts("t_sysv2:cc0=");
    printf("%x\n", (unsigned int)p0);
    SYS->puts("t_sysv2:read ok\n");

    void (*f)(const char *) = (void (*)(const char *))(unsigned long)p0;
    SYS->puts("t_sysv2:calling\n");
    f("t_sysv2:through cc\n");
    SYS->puts("t_sysv2:returned\n");

    SYS->gfx_present();
    SYS->prog_exit();
}
