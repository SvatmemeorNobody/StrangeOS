#include "lib/libstrange.h"

 

#define PAYLOAD "t_file round trip:0123456789 abcdefghijklmnopqrstuvwxyz\n"

static char buf[128];
static char num[16];

 
static void putnum(int64_t v) {
    char tmp[24];
    int i = 0, n = 0;
    int neg = (v < 0);
    uint64_t u = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    if (!u) tmp[i++] = '0';
    while (u) { tmp[i++] = (char)('0' + (u % 10)); u /= 10; }
    if (neg) num[n++] = '-';
    while (i) num[n++] = tmp[--i];
    num[n] = 0;
    SYS->puts(num);
}

static void report(const char *tag, int64_t v) {
    SYS->puts(tag);
    putnum(v);
    SYS->puts("\n");
}

static void hexbytes(const char *s, int n) {
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < n; i++) {
        num[0] = hx[(unsigned char)s[i] >> 4];
        num[1] = hx[(unsigned char)s[i] & 15];
        num[2] = 0;
        SYS->puts(num);
    }
}

void _start(void) {
    int h, r, n;

     
    h = st_open("/t_file.dat", ST_WRITE);
    report("t_file:open_w=", h);
    if (h < 0) { SYS->puts("t_file:done\n"); return; }

    n = st_write(h, PAYLOAD, strlen(PAYLOAD));
    report("t_file:wrote=", n);
    report("t_file:close_w=", st_close(h));

    /* Read it back. */
    h = st_open("/t_file.dat", ST_READ);
    report("t_file:open_r=", h);
    if (h < 0) { SYS->puts("t_file:done\n"); return; }

    memset(buf, 0, sizeof(buf));
    n = st_read(h, buf, sizeof(buf) - 1);
    report("t_file:read_all=", n);
    if (n > 0) {
        SYS->puts("t_file:got=");
        hexbytes(buf, n);
        SYS->puts("\n");
    }

     
    r = (int)st_seek(h, 20);
    report("t_file:seek=", r);
    report("t_file:read_tail=", st_read(h, buf, sizeof(buf) - 1));

     
    report("t_file:bad_handle=", st_read(99, buf, 1));
    report("t_file:null_buf=", st_read(h, 0, 1));
    report("t_file:huge_len=", st_read(h, buf, 0xFFFFFFF0u));
    report("t_file:dotdot=", st_open("../etc", ST_READ));
    report("t_file:deep=", st_open("a/b/c", ST_READ));
    report("t_file:missing=", st_open("nosuch.dat", ST_READ));

    report("t_file:close_r=", st_close(h));

     
    report("t_file:mkdir=", st_mkdir("cache"));
    h = st_open("cache/in.dat", ST_WRITE);
    report("t_file:open_sub=", h);
    if (h >= 0) {
        report("t_file:sub_wrote=", st_write(h, "sub\n", 4));
        report("t_file:sub_close=", st_close(h));
        report("t_file:sub_unlink=", st_unlink("cache/in.dat"));
    }

    SYS->puts("t_file:done\n");
    SYS->gfx_present();
    wait_key();
}