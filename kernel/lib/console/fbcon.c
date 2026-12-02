#include "fbcon.h"
#include "../gfx/gfx.h"
#include "../font/font.h"
#include "../../hw/port.h"

#define COM1_DATA   0x3F8
#define COM1_STATUS 0x3FD
#define COM1_THRE   0x20      /* transmit holding register empty */

 
static int g_mirror = 1;

 
static UINT32 g_com1_dropped = 0;

void fbcon_set_mirror(int on) { g_mirror = on; }

 
static void dbg_putc(char c);

void fbcon_dbg(const char *s) {
    while (*s) dbg_putc(*s++);
}

 
void fbcon_dbg_ch(char c) { dbg_putc(c); }

static void dbg_putc(char c) {
    if (!g_mirror) return;
     
    for (UINT32 spins = 0; spins < 400000; spins++) {
        if (inb(COM1_STATUS) & COM1_THRE) break;
        __asm__ __volatile__("pause");
    }
    if (!(inb(COM1_STATUS) & COM1_THRE)) g_com1_dropped++;
    outb(COM1_DATA, (UINT8)c);
}

static int    g_cols = 0, g_rows = 0;
static int    g_col  = 0, g_row  = 0;
static UINT32 g_fg   = 0x00D0D0E0;
static UINT32 g_bg   = 0x00101820;

 
static int    g_dirty = 0;

 
static int g_headless = 0;

void fbcon_init(void) {
    gfx_init();
    g_cols = gfx_width()  / FONT_ADV;
    g_rows = gfx_height() / FONT_H;
    g_col = 0;
    g_row = 0;
    if (g_cols <= 0 || g_rows <= 0) {
        g_headless = 1;
        g_cols = 0;
        g_rows = 0;
        return;
    }
    fbcon_clear();
}

int fbcon_headless(void) { return g_headless; }

void fbcon_set_color(UINT32 fg, UINT32 bg) {
    g_fg = fg;
    g_bg = bg;
}

void fbcon_clear(void) {
    if (g_headless) return;
    gfx_fill_rect(0, 0, gfx_width(), gfx_height(), g_bg);
    g_col = 0;
    g_row = 0;
    g_dirty = 1;
}

static void fbcon_scroll(void) {
    if (g_headless) return;
    int w = gfx_width();
    int h = gfx_height();

     
    gfx_scroll_up(0, h, FONT_H);
    gfx_fill_rect(0, h - FONT_H, w, FONT_H, g_bg);

     
    g_col = 0;
}

void fbcon_putc(char c) {
    if (g_headless) {
         
        dbg_putc(c);
        if (c == '\n') dbg_putc('\r');
        return;
    }
    if (c == '\n') {
        g_col = 0;
        g_row++;
    } else if (c == '\r') {
        g_col = 0;
    } else if (c == '\t') {
        g_col = (g_col + 4) & ~3;
    } else if (c == '\b') {
        if (g_col > 0) g_col--;
    } else {
         
        if (g_row >= g_rows) { fbcon_scroll(); g_row = g_rows - 1; }
        if (g_col >= g_cols) { g_col = 0; g_row++; }
        if (g_row >= g_rows) { fbcon_scroll(); g_row = g_rows - 1; }

        int px = g_col * FONT_ADV;
        int py = g_row * FONT_H;
        gfx_fill_rect(px, py, FONT_ADV, FONT_H, g_bg);
        gfx_draw_char(c, px, py, g_fg);
        g_col++;
    }

    dbg_putc(c);
    if (c == '\n') dbg_putc('\r');    

    if (g_col >= g_cols) { g_col = 0; g_row++; }
    if (g_row >= g_rows) { fbcon_scroll(); g_row = g_rows - 1; }
    g_dirty = 1;
}

 
void fbcon_flush(void) {
    if (g_headless) return;
    if (!g_dirty) return;
    extern void gfx_present(void);
    gfx_present();
    g_dirty = 0;
}

 
#define FB_TICK_MS 120
static UINT64 g_last_flush_tsc;
extern UINT64 rdtsc_now(void);

void fbcon_tick(void) {
    if (!g_dirty) return;
    UINT64 now = rdtsc_now();
    if (now - g_last_flush_tsc < FB_TICK_MS * 2500ULL) return;  /* 2500 ticks/us */
    g_last_flush_tsc = now;
    fbcon_flush();
}

void fbcon_puts(const char *s) {
    while (*s) fbcon_putc(*s++);
    /* Rate-limited rather than per-call. A caller that genuinely needs the
     * pixels on screen right now calls fbcon_flush() itself. */
    fbcon_tick();
}

 

static int g_indent = 0;

static int kloglen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

void klog_indent(int up) {
    g_indent += up;
    if (g_indent < 0) g_indent = 0;
    if (g_indent > 2) g_indent = 2;
}

void klog_group(const char *name) {
     
    static const char dashes[] = "-----------------";
    fbcon_puts("\n");
    fbcon_puts(dashes); fbcon_puts(" klog: ");
    fbcon_puts(name);
    fbcon_puts(" ");
    for (int i = 0; i < (int)sizeof(dashes) - 1 - (int)kloglen(name); i++)
        fbcon_putc('-');
    fbcon_puts("\n");
    g_indent = 0;
}

void klog_summary(const char *what, int count) {
    char d[16]; int dn = 0;
    UINT32 v = (UINT32)count;
    do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v);
    klog_indent(-2);
    fbcon_puts("klog: ");
    fbcon_puts(what);
    fbcon_puts(" x");
    while (dn--) fbcon_putc(d[dn]);
    fbcon_puts("\n");
}
