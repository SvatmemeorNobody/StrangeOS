 
#include "lib/libstrange.h"

 
#define BG        RGB(10, 12, 24)
#define FG        RGB(230, 235, 245)
#define DIM       RGB(90, 100, 130)
#define P1        RGB(120, 220, 255)
#define P2        RGB(255, 150, 190)
#define BALL_HOT  RGB(255, 230, 120)
#define FLASH     RGB(255, 120, 160)
#define WHITE     RGB(255, 255, 255)

 
#define TRAIL_N     26
#define TRAIL_GATE  3

#define PADDLE_W  14
#define PADDLE_H  116
#define BALL      7
#define SPEED     680       /* units/second at serve */
#define SPEED_MAX 1900       
#define SPEED_SCALE 27       

/* Scancodes this driver actually emits (kernel/hw/kbd.c extended_to_uefi):
 *   Up 0x01  Down 0x02  Right 0x03  Left 0x04  Home 0x05  End 0x06
 *   PgUp 0x07  PgDn 0x08  Insert 0x09  Delete 0x0A
 * ESC reports ScanCode 0x17 with UnicodeChar 0 -- NOT 0x01. The raw PS/2 set-1
 * codes (0x48/0x4D/0x50/0x4B) never reach a .self; the driver has already
 * translated them. Testing for those is what made arrows dead and Up quit. */
#define SC_UP  0x01
#define SC_DN  0x02
#define SC_ESC 0x17

#define AI_SPEED_PCT 108    
#define AI_RETHINK_MS 60   /* ditto */

 
#define TRAIL_PCT  60       
#define MAX_TILT_PCT 110
#define MIN_TILT_PCT 14

 
static int opt_ball_speed = SPEED;   /* units/second at serve */
static int opt_paddle_speed = 30;    /* px per keypress */
static int opt_difficulty = 1;       /* 0 easy .. 4 brutal */

/* Difficulty table. The bot's speed is a percentage of the ball's, its lead is
 * a deliberate error in pixels, and its rethink interval is how long it takes
 * to notice a new angle. Beating it means hitting it while it is still
 * committed to the old prediction, which is what the rethink interval buys. */
static const struct { int speed_pct, lead, rethink_ms; const char *name; }
DIFF[5] = {
    {  62,  62, 240, "Easy"    },
    {  82,  34, 150, "Normal"  },
    { 100,  20, 100, "Hard"    },
    { 116,  10,  60, "Expert"  },
    { 150,   0,  25, "Brutal"  }
};

 
#define PADDLE_STEP opt_paddle_speed

static int W, H;

static int p_y, a_y;
static int b_x, b_y;
static int b_vx, b_vy;      /* units/second */
static int b_speed;         /* current magnitude */
static int score_p, score_a;
static int rally;
static int best_rally;       
static int two_player;       
static int flash, flash_x, flash_y;
static int a_target_y;
static int a_think_at;

 
static int trail_x[TRAIL_N], trail_y[TRAIL_N];

/* Settings overlay state. */
static int menu_open, menu_sel;
static int menu_two;       

static Setting menu_rows[5];
static const char *DIFF_NAME[5] = { "Easy", "Normal", "Hard", "Expert", "Brutal" };
static const char *MODE_NAME[3] = { "1 player", "2 players" };

static void menu_build(void) {
    menu_rows[0].label = "Ball speed";  menu_rows[0].value = &opt_ball_speed;
    menu_rows[0].min = 340; menu_rows[0].max = 1200; menu_rows[0].step = 40;
    menu_rows[0].suffix = " px/s"; menu_rows[0].choices[0] = 0;

    menu_rows[1].label = "Paddle speed"; menu_rows[1].value = &opt_paddle_speed;
    menu_rows[1].min = 10; menu_rows[1].max = 60; menu_rows[1].step = 4;
    menu_rows[1].suffix = " px/key"; menu_rows[1].choices[0] = 0;

    menu_rows[2].label = "Difficulty";  menu_rows[2].value = &opt_difficulty;
    menu_rows[2].min = 0; menu_rows[2].max = 4; menu_rows[2].step = 1;
    menu_rows[2].suffix = 0;
    for (int i = 0; i < 5; i++) menu_rows[2].choices[i] = DIFF_NAME[i];

    menu_rows[3].label = "Mode";  menu_rows[3].value = &menu_two;
    menu_rows[3].min = 0; menu_rows[3].max = 1; menu_rows[3].step = 1;
    menu_rows[3].suffix = 0;
    menu_rows[3].choices[0] = MODE_NAME[0];
    menu_rows[3].choices[1] = MODE_NAME[1];

    menu_two = two_player;
}

static void trail_push(int x, int y) {
    int dx = x - trail_x[0];
    int dy = y - trail_y[0];
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
     
    if (dx < TRAIL_GATE && dy < TRAIL_GATE) return;

    for (int i = TRAIL_N - 1; i > 0; i--) {
        trail_x[i] = trail_x[i - 1];
        trail_y[i] = trail_y[i - 1];
    }
    trail_x[0] = x;
    trail_y[0] = y;
}

static void trail_reset(int x, int y) {
    for (int i = 0; i < TRAIL_N; i++) { trail_x[i] = x; trail_y[i] = y; }
}

 
static int scale(int v, int num, int den) {
     
    return den ? (v * num) / den : 0;
}

static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

 
static int isqrt(int v) {
     
    if (v <= 0) return 0;
    int r = 0;
    while ((uint64_t)(r + 1) * (uint64_t)(r + 1) <= (uint64_t)v) r++;
    if ((uint64_t)v - (uint64_t)r * (uint64_t)r > (uint64_t)r) r++;
    return r;
}

 
static int rects_hit(int ax, int ay, int aw, int ah,
                     int bx, int by, int bw, int bh) {
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

 
static uint32_t mix(uint32_t fg, uint32_t bg, int t) {
    int fr = (int)((fg >> 16) & 0xFF), fg_ = (int)((fg >> 8) & 0xFF), fb = (int)(fg & 0xFF);
    int br = (int)((bg >> 16) & 0xFF), bg_ = (int)((bg >> 8) & 0xFF), bb = (int)(bg & 0xFF);
    return RGB(fr * t / 255 + br * (255 - t) / 255,
               fg_ * t / 255 + bg_ * (255 - t) / 255,
               fb * t / 255 + bb * (255 - t) / 255);
}

 
static void glow_disc(int cx, int cy, int r, uint32_t c, int strength) {
     
     
     
    static const int WEIGHT[3] = { 255, 90, 34 };    /* 255/255, /4*90, /4*34 */
    for (int k = 0; k < 3; k++) {
        int i = 3 - k;
        int rr = r + (i * r * 3) / 4;
        int t = (strength * WEIGHT[k]) / 255;
         
        if (t > 255) t = 255;
        if (t < 0) t = 0;
        if (t < 8) continue;
        SYS->gfx_fill_circle(cx, cy, rr, mix(c, BG, t));
    }
    SYS->gfx_fill_circle(cx, cy, r, c);
}

static void draw_score(int x, int y, int v, uint32_t c) {
    char buf[16];
    SYS->gfx_draw_string_scaled(itoa(v, buf, 10), x, y, 3, c);
}

static void serve(int toward_player) {
    b_x = W / 2 - BALL / 2;
    b_y = H / 2 - BALL / 2;
    b_speed = opt_ball_speed;           
    b_vx = (toward_player ? -1 : 1) * b_speed;
    b_vy = scale(b_speed, 2, 5);
    if (rally & 1) b_vy = -b_vy;
    a_target_y = H / 2 - PADDLE_H / 2;
    trail_reset(b_x + BALL / 2, b_y + BALL / 2);   /* no streak across a serve */
}

 
static void return_ball(int face_centre, int dir) {
     
    int off = (b_y + BALL / 2) - face_centre;
    if (off < -(PADDLE_H / 2)) off = -(PADDLE_H / 2);
    if (off >  (PADDLE_H / 2)) off =  (PADDLE_H / 2);

     
    b_speed += scale(b_speed, SPEED_SCALE - 25, 25);
     
    int cap = opt_ball_speed * 5 / 2;
    if (cap > 2400) cap = 2400;
    if (b_speed > cap) b_speed = cap;

     
    int ratio = scale(off, MAX_TILT_PCT, PADDLE_H / 2);

     
    if (ratio > -MIN_TILT_PCT && ratio < MIN_TILT_PCT) {
        ratio = (ratio < 0 || (off < 0 && ratio == 0)) ? -MIN_TILT_PCT
                                                       :  MIN_TILT_PCT;
        if (ratio == 0) ratio = MIN_TILT_PCT;
    }

     
    {
        uint64_t sq = (uint64_t)b_speed * b_speed;
        int den = 10000 + ratio * ratio;
        int vx = isqrt((int)((sq * 10000) / (uint64_t)den));
        int rest = (int)(sq - (uint64_t)vx * vx);
        int vy;

         
        if (rest <= 0) {
            vy = scale(b_speed, MIN_TILT_PCT, 100);
            vx = b_speed - scale(vy, 3, 4);       /* keep the magnitude sane */
        } else {
            vy = isqrt(rest);
        }
        if (vy < scale(b_speed, MIN_TILT_PCT, 140))
            vy = scale(b_speed, MIN_TILT_PCT, 140);
        if (vx < 1) vx = 1;

        b_vx = dir * vx;                    /* exactly one sign decision */
        b_vy = (ratio < 0) ? -vy : vy;
    }

    rally++;
    if (rally > best_rally) best_rally = rally;
    flash = 1;
}

void _start(void) {
    EFI_INPUT_KEY k;
    uint64_t last, now_ms;

     
    best_rally = st_score_load("pong");
    menu_build();

    W = SYS->gfx_width();
    H = SYS->gfx_height();

    p_y = (H - PADDLE_H) / 2;
    a_y = p_y;
    score_p = score_a = 0;
    rally = 0;
    flash = 0;
    serve(1);
    last = SYS->tsc();

    for (;;) {
        int dt_ms;

         
        if (menu_open) {
            int rc = st_menu("PONG", menu_rows, 4, &menu_sel);
            if (rc == ST_MENU_QUIT) { st_score_save("pong", best_rally); st_exit(); }
            if (rc == 0) menu_open = 0;
            else         { two_player = menu_two; continue; }
        }

        /* ---- input ---- */
        while (SYS->read_key(&k) == 0) {
            if (k.ScanCode == SC_ESC) { menu_open = 1; break; }
            if (k.UnicodeChar == 'q' || k.UnicodeChar == 'Q') {
                st_score_save("pong", best_rally);
                 
                st_exit();
            }
            if (k.UnicodeChar == '1') { two_player = 0; a_think_at = -9999; }
            if (k.UnicodeChar == '2') { two_player = 1; }
            if (k.UnicodeChar == 'r' || k.UnicodeChar == 'R') {
                score_p = score_a = 0;
                rally = 0;
                serve(1);
            }

            /* player 1: W / S */
            if (k.UnicodeChar == 'w' || k.UnicodeChar == 'W') p_y -= PADDLE_STEP;
            if (k.UnicodeChar == 's' || k.UnicodeChar == 'S') p_y += PADDLE_STEP;

             
            if (two_player) {
                if (k.ScanCode == SC_UP) a_y -= PADDLE_STEP;
                if (k.ScanCode == SC_DN) a_y += PADDLE_STEP;
            }
        }
        p_y = clampi(p_y, 0, H - PADDLE_H);
        a_y = clampi(a_y, 0, H - PADDLE_H);

        now_ms = SYS->tsc() * 1000 / SYS->tsc_hz();
        dt_ms = (int)(now_ms - (uint64_t)(last * 1000 / SYS->tsc_hz()));
        last = SYS->tsc();
        if (dt_ms > 40) dt_ms = 40;
        if (dt_ms < 0)  dt_ms = 0;

        /* ---- opponent ---- */
        if (!two_player) {
            int spd  = DIFF[opt_difficulty].speed_pct;
            int lead = DIFF[opt_difficulty].lead;
            int rt   = DIFF[opt_difficulty].rethink_ms;

            if ((int)now_ms - a_think_at >= rt) {
                a_think_at = (int)now_ms;
                if (b_vx > 0) {
                     
                    a_target_y = b_y + BALL / 2 - PADDLE_H / 2
                                + (b_vy > 0 ? lead : -lead);
                } else {
                    a_target_y += (H / 2 - PADDLE_H / 2 - a_target_y) / 8;
                }
            }
            {
                int step = scale(b_speed, spd, 100) * dt_ms / 1000;
                if      (a_target_y < a_y) a_y -= step;
                else if (a_target_y > a_y) a_y += step;
                a_y = clampi(a_y, 0, H - PADDLE_H);
            }
        }

        /* ---- ball ---- */
        int old_x = b_x, old_y = b_y;
        b_x += b_vx * dt_ms / 1000;
        b_y += b_vy * dt_ms / 1000;

        if (b_y < 0)         { b_y = 0;          b_vy = -b_vy; st_sound(ST_SND_BOUNCE); }
        if (b_y > H - BALL) { b_y = H - BALL;  b_vy = -b_vy; st_sound(ST_SND_BOUNCE); }

         
        int sx = (b_x < old_x) ? b_x : old_x;
        int sy = (b_y < old_y) ? b_y : old_y;
        int sw = ((b_x > old_x) ? b_x : old_x) + BALL - sx;
        int sh = ((b_y > old_y) ? b_y : old_y) + BALL - sy;

        if (b_vx < 0 && rects_hit(sx, sy, sw, sh, 0, p_y, PADDLE_W, PADDLE_H)) {
            b_x = PADDLE_W;
            flash_x = PADDLE_W; flash_y = b_y;
            return_ball(p_y + PADDLE_H / 2, +1);
            st_sound(ST_SND_HIT);
        }
        if (b_vx > 0 && rects_hit(sx, sy, sw, sh, W - PADDLE_W, a_y, PADDLE_W, PADDLE_H)) {
            b_x = W - PADDLE_W - BALL;
            flash_x = W - PADDLE_W; flash_y = b_y;
            return_ball(a_y + PADDLE_H / 2, -1);
            st_sound(ST_SND_HIT);
        }

        if (b_x < -BALL)     { score_a++; rally = 0; serve(0); st_sound(ST_SND_SCORE); }
        if (b_x > W + BALL)  { score_p++; rally = 0; serve(1); st_sound(ST_SND_SCORE); }

        if (flash) flash--;

         
        trail_push(b_x + BALL / 2, b_y + BALL / 2);

         
        SYS->gfx_fill_rect(0, 0, W, H, BG);

        for (int i = 0; i < H; i += 44)
            SYS->gfx_fill_rect(W / 2 - 2, i, 4, 24, DIM);

        SYS->gfx_fill_rect(0,          p_y, PADDLE_W, PADDLE_H, P1);
        SYS->gfx_fill_rect(W - PADDLE_W, a_y, PADDLE_W, PADDLE_H,
                           two_player ? P2 : FLASH);

         
        if (flash > 0) {
            int s = BALL + flash * 4;
            SYS->gfx_draw_circle(flash_x + PADDLE_W / 2, flash_y + BALL / 2,
                                 s / 2, mix(WHITE, FLASH, flash / 6));
        }

         
        {
            for (int g = TRAIL_N - 1; g > 0; g--) {
                int x0 = trail_x[g], y0 = trail_y[g];
                int x1 = trail_x[g - 1], y1 = trail_y[g - 1];
                int dist = (x1 > x0 ? x1 - x0 : x0 - x1);
                int ddy = (y1 > y0 ? y1 - y0 : y0 - y1);
                if (ddy > dist) dist = ddy;
                int steps = dist / 5;
                if (steps < 1) steps = 1;
                if (steps > 6) steps = 6;

                for (int s = 0; s < steps; s++) {
                    int px = x0 + (x1 - x0) * s / steps;
                    int py = y0 + (y1 - y0) * s / steps;
                     
                    int pos = ((g * steps - s) * 256) / (TRAIL_N * steps);
                    int t = 255 - (pos * 255) / 256;
                    int r = ((BALL / 2) * t * TRAIL_PCT) / (100 * 255);
                    if (r < 1) r = 1;
                    SYS->gfx_fill_circle(px, py, r, mix(WHITE, BG, t));
                }
            }
        }

         
        glow_disc(b_x + BALL / 2, b_y + BALL / 2, BALL / 2, BALL_HOT, 200);

        draw_score(W / 2 - 84, 30, score_p, P1);
        draw_score(W / 2 + 62, 30, score_a, two_player ? P2 : FLASH);

         
        {
            char buf[24];
            SYS->gfx_draw_string("speed", 24, H - 96, DIM);
            itoa(b_speed * 100 / opt_ball_speed, buf, 10);   /* vs the serve speed */
            SYS->gfx_draw_string(buf, 74, H - 96, FG);
            SYS->gfx_draw_string("%  rally", 100, H - 96, DIM);
            itoa(rally, buf, 10);
            SYS->gfx_draw_string(buf, 170, H - 96, FG);
            SYS->gfx_draw_string("  best", 210, H - 96, DIM);
            itoa(best_rally, buf, 10);
            SYS->gfx_draw_string(buf, 260, H - 96, FG);
            if (!two_player) {
                SYS->gfx_draw_string("  bot", 330, H - 96, DIM);
                SYS->gfx_draw_string(DIFF[opt_difficulty].name, 372, H - 96, FG);
            }
        }

         
        {
            uint32_t mc = two_player ? P2 : FLASH;
            SYS->gfx_draw_string(two_player ? "2 PLAYERS" : "1 PLAYER",
                                 W / 2 - 40, H - 62, mc);
        }
        if (two_player) {
            SYS->gfx_draw_string("P1: W / S", 24, H - 34, P1);
            SYS->gfx_draw_string("P2: up / down arrows", 130, H - 34, P2);
            SYS->gfx_draw_string("R reset - ESC settings - Q quits",
                                 330, H - 34, DIM);
        } else {
            SYS->gfx_draw_string("W/S or arrows to move", 24, H - 34, P1);
            SYS->gfx_draw_string("R reset - ESC settings - Q quits",
                                 200, H - 34, DIM);
        }
        SYS->gfx_present();
    }
}