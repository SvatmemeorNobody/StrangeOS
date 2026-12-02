#include "lib/libstrange.h"

 

void _start(void) {
    EFI_INPUT_KEY k;

    SYS->puts("keyraw:ready\n");

    for (;;) {
        int rc = SYS->read_key(&k);
         
        if (rc != 0) {
            static int n = 0;
            if (n < 3) { n++; SYS->puts("keyraw poll-fail\n"); }
            continue;
        }
        {
            char s[24];

            SYS->puts("keyraw scan=");
            itoa((int64_t)k.ScanCode, s, 10);
            SYS->puts(s);
            SYS->puts(" uni=");
            itoa((int64_t)k.UnicodeChar, s, 10);
            SYS->puts(s);
            SYS->puts(" end\n");
        }
    }
}