#include <strange.h>

/* The first program ever compiled INSIDE StrangeOS.
 *
 * It is deliberately tiny and deliberately boring: it exists to prove the
 * whole chain, and every step of the chain is a thing that can be wrong.
 *
 *   cc.self reads this file from the disk
 *     -> chibicc tokenizes, preprocesses and parses it
 *     -> chibicc's code generator emits AT&T assembly
 *     -> the StrangeOS assembler turns that into machine code
 *     -> cc.self writes a .self
 *     -> the kernel loads that .self and runs it at ring 3
 *     -> and this program calls back into the kernel, through the SysV table,
 *        to print.
 *
 * The last step is the one that proves the ABI is right: this program is
 * compiled by a compiler that emits SysV calls, and the kernel's ordinary
 * syscall table is MS x64. If the register shuffle in the trampoline page is
 * wrong, the string pointer arrives as garbage and the kernel prints
 * something else -- or faults.
 */

int main(void) {
    cc_puts("hello from a program compiled inside StrangeOS\n");
    cc_exit(0);
    return 0;
}
