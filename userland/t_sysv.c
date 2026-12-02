#include "lib/libstrange.h"

/* Proves the SysV syscall surface that programs compiled INSIDE StrangeOS
 * use.
 *
 * The kernel's ordinary syscall table is MS x64: the kernel is built
 * --target=x86_64-pc-windows-msvc, so its functions take the first four
 * arguments in RCX, RDX, R8, R9. A C compiler emits SysV code, where the
 * first argument goes in RDI, and chibicc -- the compiler this tree uses --
 * cannot be told otherwise.
 *
 * So the kernel publishes a second table at 0x50000200 whose entries point at
 * stubs that shuffle the four registers and go through the ordinary gate.
 *
 * The declarations below carry NO ms_abi attribute, on purpose: that is what
 * makes these calls SysV, which is exactly the convention the in-OS compiler
 * emits. If the register shuffle in the trampoline page is wrong, the string
 * pointer arrives as garbage and the kernel prints something else, or faults.
 *
 * Output shape:
 *     t_sysv:hello
 *     t_sysv:w=<width> h=<height>
 *     t_sysv:ok
 */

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

void _start(void) {
    CC->puts("t_sysv:hello\n");

    int w = CC->gfx_width();
    int h = CC->gfx_height();
    CC->puts("t_sysv:w=");
    printf("%d", w);
    CC->puts(" h=");
    printf("%d", h);
    CC->puts("\n");

     
    int fd = CC->open("TSYSV.TXT", 0x2 | 0x4);   /* write + append */
    if (fd >= 0) {
        const char *msg = "t_sysv:file\n";
        int n = CC->write(fd, msg, 14);
        CC->write(fd, msg, 0);
        CC->puts("t_sysv:file=");
        printf("%d", n);
        CC->puts("\n");
    } else {
        CC->puts("t_sysv:file=-1\n");
    }

    if (w > 0 && h > 0)
        CC->puts("t_sysv:ok\n");
    else
        CC->puts("t_sysv:FAIL\n");

    CC->gfx_present();
    CC->exit_(0);
}
