#include "libstrange.h"
#include <stdarg.h>

void *memcpy(void *d, const void *s, uint64_t n) {
    unsigned char *dd = d; const unsigned char *ss = s;
    while (n--) *dd++ = *ss++;
    return d;
}
void *memmove(void *d, const void *s, uint64_t n) {
    unsigned char *dd = d; const unsigned char *ss = s;
    if (dd == ss || n == 0) return d;
    if (dd < ss) { while (n--) *dd++ = *ss++; }   /* copy forwards */
    else { dd += n; ss += n; while (n--) *--dd = *--ss; }
    return d;
}
void *memset(void *d, int c, uint64_t n) {
    unsigned char *dd = d;
    while (n--) *dd++ = (unsigned char)c;
    return d;
}
int memcmp(const void *a, const void *b, uint64_t n) {
    const unsigned char *x = a, *y = b;
    while (n--) { if (*x != *y) return (int)*x - (int)*y; x++; y++; }
    return 0;
}
uint64_t strlen(const char *s) { uint64_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
char *strcpy(char *d, const char *s) {
    char *r = d; while ((*d++ = *s++)) {} return r;
}
char *strncpy(char *d, const char *s, uint64_t n) {
    uint64_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}
char *strchr(const char *s, int c) {
    char want = (char)c;
    for (;; s++) { if (*s == want) return (char *)s; if (!*s) return 0; }
}
char *strstr(const char *hay, const char *needle) {
    if (!*needle) return (char *)hay;
    for (; *hay; hay++) {
        const char *a = hay, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b) return (char *)hay;
    }
    return 0;
}
int atoi(const char *s) {
    int neg = 0, v = 0;
    while (*s == ' ' || (*s >= 9 && *s <= 13)) s++;
    if (*s == '-')      { neg = 1; s++; }
    else if (*s == '+') { s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; }
    return neg ? -v : v;
}
char *itoa(int64_t v, char *dst, int base) {
    const char *dig = "0123456789abcdef";
    char tmp[64];
    int i = 0, n = 0, neg = (v < 0);
     
    uint64_t u = neg ? (uint64_t)0 - (uint64_t)v : (uint64_t)v;
    if (base < 2 || base > 16) base = 10;
    if (u == 0) tmp[i++] = '0';
     
    while (u && i < (int)sizeof(tmp) - 1) { tmp[i++] = dig[u % (uint64_t)base]; u /= (uint64_t)base; }
    if (neg) dst[n++] = '-';
    while (i) dst[n++] = tmp[--i];
    dst[n] = 0;
    return dst;
}

void putc(char c) { char b[2] = { c, 0 }; SYS->puts(b); }
void puts(const char *s) { SYS->puts(s); }

static void put_uint(uint64_t v, int base, int upper) {
    /* Bounds matter here, and not defensively.
     *
     * The digit loop used to be `while (v) { buf[i++] = dig[v % base]; ... }`
     * with nothing stopping i. It writes upward through rcx while the emit loop
     * reads downward from the other end, so once i passes the end of buf the
     * loop is writing over the saved frame pointer -- and the very next
     * instruction that runs reads buf[i-1] through that clobbered rbp. That is
     * exactly the observed fault: a read from a kernel address inside
     * printf("%d"), with no ring 3 fault report until the frame is already
     * destroyed.
     *
     * A 64-bit value needs 20 digits in base 10 and 16 in base 16, so 40 is
     * ample; the bound is there so a wrong base or a corrupted value degrades
     * to truncated digits instead of a smashed stack.
     */
    char buf[40];
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    int i = 0;

     
    if (base < 2 || base > 16) base = 10;

    if (v == 0) buf[i++] = '0';
    while (v && i < (int)sizeof(buf) - 1) { buf[i++] = dig[v % (unsigned)base]; v /= (unsigned)base; }
    while (i > 0) putc(buf[--i]);
}

static void put_int(int64_t v) {
    if (v < 0) { putc('-'); v = -v; }
    put_uint((uint64_t)v, 10, 0);
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int count = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { putc(*p); count++; continue; }
        p++;
        switch (*p) {
            case 'd': put_int(va_arg(ap, int)); break;
            case 'u': put_uint(va_arg(ap, unsigned), 10, 0); break;
            case 'x': put_uint(va_arg(ap, unsigned), 16, 0); break;
            case 'X': put_uint(va_arg(ap, unsigned), 16, 1); break;
            case 'p': putc('0'); putc('x');
                      put_uint((uint64_t)va_arg(ap, void *), 16, 0); break;
            case 's': SYS->puts(va_arg(ap, const char *)); break;
            case 'c': putc((char)va_arg(ap, int)); break;
            case '%': putc('%'); break;
            default:  putc('%'); putc(*p); break;
        }
        count++;
    }
    va_end(ap);
    return count;
}

void wait_key(void) {
    EFI_INPUT_KEY k;
    for (;;) {
        if (SYS->read_key(&k) == 0) return;
    }
}

 

int st_open(const char *path, int flags) { return SYS->open(path, flags); }
int st_read(int h, void *buf, uint32_t len)      { return SYS->read(h, buf, len); }
int st_write(int h, const void *buf, uint32_t len) { return SYS->write(h, buf, len); }
int st_close(int h)                    { return SYS->close(h); }
int64_t st_seek(int h, int64_t off)    { return SYS->seek(h, off); }
int st_mkdir(const char *path)          { return SYS->mkdir(path); }
int st_unlink(const char *path)         { return SYS->unlink(path); }

int fgetc(int h) {
    char c;
    int n = SYS->read(h, &c, 1);
    if (n != 1) return -1;                 /* -1 is EOF *and* an error here */
    return (int)(unsigned char)c;
}

char *st_gets(int h, char *dst, uint32_t max) {
    if (!dst || max == 0) return 0;
    uint32_t i = 0;
    for (; i + 1 < max; i++) {
        int c = fgetc(h);
        if (c < 0) break;
        dst[i] = (char)c;
        if (c == '\n') { dst[i + 1] = 0; return dst; }
    }
     
    dst[i] = 0;
    return i ? dst : 0;
}

int st_zero(int h, uint32_t len) {
    char z[64];
    for (int i = 0; i < 64; i++) z[i] = 0;
    uint32_t done = 0;
    while (done < len) {
        uint32_t chunk = len - done;
        if (chunk > 64) chunk = 64;
        int n = SYS->write(h, z, chunk);
        if (n <= 0) return n ? n : ST_EIO;
        done += (uint32_t)n;
    }
    return ST_OK;
}

 
static int score_path(char *dst, int cap, const char *tag) {
    int n = 0;
    while (tag[n] && n < cap - 8) n++;
    if (n == 0 || tag[n] != 0) return -1;
    for (int i = 0; i < n; i++) dst[i] = tag[i];
    dst[n + 0] = '.';
    dst[n + 1] = 'h';
    dst[n + 2] = 'i';
    dst[n + 3] = 0;
    return 0;
}

int st_score_load(const char *tag) {
    char path[40], line[24];
    if (score_path(path, (int)sizeof path, tag) != 0) return 0;

    int h = st_open(path, ST_READ);
    if (h < 0) return 0;                       /* no score yet: normal */
    char *got = st_gets(h, line, sizeof line);
    st_close(h);
    if (!got) return 0;

     
    int v = atoi(line);
    return v < 0 ? 0 : v;
}

int st_score_save(const char *tag, int value) {
    char path[40], line[24];
    if (score_path(path, (int)sizeof path, tag) != 0) return ST_EINVAL;
    if (value < 0) value = 0;

     
    int best = st_score_load(tag);
    if (value <= best) return best;

    char *s = itoa(value, line, 10);
    int len = 0;
    while (s[len]) len++;
    line[len++] = '\n';

    int h = st_open(path, ST_WRITE);          /* create + truncate */
    if (h < 0) return h;
    int n = st_write(h, line, (uint32_t)len);
    st_close(h);
    return n < 0 ? n : value;
}

 

#define MENU_BG   RGB(16, 19, 34)
#define MENU_EDGE RGB(60, 70, 110)
#define MENU_FG   RGB(228, 234, 246)
#define MENU_DIM  RGB(100, 112, 145)
#define MENU_SEL  RGB(120, 220, 255)

 
#define MENU_ROW_H  34

static void menu_adjust(Setting *r, int dir) {
    if (r->choices[0]) {
        int span = 1;
        while (span < 8 && r->choices[span]) span++;
        int v = *r->value + dir;
        if (v < 0) v = span - 1;
        if (v >= span) v = 0;
        *r->value = v;
        return;
    }
    int v = *r->value + dir * r->step;
    if (v < r->min) v = r->max;             
    if (v > r->max) v = r->min;
    *r->value = v;
}

int st_menu(const char *title, Setting *rows, int n, int *sel) {
    EFI_INPUT_KEY k;
    int W = (int)SYS->gfx_width(), H = (int)SYS->gfx_height();
    int pw = 420, ph = 76 + n * MENU_ROW_H;
    int px = (W - pw) / 2, py = (H - ph) / 2;
    int quit_row = n;                       /* the row after the settings */

    while (SYS->read_key(&k) == 0) {
        int sc = (int)k.ScanCode;
        int up = (sc == 0x01 || k.UnicodeChar == 'w' || k.UnicodeChar == 'W');
        int dn = (sc == 0x02 || k.UnicodeChar == 's' || k.UnicodeChar == 'S');
        int lf = (sc == 0x04 || k.UnicodeChar == 'a' || k.UnicodeChar == 'A');
        int rt = (sc == 0x03 || k.UnicodeChar == 'd' || k.UnicodeChar == 'D');

        if (up)   *sel = (*sel > 0) ? *sel - 1 : quit_row;
        if (dn)   *sel = (*sel < quit_row) ? *sel + 1 : 0;
        if (lf || rt) {
            if (*sel == quit_row) return ST_MENU_QUIT;   /* Quit row: L/R quits */
            menu_adjust(&rows[*sel], lf ? -1 : +1);
        }
        if (sc == 0x17) return 0;                        /* ESC closes */
        if (k.UnicodeChar == 13) {                        /* Enter closes */
            if (*sel == quit_row) return ST_MENU_QUIT;
            return 0;
        }
        if (k.UnicodeChar == 'q' || k.UnicodeChar == 'Q') return ST_MENU_QUIT;
    }

    SYS->gfx_fill_rect(px, py, pw, ph, MENU_BG);
    SYS->gfx_draw_rect(px, py, pw, ph, MENU_EDGE);
    SYS->gfx_draw_string_scaled(title, px + (pw - (int)strlen(title) * 8 * 2) / 2,
                                py + 20, 2, MENU_FG);
    SYS->gfx_fill_rect(px + 16, py + 52, pw - 32, 1, MENU_EDGE);

    for (int i = 0; i <= n; i++) {
        int y = py + 70 + i * MENU_ROW_H;
        int on = (i == *sel);
        if (on) SYS->gfx_fill_rect(px + 10, y - 5, pw - 20, MENU_ROW_H - 4, MENU_SEL);
        uint32_t c = on ? RGB(10, 12, 24) : MENU_FG;

        if (i == n) {
            SYS->gfx_draw_string("Quit to the shell", px + 24, y,
                                 on ? RGB(10, 12, 24) : RGB(255, 130, 130));
            continue;
        }
        SYS->gfx_draw_string(rows[i].label, px + 24, y, c);

        char buf[24];
        const char *txt;
        if (rows[i].choices[0]) {
            int k2 = *rows[i].value;
            if (k2 < 0) k2 = 0;
            if (k2 > 7) k2 = 7;
            txt = rows[i].choices[k2];
        } else {
            itoa(*rows[i].value, buf, 10);
            txt = buf;
        }
        int tw = (int)strlen(txt) * 8;
        if (rows[i].suffix) tw += (int)strlen(rows[i].suffix) * 8;
        SYS->gfx_draw_string(txt, px + pw - 24 - tw, y, on ? RGB(10, 12, 24) : MENU_DIM);
        if (rows[i].suffix)
            SYS->gfx_draw_string(rows[i].suffix,
                                 px + pw - 24 - (int)strlen(rows[i].suffix) * 8, y,
                                 on ? RGB(10, 12, 24) : MENU_DIM);

        if (on) {
            SYS->gfx_draw_string("<", px + pw - 24 - tw - 24, y, MENU_DIM);
            SYS->gfx_draw_string(">", px + pw - 14, y, MENU_DIM);
        }
    }
    SYS->gfx_draw_string("up/down move - left/right change - ESC back",
                         px, py + ph + 14, MENU_DIM);
    SYS->gfx_present();
    return 1;
}

 
static int16_t sfx_buf[2048 * 2]; /* stereo, up to ~42ms at 48kHz */

static int16_t sfx_clip(int v) { if (v > 32767) return 32767; if (v < -32768) return -32768; return (int16_t)v; }

void st_sound(int kind) {
    if (!SYS->audio_ready()) return;
    uint32_t n = 1200;
    int freq = 520, vol = 9000, slide = 0, attack = 80;
    switch (kind) {
        case ST_SND_BOUNCE: n=700;  freq=880; vol=7000;  slide=-3; attack=40;  break;
        case ST_SND_SCORE:  n=1600; freq=220; vol=8000;  slide=-1; attack=60;  break;
        case ST_SND_PICKUP: n=1000; freq=660; vol=7500;  slide=4;  attack=40;  break;
        case ST_SND_DIE:    n=1800; freq=330; vol=8000;  slide=-3; attack=50;  break;
        case ST_SND_CLEAR:  n=1400; freq=740; vol=7500;  slide=2;  attack=40;  break;
        case ST_SND_LOCK:   n=600;  freq=280; vol=5500;  slide=-2; attack=30;  break;
        case ST_SND_BEEP:   n=900;  freq=520; vol=7000;  slide=0;  attack=50;  break;
        case ST_SND_HIT:    n=650;  freq=720; vol=7000;  slide=-4; attack=30;  break;
        default:            n=900;  freq=440; vol=7000;  slide=0;  attack=50;  break;
    }
    if (n > 2048) n = 2048;
    for (uint32_t i = 0; i < n; i++) {
        if (slide != 0 && (i % 96) == 0) {
            freq += slide;
            if (freq < 80) freq = 80;
            if (freq > 3000) freq = 3000;
        }
         
        uint32_t t = (i * (uint32_t)freq * 4u) % 48000u;
        int q = (int)(t % 12000u);
        int wave = 12000 - (q * q) / 12000;
        if (t >= 24000u) wave = -wave;

        /* smooth attack/release envelope */
        int env = 65535;
        if ((int)i < attack) env = (int)(i * 65535u / (uint32_t)attack);
        uint32_t rel = n - i;
        uint32_t rel_len = n / 2;
        if (rel < rel_len) {
            int e2 = (int)(rel * 65535u / rel_len);
            if (e2 < env) env = e2;
        }
        int s = (wave * vol / 12000) * env / 65535;
        sfx_buf[i*2] = sfx_clip(s);
        sfx_buf[i*2+1] = sfx_clip(s);
    }
    SYS->audio_play(sfx_buf, n * 4);
}

 
char *g_argv[8];
