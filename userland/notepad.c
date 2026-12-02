 

#include "lib/libstrange.h"

 
#define SC_UP  0x01
#define SC_DN  0x02
#define SC_RT  0x03
#define SC_LF  0x04
#define SC_HOME 0x05
#define SC_END  0x06
#define SC_PGUP 0x07
#define SC_PGDN 0x08
#define SC_DEL  0x0A
#define SC_ALT_F4 0x0B
#define SC_ESC  0x17

 
static const uint32_t BG     = RGB(30, 33, 46);
static const uint32_t BAR    = RGB(44, 49, 68);
static const uint32_t TEXT   = RGB(238, 242, 250);
static const uint32_t DIM    = RGB(168, 178, 200);
static const uint32_t CARET  = RGB(255, 214, 120);
static const uint32_t ACCENT = RGB(140, 200, 255);

#define PAD      24          /* left/right margin */
#define TOP      64          /* below the title bar */
#define LINE_H   18
#define COL_W    8            
#define MAXCOL   200

 
static char    buf[8192];
static int     len;
static int     cx, cy;        /* caret, in characters */
static int     top;           /* first visible line */

static int W, H;
static int rows_visible;

static int line_start(int line) {
    int i = 0, l = 0;
    while (i < len && l < line) {
        if (buf[i] == '\n') l++;
        i++;
    }
    return i;
}

static int line_end(int i) {
    while (i < len && buf[i] != '\n') i++;
    return i;
}

static int line_of(int pos) {
    int i = 0, l = 0;
    while (i < pos && i < len) {
        if (buf[i] == '\n') l++;
        i++;
    }
    return l;
}

static int col_of(int pos) {
    int ls = line_start(line_of(pos));
    return pos - ls;
}

static void clamp_caret(void) {
    if (cx < 0) cx = 0;
    if (cx > len) cx = len;

    int l = line_of(cx);
     
    if (l < top) top = l;
    if (l >= top + rows_visible) top = l - rows_visible + 1;
    if (top < 0) top = 0;
}

static void insert(int c) {
    if (len >= (int)sizeof(buf) - 1) return;
    for (int i = len; i > cx; i--) buf[i] = buf[i - 1];
    buf[cx++] = (char)c;
    len++;
}

static void backspace(void) {
    if (cx == 0) return;
    for (int i = cx - 1; i < len; i++) buf[i] = buf[i + 1];
    cx--;
    len--;
}

static void del(void) {
    if (cx >= len) return;
    for (int i = cx; i < len; i++) buf[i] = buf[i + 1];
    len--;
}

 
static int editable(int c) { return c >= 0x20 && c <= 0x7E; }

 
static void draw_line(int line, int y) {
    int a = line_start(line), b = line_end(a);
    int n = b - a;
    if (n > MAXCOL) n = MAXCOL;

     
    char tmp[MAXCOL + 2];
    for (int i = 0; i < n; i++) tmp[i] = buf[a + i];
    tmp[n] = 0;

    SYS->gfx_draw_string(tmp, PAD, y, TEXT);
}

static void draw(void) {
    SYS->gfx_fill_rect(0, 0, W, H, BG);

    /* Title bar */
    SYS->gfx_fill_rect(0, 0, W, 44, BAR);
    SYS->gfx_draw_string("notepad.self", PAD, 14, ACCENT);
    SYS->gfx_draw_string("ESC or Alt+F4 to quit", W - 240, 14, DIM);

    for (int l = 0; l < rows_visible; l++)
        draw_line(top + l, TOP + l * LINE_H);

     
    if (cy < len || cy == 0) {
        int line = line_of(cx);
        if (line >= top && line < top + rows_visible) {
            int col = col_of(cx);
            int x = PAD + col * COL_W;
            int y = TOP + (line - top) * LINE_H;
            SYS->gfx_fill_rect(x, y, 2, LINE_H - 4, CARET);
        }
    }

     
    SYS->gfx_draw_string("chars", PAD, H - 28, DIM);
    char n[16];
    itoa(len, n, 10);
    SYS->gfx_draw_string(n, PAD + 44, H - 28, TEXT);
    SYS->gfx_draw_string("line", PAD + 110, H - 28, DIM);
    itoa(line_of(cx) + 1, n, 10);
    SYS->gfx_draw_string(n, PAD + 150, H - 28, TEXT);

    SYS->gfx_present();
}

void _start(void) {
    W = SYS->gfx_width();
    H = SYS->gfx_height();
    rows_visible = (H - TOP - 44) / LINE_H;
    if (rows_visible < 1) rows_visible = 1;

    SYS->gfx_draw_string("notepad.self starting", PAD, TOP, DIM);
    SYS->gfx_present();

    const char *greeting = "notepad.self -- type here.\n"
                           "ESC or Alt+F4 quits.\n"
                           "\n"
                           "this is a ring 3 program: every pixel below came\n"
                           "through the syscall table.\n";
    for (const char *p = greeting; *p; p++) insert((unsigned char)*p);
    clamp_caret();

    EFI_INPUT_KEY k;

    for (;;) {
        draw();

         
        int got = 0;
        while (SYS->read_key(&k) == 0) {
            got = 1;
            break;
        }
        if (!got) {
            uint64_t ms = SYS->tsc() * 1000 / (SYS->tsc_hz() ? SYS->tsc_hz() : 1);
            uint64_t target = ms + 16;
            while (SYS->tsc() * 1000 / (SYS->tsc_hz() ? SYS->tsc_hz() : 1) < target)
                __asm__ __volatile__("pause");
            continue;
        }

        int quit = 0;

        if (k.ScanCode == SC_ALT_F4 && k.UnicodeChar == 0) {
            quit = 1;
        } else if (k.ScanCode == SC_ESC && k.UnicodeChar == 0) {
             
            quit = 1;
        } else if (k.ScanCode == SC_UP) {
             
            int ls = line_start(line_of(cx));
            if (cx > ls) { cx = ls - 1; if (cx < 0) cx = 0; }
            else if (cx > 0) { cx--; cx = line_start(line_of(cx)); }
        } else if (k.ScanCode == SC_DN) {
            int le = line_end(cx);
            if (le < len) cx = le + 1;
            else if (len < (int)sizeof(buf) - 2) cx = len + 1;
        } else if (k.ScanCode == SC_LF) {
            if (cx > 0) cx--;
            if (cx > line_start(line_of(cx))) cx--;
        } else if (k.ScanCode == SC_RT) {
            int le = line_end(cx);
            if (cx < le) cx++;
            else if (le < len) cx = le + 1;
        } else if (k.ScanCode == SC_HOME) {
            cx = line_start(line_of(cx));
        } else if (k.ScanCode == SC_END) {
            cx = line_end(cx);
        } else if (k.ScanCode == SC_DEL) {
            del();
        } else if (k.ScanCode == 0x0E) {
            backspace();                
        } else if (k.ScanCode == 0x39) {
            insert(' ');                
        } else if (editable(k.UnicodeChar)) {
            insert(k.UnicodeChar);
        }

        clamp_caret();

        if (quit) {
            draw();
            SYS->prog_exit();          /* does not return */
        }
    }
}