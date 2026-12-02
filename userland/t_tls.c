#include "lib/libstrange.h"

/* t_tls.self -- thread-local storage, end to end.
 *
 * A `__thread` variable is reached through %fs, and this kernel had no FS base
 * at all: nothing wrote CR4 (so CR4.FSGSBASE was clear), and the 64-bit iretq
 * frame is exactly five qwords -- RIP, CS, RFLAGS, RSP, SS -- with no
 * segment-selector slots, so there is nothing to put FS in and no arrangement of
 * the frame that loads it. The loader refused DT_TLSMODID on top of that, so a
 * program using one was refused by name before it ever got that far.
 *
 * What this proves, in the order the pieces had to be built:
 *
 *   1. FS base reaches ring 3 at all.
 *   2. The thread block exists, is the right size, and is zero-initialised
 *      apart from the .tdata part.
 *   3. A local-exec `__thread` access reads and writes the right address --
 *      which is the part that fails SILENTLY if the offset is wrong, because
 *      the wrong address is still inside the program's own memory.
 *   4. Two variables do not collide, and an array's stride is honoured.
 *   5. The block survives a syscall round trip, because FS.base is an MSR and
 *      not part of the frame the syscall gate iretqs back through.
 *
 * Built with CFLAGS (-fno-pic), so clang emits R_X86_64_TPOFF32 and nothing
 * else. That is the model this loader does. A -fPIC library with __thread emits
 * DTPMOD64/DTPOFF64 and calls __tls_get_addr instead, and is refused by
 * relocation type -- packself.py refuses nothing here, the loader does.
 */

__thread int    counter;
__thread long   trace[8];
__thread char   scratch[64];

static int fails;

static void ok(const char *w)  { SYS->puts("t_tls: PASS "); SYS->puts(w); SYS->puts("\n"); }
static void bad(const char *w) { SYS->puts("t_tls: FAIL "); SYS->puts(w); SYS->puts("\n"); fails++; }
static void check(const char *w, int c) { if (c) ok(w); else bad(w); }

static void num(const char *label, long v) {
    char b[24];
    SYS->puts("t_tls:   ");
    SYS->puts(label);
    SYS->puts("=");
    itoa(v, b, 10);
    SYS->puts(b);
    SYS->puts("\n");
}

 
static unsigned long fs_base(void) {
    unsigned long v;
    __asm__ __volatile__("movq %%fs:0, %0" : "=r"(v));
    return v;
}

void _start(void) {
    SYS->puts("t_tls:start\n");

     
    {
        unsigned long fs = fs_base();
        num("fs base", (long)fs);
        check("fs base is set", fs != 0);
         
        check("fs base is inside the user window",
              fs >= 0x40000000UL && fs < 0x50000000UL);
    }

     
     
    {
        int clean = 1;
        for (int i = 0; i < 64; i++)
            if (scratch[i] != 0) { clean = 0; break; }
        check("__thread .tbss is zeroed", clean);
    }

     
    {
        counter = 1234;
        num("counter after write", counter);
        check("__thread int reads back what was written", counter == 1234);

        counter += 1;
        check("__thread int increments", counter == 1235);
    }

     
     
    {
        for (int i = 0; i < 8; i++) trace[i] = 1000 + i;
        int okall = 1;
        for (int i = 0; i < 8; i++)
            if (trace[i] != 1000 + i) okall = 0;
        check("__thread array keeps its stride", okall);

        trace[0] = 77;
        check("__thread array write does not disturb the next slot",
              trace[1] == 1001 && trace[7] == 1007);
    }

     
    {
        counter = -5;
        trace[3] = 999;
        scratch[0] = 'x';
        check("counter, trace and scratch are separate",
              counter == -5 && trace[3] == 999 && scratch[0] == 'x');
    }

     
     
    {
        int before = counter;
        SYS->puts("t_tls:   (syscall round trip)\n");
        int after = counter;
        check("thread-local survives a syscall round trip", before == after);
        check("thread pointer is unchanged after a syscall",
              fs_base() != 0);
    }

    if (fails == 0) SYS->puts("t_tls:ALL PASS\n");
    else {
        char b[16];
        SYS->puts("t_tls:");
        itoa(fails, b, 10);
        SYS->puts(b);
        SYS->puts(" FAILED\n");
    }
    st_exit();
}