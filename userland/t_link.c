#include "lib/libstrange.h"

 

typedef unsigned long long u64;

static int fails;

 
static int g_notes;
void host_note(const char *msg) {
    SYS->puts("t_link: host_note: "); SYS->puts(msg); SYS->puts("\n");
    g_notes++;
}

int  dyn_add(int a, int b);
u64  dyn_base_mul(u64 a, u64 b);

static void ok(const char *w)  { SYS->puts("t_link: PASS "); SYS->puts(w); SYS->puts("\n"); }
static void bad(const char *w) { SYS->puts("t_link: FAIL "); SYS->puts(w); SYS->puts("\n"); fails++; }
static void check(const char *w, int c) { if (c) ok(w); else bad(w); }

static void num(const char *label, long v) {
    char b[24];
    SYS->puts("t_link:   ");
    SYS->puts(label);
    SYS->puts("=");
    itoa(v, b, 10);
    SYS->puts(b);
    SYS->puts("\n");
}

void _start(void) {
    SYS->puts("t_link:start\n");

     
    int r = dyn_add(20, 22);
    num("dyn_add(20,22)", r);
    check("direct call to a library function", r == 42);

     
     
    {
        int before = g_notes;
        ((void (*)(void))((u64)st_dyn_bind("dyn_ping")))();
        check("library called back into the program", g_notes == before + 1);
    }

     
    u64 m = dyn_base_mul(6, 7);
    num("dyn_base_mul(6,7)", (long)m);
    check("call reached the dependency", m == 42);

     
     
    {
        static int counter;
        counter++;
        counter++;
        check("program's own globals survive relocation", counter == 2);
        num("counter", counter);
    }

    if (fails == 0) SYS->puts("t_link:ALL PASS\n");
    else {
        char b[16];
        SYS->puts("t_link:");
        itoa(fails, b, 10);
        SYS->puts(b);
        SYS->puts(" FAILED\n");
    }
    st_exit();
}
