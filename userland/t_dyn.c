#include "lib/libstrange.h"

 

typedef unsigned long long u64;

static int fails;
static int g_notes;

 

static void note(const char *s) {
    SYS->puts("t_dyn: host_note: "); SYS->puts(s); SYS->puts("\n");
}
void host_note(const char *msg) { note(msg); g_notes++; }

static void ok(const char *w)  { SYS->puts("t_dyn: PASS "); SYS->puts(w); SYS->puts("\n"); }
static void bad(const char *w) { SYS->puts("t_dyn: FAIL "); SYS->puts(w); SYS->puts("\n"); fails++; }
static void check(const char *w, int c) { if (c) ok(w); else bad(w); }

static void num(const char *label, long v) {
    char b[24];
    SYS->puts("t_dyn:   ");
    SYS->puts(label);
    SYS->puts("=");
    itoa(v, b, 10);
    SYS->puts(b);
    SYS->puts("\n");
}

void _start(void) {
    SYS->puts("t_dyn:start\n");

     
     
    check("host_note is exported", st_dyn_bind("host_note") != 0);
    check("no_such_symbol returns 0", st_dyn_bind("no_such_symbol") == 0);

     
    u64 add = (u64)st_dyn_bind("dyn_add");
    u64 mul = (u64)st_dyn_bind("dyn_mul");
    u64 tag = (u64)st_dyn_bind("dyn_tag");
    num("dyn_add at", (long)add);
    num("dyn_mul at", (long)mul);

    check("dyn_add resolved", add != 0);
    check("dyn_mul resolved", mul != 0);
    check("dyn_tag resolved", tag != 0);

    if (!add || !mul || !tag) { SYS->puts("t_dyn:ABORT unbound\n"); SYS->prog_exit(); }

     
    int (*f_add)(int, int) = (int (*)(int, int))(unsigned long)add;
    int (*f_mul)(int, int) = (int (*)(int, int))(unsigned long)mul;
    const char *(*f_tag)(void) = (const char *(*)(void))(unsigned long)tag;

    check("dyn_add(2,3) == 5",  f_add(2, 3) == 5);
    check("dyn_mul(6,7) == 42", f_mul(6, 7) == 42);
    check("dyn_add(-1,1) == 0", f_add(-1, 1) == 0);
    check("dyn_mul(-3,4) == -12", f_mul(-3, 4) == -12);

     
     
    u64 s_score = st_dyn_bind("dyn_score");
    int (*f_score)(int) = (int (*)(int))(unsigned long)s_score;
    check("dyn_score resolved", s_score != 0);
    if (s_score) {
        check("dyn_score(10) == 10", f_score(10) == 10);
        check("dyn_score(5) == 15",  f_score(5) == 15);
        check("dyn_score(0) == 15",  f_score(0) == 15);
    }

     
     
    u64 s_ping = st_dyn_bind("dyn_ping");
    void (*f_ping)(void) = (void (*)(void))(unsigned long)s_ping;
    check("dyn_ping resolved", s_ping != 0);
    if (s_ping) {
        int before = g_notes;
        f_ping();
        check("library called back into the host", g_notes == before + 1);
        check("host_note ran exactly once", g_notes == before + 1);
    }

     
     
    const char *t = f_tag();
    check("dyn_tag() non-NULL", t != 0);
    if (t) {
        int good = t[0] == 'D' && t[1] == 'Y' && t[2] == 'N';
        check("dyn_tag() says DYNLIB", good);
        SYS->puts("t_dyn:   tag="); SYS->puts(t); SYS->puts("\n");
    }

     
     
    u64 s_via = st_dyn_bind("dyn_via_base");
    int (*f_via)(int, int) = (int (*)(int, int))(unsigned long)s_via;
    check("dyn_via_base resolved", s_via != 0);

    u64 s_base_mix = st_dyn_bind("dyn_base_mix");
    u64 s_base_tag = st_dyn_bind("dyn_base_tag");
    u64 s_base_calls = st_dyn_bind("dyn_base_calls");
    check("dependency libdyn_base is reachable by name", s_base_mix != 0);
    check("dyn_base_tag resolved", s_base_tag != 0);
    check("dyn_base_calls resolved", s_base_calls != 0);

     
    if (s_base_tag) {
        const char *(*f_btag)(void) =
            (const char *(*)(void))(unsigned long)s_base_tag;
        const char *bt = f_btag();
        check("dependency's rodata reads back", bt && bt[0] == 'B');
        if (bt) { SYS->puts("t_dyn:   btag="); SYS->puts(bt); SYS->puts("\n"); }
    }

    if (s_via) {
         
        int before = g_notes;
        check("two-hop call into the dependency == 27", f_via(2, 3) == 27);
        check("the dependency called back into the host, through one library",
              g_notes == before + 1);
         
        check("dependency global accumulates across calls", f_via(0, 0) == 0);
    }

     
    check("a symbol in no library at all still returns 0",
          st_dyn_bind("libdyn_base_nonexistent") == 0);

     
     
    u64 s_ran  = st_dyn_bind("dyn_init_ran");
    u64 s_saw  = st_dyn_bind("dyn_init_saw");
    u64 s_t0   = st_dyn_bind("dyn_init_table0");
    u64 s_t4   = st_dyn_bind("dyn_init_table4");
    check("dyn_init_ran resolved", s_ran != 0);
    check("dyn_init_saw resolved", s_saw != 0);

    if (s_ran && s_saw && s_t0 && s_t4) {
        u64 (*f_ran)(void)  = (u64 (*)(void))(unsigned long)s_ran;
        u64 (*f_saw)(void)  = (u64 (*)(void))(unsigned long)s_saw;
        u64 (*f_t0)(void)   = (u64 (*)(void))(unsigned long)s_t0;
        u64 (*f_t4)(void)   = (u64 (*)(void))(unsigned long)s_t4;

         
        check("DT_INIT_ARRAY ran the constructor once", f_ran() == 1);

         
        u64 saw = f_saw();
        u64 t0  = f_t0();
        check("constructor saw a relocated pointer, not a file vaddr",
              saw != 0 && saw >= 0x40000000ULL);
        check("relocation applied exactly once (constructor and now agree)",
              saw == t0);

         
        int all_ok = 1;
        u64 t4 = f_t4();
        for (int i = 0; i < 5; i++) {
             
            if (t0 < 0x40000000ULL || t4 < 0x40000000ULL) all_ok = 0;
        }
        check("RELR pointers land in the loaded window", all_ok);
        num("init saw", (long)saw);
        num("table[0]", (long)t0);
    }

     
    check("the constructor called back into the host", g_notes > 0);

    SYS->puts(fails ? "t_dyn:FAILURES=" : "t_dyn:ALL PASS ");
    if (fails) { char b[16]; itoa(fails, b, 10); SYS->puts(b); }
    SYS->puts("\nt_dyn:done\n");
    SYS->prog_exit();
}