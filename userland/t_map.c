#include "lib/libstrange.h"

 

#define MAP_PRIVATE   0x02
#define MAP_ANONYMOUS 0x20
#define MAP_FIXED     0x10

#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

#define USER_BASE 0x40000000ULL
#define USER_LIMIT 0x50000000ULL

static int fails;

static void ok(const char *what) {
    SYS->puts("t_map: PASS ");
    SYS->puts(what);
    SYS->puts("\n");
}

static void bad(const char *what) {
    SYS->puts("t_map: FAIL ");
    SYS->puts(what);
    SYS->puts("\n");
    fails++;
}

static void check(const char *what, int cond) {
    if (cond) ok(what); else bad(what);
}

static int in_window(uint64_t a) { return a >= USER_BASE && a < USER_LIMIT; }

static void hex(uint64_t v, char *out) {
    static const char *H = "0123456789abcdef";
    for (int i = 0; i < 16; i++) out[i] = H[(v >> ((15 - i) * 4)) & 0xF];
    out[16] = 0;
}

static void show(const char *label, uint64_t v) {
    char b[24];
    SYS->puts("t_map:   ");
    SYS->puts(label);
    SYS->puts("=");
    hex(v, b);
    SYS->puts(b);
    SYS->puts("\n");
}

void _start(void) {
    SYS->puts("t_map:start\n");

     
    void *p = SYS->mmap(0, 2 * 1024 * 1024, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS);
    show("mmap", (uint64_t)(UINTN)p);

    if ((uint64_t)(UINTN)p == (uint64_t)(UINTN)-1) {
        bad("mmap returned -1");
        SYS->puts("t_map:done\n");
        SYS->prog_exit();
    }
    check("mmap returned a mapped address", in_window((uint64_t)(UINTN)p));

     
    {
        volatile unsigned char *q = (volatile unsigned char *)p;
        int zero = 1;
         
        for (int i = 0; i < 4096; i++) if (q[i]) { zero = 0; break; }
        check("anonymous memory is zeroed", zero);
    }

     
    {
        volatile unsigned char *q = (volatile unsigned char *)p;
        q[0] = 0xA5;
        q[4095] = 0x5A;
        check("mapped memory is writable", q[0] == 0xA5 && q[4095] == 0x5A);
    }

     
    {
        void *q = SYS->mmap(0, 2 * 1024 * 1024, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS);
        check("second mmap succeeded", in_window((uint64_t)(UINTN)q));
        if ((uint64_t)(UINTN)q != (uint64_t)(UINTN)-1) {
            check("second mapping is distinct from the first",
                  (uint64_t)(UINTN)q != (uint64_t)(UINTN)p);
            SYS->munmap(q, 2 * 1024 * 1024);
        }
    }

     
     
    check("syscall table page is not mappable",
          (uint64_t)(UINTN)SYS->mmap((void *)0x50000000ULL, 4096,
                                         PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS
                                           | MAP_FIXED)
              == (uint64_t)(UINTN)-1);
    check("trampoline page is not mappable",
          (uint64_t)(UINTN)SYS->mmap((void *)0x4FF00000ULL, 4096,
                                         PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS
                                           | MAP_FIXED)
              == (uint64_t)(UINTN)-1);

     
    check("below the window is not mappable",
          (uint64_t)(UINTN)SYS->mmap((void *)0x1000ULL, 4096,
                                         PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS
                                           | MAP_FIXED)
              == (uint64_t)(UINTN)-1);
    check("a mapping spanning the reserved pages is refused",
          (uint64_t)(UINTN)SYS->mmap((void *)0x4FE00000ULL,
                                         4 * 1024 * 1024,
                                         PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS
                                           | MAP_FIXED)
              == (uint64_t)(UINTN)-1);

     
     
    {
        void *a = SYS->mmap(0, 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS);
        check("4 KB mmap succeeds", in_window((uint64_t)(UINTN)a));
        if ((uint64_t)(UINTN)a != (uint64_t)(UINTN)-1) {
            volatile unsigned char *q = (volatile unsigned char *)a;
            q[0] = 0x11;
            q[4095] = 0x22;
             
            check("a 4 KB mapping is writable at both ends",
                  q[0] == 0x11 && q[4095] == 0x22);
            check("a 4 KB munmap succeeds", SYS->munmap(a, 4096) == 0);
        }

         
        void *b = SYS->mmap(0, 1, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS);
        check("a 1-byte mmap is rounded up to a page",
              in_window((uint64_t)(UINTN)b));
        if ((uint64_t)(UINTN)b != (uint64_t)(UINTN)-1)
            SYS->munmap(b, 4096);

         
        void *c = SYS->mmap(0, 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS);
        void *d = SYS->mmap(0, 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS);
        check("adjacent 4 KB mappings are distinct",
              (uint64_t)(UINTN)c != (uint64_t)(UINTN)-1 &&
              (uint64_t)(UINTN)d != (uint64_t)(UINTN)-1 &&
              (uint64_t)(UINTN)c != (uint64_t)(UINTN)d);
        if ((uint64_t)(UINTN)c != (uint64_t)(UINTN)-1) SYS->munmap(c, 4096);
        if ((uint64_t)(UINTN)d != (uint64_t)(UINTN)-1) SYS->munmap(d, 4096);

         
        check("an unaligned MAP_FIXED address is refused",
              (uint64_t)(UINTN)SYS->mmap((void *)0x40400001ULL, 4096,
                                         PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS
                                           | MAP_FIXED)
                == (uint64_t)(UINTN)-1);
        check("a zero-length mmap is refused",
              (uint64_t)(UINTN)SYS->mmap(0, 0, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS)
                == (uint64_t)(UINTN)-1);
    }

     
     
    check("mprotect to writable succeeds",
          SYS->mprotect(p, 2 * 1024 * 1024, PROT_READ | PROT_WRITE) == 0);
    {
        volatile unsigned char *q = (volatile unsigned char *)p;
        q[0] = 0x3C;
        check("still writable after mprotect", q[0] == 0x3C);
    }

     
    check("munmap succeeds", SYS->munmap(p, 2 * 1024 * 1024) == 0);

    SYS->puts(fails ? "t_map:FAILURES=" : "t_map:ALL PASS ");
    if (fails) {
        char b[16];
        int i = 0;
        int v = fails;
        if (!v) b[i++] = '0';
        while (v) { b[i++] = (char)('0' + v % 10); v /= 10; }
        char r[8];
        int j = 0;
        while (i) r[j++] = b[--i];
        r[j] = 0;
        SYS->puts(r);
    }
    SYS->puts("\nt_map:done\n");
    SYS->prog_exit();
}