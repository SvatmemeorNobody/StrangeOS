 
#include "lib/libstrange.h"

#define BLACK 0x00000000u
#define WHITE 0x00FFFFFFu
#define GREY  0x00808080u
#define DIM   0x00645A78u

#define COLS 40
#define ROWS 24
#define N    (COLS * ROWS)

 
static const int DX[4] = { 0, 1, 0, -1 };
static const int DY[4] = { -1, 0, 1, 0 };

static unsigned char cell[N];    
 
static short segx[512], segy[512];   /* body ring, head at index 0 */
static int len;
static int hx, hy, dx, dy;
static int dir;               

 
#define TURNQ 4
static int tq[TURNQ];
static int tqn, tqh;          /* count and head of the ring */

static void turn_reset(void) { tqn = 0; tqh = 0; }

static void turn_push(int nd) {
    if (nd < 0) return;
    if (tqn >= TURNQ) return;              /* full: drop rather than corrupt */
    tq[(tqh + tqn) % TURNQ] = nd;
    tqn++;
}

 
static int turn_apply(void) {
    for (int i = 0; i < tqn; i++) {
        int nd = tq[(tqh + i) % TURNQ];
        if (nd == (dir + 2) % 4) continue;         /* 180: skip, keep it */
        dir = nd; dx = DX[nd]; dy = DY[nd];
        for (int j = i; j + 1 < tqn; j++)
            tq[(tqh + j) % TURNQ] = tq[(tqh + j + 1) % TURNQ];
        tqn--;
        return 1;
    }
    return 0;
}

 
static int opt_step_hz   = 8;     /* snake steps per second */
static int opt_wrap      = 0;      
static int opt_rainbow   = 1;     /* 1 = cycle body colours */
static int menu_open, menu_sel;

static Setting menu_rows[3];
static void menu_build(void) {
    menu_rows[0].label = "Speed";   menu_rows[0].value = &opt_step_hz;
    menu_rows[0].min = 2; menu_rows[0].max = 24; menu_rows[0].step = 1;
    menu_rows[0].suffix = " steps/s"; menu_rows[0].choices[0] = 0;

    menu_rows[1].label = "Walls";   menu_rows[1].value = &opt_wrap;
    menu_rows[1].min = 0; menu_rows[1].max = 1; menu_rows[1].step = 1;
    menu_rows[1].suffix = 0;
    menu_rows[1].choices[0] = "solid"; menu_rows[1].choices[1] = "wrap";

    menu_rows[2].label = "Rainbow body"; menu_rows[2].value = &opt_rainbow;
    menu_rows[2].min = 0; menu_rows[2].max = 1; menu_rows[2].step = 1;
    menu_rows[2].suffix = 0;
    menu_rows[2].choices[0] = "off"; menu_rows[2].choices[1] = "on";
}
 
#define NFOOD 2
static int food_x[NFOOD], food_y[NFOOD];   /* -1 = none (board full) */
static int dead, score;
static uint64_t last_tick;

 

 
static int  flash_t, flash_x, flash_y;

 
#define NPART 24
static int    p_life[NPART];
static short p_x[NPART], p_y[NPART];
static short p_vx[NPART], p_vy[NPART];
static int    p_hue[NPART];

 
static const uint32_t HUE[8] = {
    RGB(120, 220, 255), RGB(140, 240, 170), RGB(255, 220, 120),
    RGB(255, 150, 140), RGB(210, 140, 255), RGB(140, 170, 255),
    RGB(255, 170, 210), RGB(160, 230, 230)
};

static void fx_burst(int cx, int cy) {
    for (int i = 0; i < NPART; i++) {
         
        p_x[i] = (short)cx; p_y[i] = (short)cy;
        p_vx[i] = (short)(((i * 7) % 11) - 5);
        p_vy[i] = (short)(((i * 5) % 11) - 5);
        p_life[i] = 26;
        p_hue[i] = i % 8;
    }
}

static void fx_tick(void) {
    if (flash_t > 0) flash_t--;
    for (int i = 0; i < NPART; i++) {
        if (p_life[i] <= 0) continue;
        p_life[i]--;
        p_x[i] = (short)(p_x[i] + p_vx[i]);
        p_y[i] = (short)(p_y[i] + p_vy[i]);
    }
}

 
static void place_food(int i) {
    for (int tries = 0; tries < 400; tries++) {
        int fx = 2 + (int)(SYS->tsc() % (uint64_t)(COLS - 4));
        int fy = 2 + (int)((SYS->tsc() >> 8) % (uint64_t)(ROWS - 4));
        if (cell[fy * COLS + fx]) continue;
        int clash = 0;
        for (int j = 0; j < NFOOD; j++)
            if (j != i && food_x[j] == fx && food_y[j] == fy) { clash = 1; break; }
        if (clash) continue;
        food_x[i] = fx; food_y[i] = fy;
        return;
    }
    food_x[i] = -1; food_y[i] = -1;      /* board full: no food here */
}

static void place_all_food(void) {
    for (int i = 0; i < NFOOD; i++) place_food(i);
}

static void reset(void) {
    for (int i = 0; i < N; i++) cell[i] = 0;
    len  = 4;
    hx = COLS / 2; hy = ROWS / 2;
    dx = 1; dy = 0;
    dir = 1;
    turn_reset();
     
    for (int i = 0; i < len; i++) {
        int x = hx - i, y = hy;
        if (x < 1) x = 1;
        segx[i] = (short)x;
        segy[i] = (short)y;
        cell[y * COLS + x] = (i == 0) ? 2 : 1;
    }
    score = 0;
    dead = 0;
    flash_t = 0; flash_x = -1; flash_y = -1;
    last_tick = (uint64_t)-1;
    for (int i = 0; i < NPART; i++) p_life[i] = 0;
     
    for (int i = 0; i < NFOOD; i++) {
        if (food_x[i] >= 0) cell[food_y[i] * COLS + food_x[i]] = 0;
    }
    place_all_food();
}

static void step(void) {
     
    turn_apply();

    int nhx = hx + dx, nhy = hy + dy;

     
    if (nhx < 1 || nhx >= COLS - 1 || nhy < 1 || nhy >= ROWS - 1) {
        if (opt_wrap) {
            if (nhx < 1) nhx = COLS - 2; else if (nhx >= COLS - 1) nhx = 1;
            if (nhy < 1) nhy = ROWS - 2; else if (nhy >= ROWS - 1) nhy = 1;
        } else {
            dead = 1; fx_burst(nhx, nhy); st_sound(ST_SND_DIE); return;
        }
    }

     
    int ate = -1;
    for (int i = 0; i < NFOOD; i++)
        if (food_x[i] >= 0 && nhx == food_x[i] && nhy == food_y[i]) { ate = i; break; }
    int eating = (ate >= 0);

     
    int limit = eating ? len : len - 1;
    for (int i = 0; i < limit; i++)
        if (segx[i] == nhx && segy[i] == nhy) {
            dead = 1; fx_burst(nhx, nhy); st_sound(ST_SND_DIE); return;
        }

     
    cell[segy[len - 1] * COLS + segx[len - 1]] = 0;
    if (eating && len < 512) len++;
    for (int i = len - 1; i > 0; i--) { segx[i] = segx[i - 1]; segy[i] = segy[i - 1]; }
    segx[0] = (short)nhx; segy[0] = (short)nhy;
    hx = nhx; hy = nhy;

    for (int i = 0; i < len; i++)
        cell[segy[i] * COLS + segx[i]] = (i == 0) ? 2 : 1;

    if (eating) {
        score++;
        flash_t = 26; flash_x = food_x[ate]; flash_y = food_y[ate];
        st_sound(ST_SND_PICKUP);
         
        place_food(ate);
    }
}

static void draw(int W, int H) {
    char buf[24];
    int cw = W / COLS, ch = (H - 60) / ROWS;
    int ox = (W - cw * COLS) / 2, oy = 56;

    SYS->gfx_fill_rect(0, 0, W, H, BLACK);

     
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++)
            if (((x + y) & 1) == 0)
                SYS->gfx_fill_rect(ox + x * cw, oy + y * ch, cw, ch, RGB(14, 18, 26));

    SYS->gfx_draw_rect(ox - 2, oy - 2, cw * COLS + 4, ch * ROWS + 4, GREY);

     
    for (int i = 0; i < NFOOD; i++) {
        if (food_x[i] < 0) continue;
        int pulse = flash_t > 18 ? 2 : 0;
        uint32_t c = i ? RGB(255, 170, 90) : RGB(255, 120, 140);
        SYS->gfx_fill_rect(ox + food_x[i] * cw + 3 - pulse,
                           oy + food_y[i] * ch + 3 - pulse,
                           cw - 6 + pulse * 2, ch - 6 + pulse * 2, c);
         
        SYS->gfx_fill_rect(ox + food_x[i] * cw + cw / 2 - 1,
                           oy + food_y[i] * ch + 1, 2, 2, RGB(90, 200, 110));
    }

     
    for (int i = len - 1; i >= 0; i--) {
        int x = segx[i], y = segy[i];
        if (x < 0 || x >= COLS || y < 0 || y >= ROWS) continue;
        uint32_t c = (i == 0) ? WHITE : (opt_rainbow ? HUE[i % 8] : DIM);
        SYS->gfx_fill_rect(ox + x * cw + 1, oy + y * ch + 1, cw - 2, ch - 2, c);
    }
     
    if (!dead && segx[0] >= 0 && segx[0] < COLS) {
        int ex = ox + segx[0] * cw, ey = oy + segy[0] * ch;
        int ex1 = ex + (dx > 0 ? cw - 6 : dx < 0 ? 3 : cw / 3);
        int ex2 = ex + (dx > 0 ? cw - 6 : dx < 0 ? 3 : (2 * cw) / 3);
        int ey1 = ey + (dy > 0 ? ch - 6 : dy < 0 ? 3 : ch / 3);
        int ey2 = ey + (dy > 0 ? ch - 6 : dy < 0 ? 3 : (2 * ch) / 3);
        SYS->gfx_fill_rect(ex1, ey1, 3, 3, BLACK);
        SYS->gfx_fill_rect(ex2, ey2, 3, 3, BLACK);
    }

    /* Eat flash: expanding ring. */
    if (flash_t > 0 && flash_x >= 0) {
        int r = (26 - flash_t) * 3;
        if (r > 3)
            SYS->gfx_draw_circle(ox + flash_x * cw + cw / 2,
                                 oy + flash_y * ch + ch / 2, r, RGB(255, 140, 160));
    }

    /* Death burst. */
    for (int i = 0; i < NPART; i++) {
        if (p_life[i] <= 0) continue;
        int cxp = ox + p_x[i] * cw + cw / 2, cyp = oy + p_y[i] * ch + ch / 2;
        int s = p_life[i] / 7 + 1;
        SYS->gfx_fill_rect(cxp - s / 2, cyp - s / 2, s, s, HUE[p_hue[i]]);
    }

    SYS->gfx_draw_string_scaled("SNAKE", ox, 20, 2, WHITE);
    itoa(score, buf, 10);
    SYS->gfx_draw_string("score", ox + cw * COLS - 90, 26, GREY);
    SYS->gfx_draw_string(buf, ox + cw * COLS - 40, 26, WHITE);
    itoa(len, buf, 10);
    SYS->gfx_draw_string("len", ox + cw * COLS - 180, 26, GREY);
    SYS->gfx_draw_string(buf, ox + cw * COLS - 140, 26, WHITE);

    if (dead) {
        SYS->gfx_fill_rect(0, H / 2 - 56, W, 112, RGB(10, 10, 14));
        SYS->gfx_draw_string_scaled("GAME OVER", W / 2 - 90, H / 2 - 34, 3,
                                    RGB(255, 110, 110));
        SYS->gfx_draw_string("R restarts - ESC settings - Q quits", W / 2 - 100, H / 2 + 22, GREY);
    }
    SYS->gfx_draw_string("arrows or WASD to steer - ESC settings - Q quits", ox, H - 24, GREY);
}

/* Scancodes this driver actually emits (kernel/hw/kbd.c extended_to_uefi):
 *   Up 0x01  Down 0x02  Right 0x03  Left 0x04  Home 0x05  End 0x06
 *   PgUp 0x07  PgDn 0x08  Insert 0x09  Delete 0x0A
 * ESC also reports ScanCode 0x17 with UnicodeChar 0 -- NOT 0x01. Testing for
 * 0x01 as "escape" is what made every arrow key quit the game.
 */
#define SC_UP 0x01
#define SC_DN 0x02
#define SC_RT 0x03
#define SC_LF 0x04
#define SC_ESC 0x17

void _start(void) {
    EFI_INPUT_KEY k;
    int W = SYS->gfx_width(), H = SYS->gfx_height();

    reset();
    menu_build();

    for (;;) {
         
        if (menu_open) {
            int rc = st_menu("SNAKE", menu_rows, 3, &menu_sel);
            if (rc == ST_MENU_QUIT) { st_score_save("snake", score); st_exit(); }
            menu_open = (rc != 0);
            if (menu_open) { draw(W, H); continue; }
        }

        /* ---- input ---- */
        {
                    int drained = 0;
                    while (SYS->read_key(&k) == 0 && drained < 32) {
                        drained++;
                        if (k.ScanCode == SC_ESC) { menu_open = 1; break; }
                        if (k.UnicodeChar == 'q' || k.UnicodeChar == 'Q')
                 
                st_exit();
            }
            if (dead) { if (k.UnicodeChar == 'r' || k.UnicodeChar == 'R') reset(); continue; }

            int nd = -1;
            if      (k.ScanCode == SC_UP) nd = 0;
            else if (k.ScanCode == SC_RT) nd = 1;
            else if (k.ScanCode == SC_DN) nd = 2;
            else if (k.ScanCode == SC_LF) nd = 3;
            else if (k.UnicodeChar == 'w' || k.UnicodeChar == 'W') nd = 0;
            else if (k.UnicodeChar == 'd' || k.UnicodeChar == 'D') nd = 1;
            else if (k.UnicodeChar == 's' || k.UnicodeChar == 'S') nd = 2;
            else if (k.UnicodeChar == 'a' || k.UnicodeChar == 'A') nd = 3;

             
            turn_push(nd);
        }

        if (!dead) {
             
            uint64_t hz = SYS->tsc_hz();
            uint64_t div = hz / (uint64_t)opt_step_hz;
            if (div < 1) div = 1;
            uint64_t now = SYS->tsc() / div;
            if (now != last_tick) {
                last_tick = now;
                step();
            }
        }

         
        fx_tick();

        draw(W, H);
        SYS->gfx_present();
    }
}
