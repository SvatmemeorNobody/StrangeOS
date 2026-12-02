/* strange.h -- the StrangeOS runtime for a program compiled INSIDE StrangeOS.
 *
 * A program compiled by cc.self is a .self like any other: the kernel loads
 * it, gives it a stack, and it runs. What it does NOT have is a libc. The
 * compiler generates code and nothing else, so a compiled program has exactly
 * the operations the kernel chooses to give it -- which is this table.
 *
 * WHY A SECOND TABLE, AND WHY AT A FIXED ADDRESS
 *
 * The ordinary syscall table at 0x50000000 is MS x64: the kernel is built
 * --target=x86_64-pc-windows-msvc, so its functions take the first four
 * arguments in RCX, RDX, R8, R9 and expect 32 bytes of shadow space at the
 * call site.
 *
 * A C compiler generates SysV code: the first argument goes in RDI. chibicc
 * -- the compiler this tree uses -- understands only __attribute__((packed))
 * and ((aligned)), so it cannot be told to emit MS-ABI calls, and teaching
 * its code generator two ABIs is a much bigger job than publishing the same
 * operations a second time.
 *
 * So the kernel publishes the same operations again, in the ABI the compiler
 * emits, one page above the ordinary table, and the entries point at stubs
 * that shuffle the four registers and go through the ordinary gate.
 *
 * The layout here is mirrored by the StrangeCc struct in kernel/exec/self.c.
 * Eight pointers at a fixed address: the two have to agree, and there is
 * nothing to compute.
 */
#ifndef STRANGE_H
#define STRANGE_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    void (*puts)(const char *s);
    void (*exit_)(int code);
    int  (*open)(const char *path, int flags);
    int  (*read)(int h, void *buf, int len);
    int  (*write)(int h, const void *buf, int len);
    int  (*gfx_width)(void);
    int  (*gfx_height)(void);
    void (*gfx_present)(void);
} StrangeCc;

#define CC ((StrangeCc *)0x50000200ULL)

/* Macros, not inline functions: a compiled program gets the code the
 * compiler generates and nothing else, and a macro cannot fail to be
 * emitted the way an inline function can. */
#define cc_puts(s)     (CC->puts(s))
#define cc_exit(code)  (CC->exit_(code))
#define cc_open(p, f)  (CC->open((p), (f)))
#define cc_read(h, b, n)  (CC->read((h), (b), (n)))
#define cc_write(h, b, n) (CC->write((h), (b), (n)))
#define cc_width()     (CC->gfx_width())
#define cc_height()    (CC->gfx_height())
#define cc_present()   (CC->gfx_present())

 
#define CC_READ    0x1
#define CC_WRITE   0x2
#define CC_APPEND  0x4

#endif /* STRANGE_H */
