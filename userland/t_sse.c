#include "lib/libstrange.h"

 

void _start(void) {
    double a = 1.5;
    double b = 2.25;
    double c = a * b + 0.125;

    int whole = (int)c;
     
     
    int digit = (int)((c - (double)whole) * 10.0);

    SYS->puts("t_sse:val=");
    printf("%d", whole);
    SYS->puts(".");
    printf("%d", digit);
    SYS->puts("\n");

     
    double d = 0.1;
    double e = 0.2;
    double f = d + e;
    int fexact = ((int)(f * 10.0) == 3) ? 1 : 0;

    if (whole == 3 && digit == 5 && fexact)
        SYS->puts("t_sse:ok\n");
    else
        SYS->puts("t_sse:FAIL\n");

    SYS->gfx_present();

     
    SYS->prog_exit();
}
