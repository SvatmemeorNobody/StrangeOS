#include "lib/libstrange.h"

 

void _start(void) {
     
    {
        UINT64 hz = SYS->tsc_hz();
        UINT64 start = SYS->tsc();
        while (SYS->tsc() - start < hz * 3 / 2) { }
    }

    SYS->puts("t_inject: injecting 0x2E ('c')\n");
    int rc = SYS->input_inject(0x2E);
    SYS->puts("t_inject: rc=");
    printf("%d", rc);
    SYS->puts("\n");

     
    int bad = SYS->input_inject(999);
    SYS->puts("t_inject: bad=");
    printf("%d", bad);
    SYS->puts("\n");

    SYS->prog_exit();
}
