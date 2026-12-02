/* t_net.self -- prove a ring 3 program can reach the network.
 *
 * This is the regression test for the SysTable ABI expansion: before the
 * networking syscalls existed, a .self program could not fetch a single byte.
 *
 * Deliberately avoids printf(). printf's %d path is currently broken in
 * libstrange -- it enters itoa and then faults in the digit-emit loop, with no
 * ring 3 fault report, so anything using it just goes silent. That is a
 * separate pre-existing bug; using raw SYS->puts plus the small number formatter
 * below keeps this test honest about what it is measuring.
 */
#include "lib/libstrange.h"

static char page[8 * 1024];

static void say(const char *s)  { SYS->puts(s); }

 
static void say_int(const char *label, int v) {
    say(label);
    char b[16];
    int i = 0, neg = 0;
    unsigned uv;
    if (v < 0) { neg = 1; uv = (unsigned)(-(long)v); } else uv = (unsigned)v;
    if (uv == 0) b[i++] = '0';
    while (uv) { b[i++] = (char)('0' + uv % 10u); uv /= 10u; }
    if (neg) SYS->puts("-");
    char out[16];
    for (int k = 0; k < i; k++) out[k] = b[i - 1 - k];
    out[i] = 0;
    SYS->puts(out);
}

void _start(void) {
    say("t_net: ring 3 networking\n");

    /* ---- DNS ---- */
    {
        UINT32 ip = 0;
        int rc = st_dns("example.com", &ip);
        say("dns rc="); say_int("", rc); say("\n");
        if (rc == 0) {
             
            unsigned a =  ip        & 0xFF, b = (ip >>  8) & 0xFF;
            unsigned c = (ip >> 16) & 0xFF, d = (ip >> 24) & 0xFF;
            say("ip=");
            say_int("", (int)a); say(".");
            say_int("", (int)b); say(".");
            say_int("", (int)c); say(".");
            say_int("", (int)d); say("\n");
        }
    }

    /* ---- HTTP GET ---- */
    {
        int n = st_http_get("http://example.com/", page, (int)sizeof(page));
        say("http_get rc="); say_int("", n); say("\n");
        if (n > 0) {
            say("first bytes: ");
            int lim = n < 60 ? n : 60;
            for (int i = 0; i < lim; i++) {
                char c = page[i];
                if (c == '\n' || c == '\r') c = ' ';
                SYS->puts((char[]){ c, 0 });
            }
            say("\n");
        }
    }

     
    {
        int rc = st_http_get("http://example.com/", (void *)0, 16);
        say("null-ptr rc="); say_int("", rc); say(" (want negative)\n");
    }

    say("t_net: done\n");
    wait_key();
}