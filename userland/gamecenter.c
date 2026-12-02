 
#include "lib/libstrange.h"

#define BG      RGB(8, 10, 20)
#define PANEL   RGB(20, 24, 44)
#define EDGE    RGB(60, 70, 110)
#define FG      RGB(225, 232, 245)
#define DIM     RGB(105, 118, 150)
#define ACCENT  RGB(120, 220, 255)
#define ACC2    RGB(255, 190, 110)
#define GOOD    RGB(140, 240, 170)

#define MAXG 4

static const char *g_name[MAXG] = {
    "Pong", "Snake", "Tetris", "Hello"
};
static const char *g_file[MAXG] = {
    "pong.self", "snake.self", "tetris.self", "hello.self"
};
 
static const char *g_tag[MAXG] = {
    "pong", "snake", "tetris", "hello"
};
static const char *g_desc[MAXG] = {
    "vs the machine, rally speeds up",
    "grid snake, walls are fatal",
    "falling blocks, clear the rows",
    "the first .self, prints and draws"
};

static int g_sel;
static int g_hold;           
static int g_t0;

 
static int read_score(int i) { return st_score_load(g_tag[i]); }

static void draw(void) {
    int W = SYS->gfx_width(), H = SYS->gfx_height();
    int rowh = 74;
    int top  = H / 2 - (MAXG * rowh) / 2 - 20;
    int cw   = 560, cx = (W - cw) / 2;

    SYS->gfx_fill_rect(0, 0, W, H, BG);

     
    int ph = (int)(SYS->tsc() / (SYS->tsc_hz() / 2)) % 360;
    uint32_t title_c = (ph < 180) ? ACCENT : ACC2;
    SYS->gfx_draw_string_scaled("GAME CENTER", W / 2 - 150, 46, 4, title_c);
    SYS->gfx_draw_rect(W / 2 - 158, 90, 316, 2, EDGE);

    for (int i = 0; i < MAXG; i++) {
        int y = top + i * rowh;
        int on = (i == g_sel);

        SYS->gfx_fill_rounded_rect(cx, y, cw, rowh - 12, 10,
                                   on ? PANEL : RGB(14, 17, 32));
        SYS->gfx_draw_rect(cx, y, cw, rowh - 12, on ? ACCENT : EDGE);

        if (on) {
            /* Selection marker */
            SYS->gfx_fill_circle(cx - 22, y + (rowh - 12) / 2, 7, ACCENT);
            SYS->gfx_draw_circle(cx - 22, y + (rowh - 12) / 2, 12, ACC2);
        }

        SYS->gfx_draw_string_scaled(g_name[i], cx + 24, y + 12, 2,
                                    on ? FG : DIM);
        SYS->gfx_draw_string(g_desc[i], cx + 24, y + 46, on ? DIM : RGB(70, 80, 105));

         
        int sc = read_score(i);
        char buf[16];
        SYS->gfx_draw_string("best", cx + cw - 128, y + 16, DIM);
        itoa(sc, buf, 10);
        SYS->gfx_draw_string_scaled(buf, cx + cw - 76, y + 12, 2,
                                    sc ? GOOD : RGB(60, 68, 92));
    }

    SYS->gfx_draw_string(g_file[g_sel], cx, H - 92, ACC2);
    SYS->gfx_draw_string("up/down to move - ENTER launches - Q quits",
                         cx, H - 56, DIM);
    SYS->gfx_draw_string("ENTER hands the game to the kernel and this menu exits",
                         cx, H - 34, RGB(70, 80, 105));
    SYS->gfx_present();
}

void _start(void) {
    EFI_INPUT_KEY k;

    g_sel = 0;
    draw();

    for (;;) {
        while (SYS->read_key(&k) == 0) {
             
            if (k.ScanCode == 0x17) return;                    /* ESC */
            if (k.UnicodeChar == 'q' || k.UnicodeChar == 'Q') st_exit();

             
            if (k.UnicodeChar == 13) {
                if (SYS->spawn_next(g_file[g_sel]) == ST_OK) st_exit();
                 
            }

            if (k.ScanCode == 0x01 || k.UnicodeChar == 'w' || k.UnicodeChar == 'W') {
                g_sel = (g_sel + MAXG - 1) % MAXG; g_t0 = 0;
            }
            if (k.ScanCode == 0x02 || k.UnicodeChar == 's' || k.UnicodeChar == 'S') {
                g_sel = (g_sel + 1) % MAXG; g_t0 = 0;
            }
        }

         
        if (g_hold) {
            uint64_t now = SYS->tsc() * 1000 / SYS->tsc_hz();
            int dt = (int)now - g_t0;
            if (dt > 400 && dt % 110 < 20) g_sel = (g_sel + 1) % MAXG;
            if (dt > 400) g_t0 = (int)now - 400;
        }

        draw();
    }
}
