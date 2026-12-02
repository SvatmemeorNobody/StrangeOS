/* t_pf.self -- isolate printf() in userland.
 *
 * Added while chasing why t_net could not report anything: printf entered
 * itoa and then faulted in the digit-emit loop, silently. Every probe that
 * "worked" (t_exit) turned out to use raw SYS->puts, so printf had no coverage
 * at all.
 *
 * Each step is separated by a raw SYS->puts so the last line that appears
 * localises exactly where printf stops making progress.
 */
#include "lib/libstrange.h"

void _start(void) {
    SYS->puts("1 raw\n");

     
    printf("2 printf plain\n");
    SYS->puts("3 after plain\n");

     
    printf("4 printf s=%s\n", "str");
    SYS->puts("5 after s\n");

    printf("6 printf c=%c\n", 'X');
    SYS->puts("7 after c\n");

    printf("8 printf d=%d\n", 42);
    SYS->puts("9 after d\n");

    SYS->puts("t_pf: end\n");
     
    SYS->prog_exit();
}