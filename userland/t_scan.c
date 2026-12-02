#include "lib/libstrange.h"

 

void _start(void) {
    EFI_INPUT_KEY k;

    SYS->puts("t_scan:ready\n");

    for (;;) {
        if (SYS->read_key(&k) == 0) {
            printf("t_scan:scan=0x%X uni=0x%X\n",
                   (unsigned)k.ScanCode, (unsigned)k.UnicodeChar);
            SYS->puts("t_scan:done\n");
            return;
        }
    }
}