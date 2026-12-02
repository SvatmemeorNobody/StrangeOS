 
#include "lib/libstrange.h"

#define BG     RGB(8, 9, 18)
#define GRID   RGB(26, 30, 48)
#define BORDER RGB(60, 70, 105)
#define FG     RGB(228, 234, 246)
#define DIM    RGB(100, 112, 145)
#define P2_C   RGB(255, 150, 190)

 
static const uint32_t PIECE_COL[8] = {
    RGB(0,0,0),        /* 0 = empty */
    RGB(90, 210, 255), /* I  cyan   */
    RGB(255, 210, 70), /* O  yellow */
    RGB(200, 110, 255),/* T  purple */
    RGB(110, 230, 140),/* S  green  */
    RGB(255, 110, 110),/* Z  red    */
    RGB(110, 140, 255) /* J  blue   */
};

#define COLS 10
#define ROWS 20
#define HID  2                 

#define NCELL ((COLS) * (ROWS + HID))

static uint8_t board[NCELL];   /* 0 empty, else piece id 1..7 */

 
static const uint16_t BASE[8] = {
    0x0000,   /* 0 empty            */
    0x00F0,   /* 1 I   row 1        */
    0x0660,   /* 2 O   centre 2x2   */
    0x0072,   /* 3 T   nub on top    */
    0x0360,   /* 4 S                 */
    0x0630,   /* 5 Z                 */
    0x0071,   /* 6 J   nub left      */
    0x0074    /* 7 L   nub right     */
};

static uint16_t SHAPE[8][4];

static uint16_t rot_cw(uint16_t m) {
    uint16_t o = 0;
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            if (m & (1u << (r * 4 + c)))
                o |= (uint16_t)(1u << ((3 - c) * 4 + r));
    return o;
}

static void shapes_init(void) {
    for (int i = 0; i < 8; i++) {
        uint16_t m = BASE[i];
        SHAPE[i][0] = m;
        SHAPE[i][1] = rot_cw(SHAPE[i][0]);
        SHAPE[i][2] = rot_cw(SHAPE[i][1]);
        SHAPE[i][3] = rot_cw(SHAPE[i][2]);
    }
}

static int  cur, rot, px, py;      /* piece id 1..7, rotation, x, y */
static int  seq;                   /* which piece comes next, 0..6 */
static int  score, lines, level;
static int  over;
static int  drop_ms;
static int  combo;            /* consecutive line clears */
static int  b2b;              /* consecutive tetrises */
static int  hi_score;          

 
static int opt_gravity = 1;    
static int opt_start_level = 0;
static int opt_ghost = 1;
static int menu_open, menu_sel;

static Setting menu_rows[3];
static void menu_build(void) {
    menu_rows[0].label = "Gravity";  menu_rows[0].value = &opt_gravity;
    menu_rows[0].min = 1; menu_rows[0].max = 5; menu_rows[0].step = 1;
    menu_rows[0].suffix = "x"; menu_rows[0].choices[0] = 0;

    menu_rows[1].label = "Start level"; menu_rows[1].value = &opt_start_level;
    menu_rows[1].min = 0; menu_rows[1].max = 9; menu_rows[1].step = 1;
    menu_rows[1].suffix = 0; menu_rows[1].choices[0] = 0;

    menu_rows[2].label = "Ghost piece"; menu_rows[2].value = &opt_ghost;
    menu_rows[2].min = 0; menu_rows[2].max = 1; menu_rows[2].step = 1;
    menu_rows[2].suffix = 0;
    menu_rows[2].choices[0] = "off"; menu_rows[2].choices[1] = "on";
}

static int scale(int v, int num, int den) { return (v * num) / den; }

/* Scancodes this driver actually emits (kernel/hw/kbd.c extended_to_uefi):
 *   Up 0x01  Down 0x02  Right 0x03  Left 0x04  Home 0x05  End 0x06
 *   PgUp 0x07  PgDn 0x08  Insert 0x09  Delete 0x0A
 * ESC reports ScanCode 0x17 with UnicodeChar 0 -- NOT 0x01. The raw PS/2 set-1
 * codes (0x48/0x4D/0x50/0x4B) never reach a .self; the driver has already
 * translated them. Testing for those is what made arrows dead and Up quit. */
#define SC_UP 0x01
#define SC_DN 0x02
#define SC_RT 0x03
#define SC_LF 0x04
#define SC_ESC 0x17

static uint32_t px_col(void) { return PIECE_COL[cur & 7]; }

 
static int fits(int x, int y, int r) {
    uint16_t m = SHAPE[cur & 7][r & 3];
    for (int row = 0; row < 4; row++)
        for (int col = 0; col < 4; col++) {
            if (!(m & (1u << (row * 4 + col)))) continue;
            int cx = x + col, cy = y + row;
            if (cx < 0 || cx >= COLS) return 0;
            if (cy >= ROWS + HID) return 0;
            if (cy < 0) continue;
            if (board[cy * COLS + cx]) return 0;
        }
    return 1;
}

static void lock_piece(void) {
    uint16_t m = SHAPE[cur & 7][rot & 3];
    int full_row[ROWS], any_full = 0;

    for (int row = 0; row < 4; row++)
        for (int col = 0; col < 4; col++) {
            if (!(m & (1u << (row * 4 + col)))) continue;
            int cx = px + col, cy = py + row;
            if (cx < 0 || cx >= COLS) continue;
            if (cy < 0 || cy >= ROWS + HID) continue;
            board[cy * COLS + cx] = (uint8_t)(cur & 7);
        }

    for (int y = 0; y < ROWS; y++) {
        int full = 1;
        for (int x = 0; x < COLS; x++)
            if (!board[y * COLS + x]) { full = 0; break; }
        if (full) { full_row[any_full++] = y; }
    }

    if (any_full) {
         
        for (int i = any_full - 1; i >= 0; i--) {
            int y = full_row[i];
            for (int yy = y; yy > 0; yy--)
                for (int x = 0; x < COLS; x++)
                    board[yy * COLS + x] = board[(yy - 1) * COLS + x];
            for (int x = 0; x < COLS; x++) board[x] = 0;
        }
        lines += any_full;

         
        static const int LINE_SCORE[5] = { 0, 100, 300, 500, 800 };
        int base = (any_full >= 1 && any_full <= 4) ? LINE_SCORE[any_full] : 0;
        score += base * level;

        combo++;
        if (combo > 1) score += 50 * combo * level;   /* combo counts clears in a row */

        if (any_full == 4) {
            b2b++;
            if (b2b > 1) score += 400 * level;         /* back-to-back tetris */
        } else {
            b2b = 0;
        }

        if (score > hi_score) hi_score = score;
        level = 1 + lines / 10;
        st_sound(ST_SND_BEEP);
    } else {
        combo = 0;
        b2b = 0;
        st_sound(ST_SND_BEEP);
    }
}

static void spawn(void) {
     
    seq = (seq + 1) % 7;
    cur = seq + 1;               /* ids 1..7 */
    rot = 0;
    px = 3;
    py = 0;
     
    py = 0;
    if (!fits(px, py, rot)) { over = 1; st_sound(ST_SND_BEEP); }
}

static void reset(void) {
    for (int i = 0; i < NCELL; i++) board[i] = 0;
    score = lines = 0;
    over = 0;
    combo = 0;
    b2b = 0;
    drop_ms = 620;
    level = 1 + opt_start_level;
    seq = 6;               
    spawn();
}

static void draw(void) {
    int W = SYS->gfx_width(), H = SYS->gfx_height();
    int cell_px = 22;
    int rows = ROWS + HID;
     
    int bw = COLS * cell_px, bh = rows * cell_px;
    int ox = (W - bw) / 2, oy = 76;

    SYS->gfx_fill_rect(0, 0, W, H, BG);

    /* Playfield */
    SYS->gfx_fill_rect(ox, oy, bw, bh, RGB(13, 15, 28));
    for (int x = 0; x <= COLS; x++)
        SYS->gfx_fill_rect(ox + x * cell_px, oy, 1, bh, GRID);
    for (int y = 0; y <= rows; y++)
        SYS->gfx_fill_rect(ox, oy + y * cell_px, bw, 1, GRID);
    SYS->gfx_draw_rect(ox - 2, oy - 2, bw + 4, bh + 4, BORDER);

    /* Settled blocks */
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < COLS; x++) {
            uint8_t v = board[y * COLS + x];
            if (!v) continue;
            int sx = ox + x * cell_px, sy = oy + y * cell_px;
            SYS->gfx_fill_rect(sx + 1, sy + 1, cell_px - 2, cell_px - 2, PIECE_COL[v]);
            SYS->gfx_draw_rect(sx + 1, sy + 1, cell_px - 2, cell_px - 2,
                               RGB(0, 0, 0));
        }

     
    if (!over) {
        uint16_t m = SHAPE[cur & 7][rot & 3];
         
        int gy = py;
        for (int guard = 0; guard <= ROWS + HID; guard++) {
            if (!fits(px, gy + 1, rot)) break;
            gy++;
        }

         
        for (int row = 0; opt_ghost && row < 4; row++)
            for (int col = 0; col < 4; col++) {
                if (!(m & (1u << (row * 4 + col)))) continue;
                int gyy = gy + row;
                if (gyy != py + row && gyy >= 0 && gyy < rows)
                    SYS->gfx_draw_rect(ox + (px + col) * cell_px + 2,
                                       oy + gyy * cell_px + 2,
                                       cell_px - 4, cell_px - 4, DIM);
            }
        for (int row = 0; row < 4; row++)
            for (int col = 0; col < 4; col++) {
                if (!(m & (1u << (row * 4 + col)))) continue;
                int cy = py + row;
                if (cy >= 0 && cy < rows)
                    SYS->gfx_fill_rect(ox + (px + col) * cell_px + 1,
                                      oy + cy * cell_px + 1,
                                      cell_px - 2, cell_px - 2, px_col());
            }
    }

    /* Side panel */
    int px2 = ox + bw + 40;
    SYS->gfx_draw_string("SCORE", px2, oy + 10, DIM);
    char buf[16];
    itoa(score, buf, 10);
    SYS->gfx_draw_string_scaled(buf, px2, oy + 28, 2, FG);

    SYS->gfx_draw_string("LINES", px2, oy + 82, DIM);
    itoa(lines, buf, 10);
    SYS->gfx_draw_string_scaled(buf, px2, oy + 100, 2, FG);

    SYS->gfx_draw_string("LEVEL", px2, oy + 154, DIM);
    itoa(level, buf, 10);
    SYS->gfx_draw_string_scaled(buf, px2, oy + 172, 2, FG);

    /* Next piece */
    SYS->gfx_draw_string("NEXT", px2, oy + 240, DIM);
    {
        int nid = ((seq + 1) % 7) + 1;
        uint16_t m = SHAPE[nid][0];
        for (int row = 0; row < 4; row++)
            for (int col = 0; col < 4; col++) {
                if (!(m & (1u << (row * 4 + col)))) continue;
                SYS->gfx_fill_rect(px2 + col * 16, oy + 262 + row * 16,
                                   14, 14, PIECE_COL[nid]);
            }
    }

     
    SYS->gfx_draw_string("BEST", px2, oy + 310, DIM);
    itoa(hi_score, buf, 10);
    SYS->gfx_draw_string(buf, px2, oy + 328, RGB(150, 160, 190));

    if (combo > 1) {
        SYS->gfx_draw_string("COMBO", px2, oy + 356, RGB(255, 210, 110));
        itoa(combo, buf, 10);
        SYS->gfx_draw_string(buf, px2 + 70, oy + 356, RGB(255, 210, 110));
    }
    if (b2b > 1) {
        SYS->gfx_draw_string("BACK-TO-BACK", px2, oy + 378, P2_C);
        itoa(b2b, buf, 10);
        SYS->gfx_draw_string(buf, px2 + 118, oy + 378, P2_C);
    }

     
    {
        static const char *lbl[5] = { "", "1 line", "2 lines", "3 lines", "TETRIS" };
        char sc[16];
        itoa(100 * level, sc, 10);
        SYS->gfx_draw_string(lbl[1], px2, oy + 412, DIM);
        SYS->gfx_draw_string(sc, px2 + 78, oy + 412, FG);
        itoa(300 * level, sc, 10);
        SYS->gfx_draw_string(lbl[2], px2, oy + 434, DIM);
        SYS->gfx_draw_string(sc, px2 + 78, oy + 434, FG);
        itoa(500 * level, sc, 10);
        SYS->gfx_draw_string(lbl[3], px2, oy + 456, DIM);
        SYS->gfx_draw_string(sc, px2 + 78, oy + 456, FG);
        itoa(800 * level, sc, 10);
        SYS->gfx_draw_string(lbl[4], px2, oy + 478, RGB(255, 210, 110));
        SYS->gfx_draw_string(sc, px2 + 78, oy + 478, RGB(255, 210, 110));
    }

    SYS->gfx_draw_string_scaled("TETRIS", (W - 6 * 8 * 3) / 2, 30, 3, FG);

     
    int hy = oy + bh + 40;
    SYS->gfx_fill_rect(ox - 2, hy - 12, bw + 4, 148, RGB(16, 19, 34));
    SYS->gfx_draw_rect(ox - 2, hy - 12, bw + 4, 148, RGB(45, 52, 80));
    SYS->gfx_draw_string("KEYS", ox + 14, hy, DIM);
    SYS->gfx_draw_string("left / right  or  a / d   move", ox + 14, hy + 24, FG);
    SYS->gfx_draw_string("up or w    rotate cw     x   rotate ccw",
                         ox + 14, hy + 48, FG);
    SYS->gfx_draw_string("down / s    soft drop     space   hard drop",
                         ox + 14, hy + 72, FG);
    SYS->gfx_draw_string("ESC  settings            r   restart",
                         ox + 14, hy + 96, FG);

    if (over) {
        SYS->gfx_fill_rect(0, H / 2 - 60, W, 120, RGB(8, 9, 18));
        SYS->gfx_draw_string_scaled("GAME OVER", W / 2 - 120, H / 2 - 40, 4,
                                    RGB(255, 110, 110));
        SYS->gfx_draw_string("R restarts - ESC settings - Q quits",
                             W / 2 - 100, H / 2 + 20, DIM);
    }
    SYS->gfx_present();
}

void _start(void) {
    EFI_INPUT_KEY k;
    uint64_t last_drop_ms = 0;

    shapes_init();
    hi_score = st_score_load("tetris");
    menu_build();
    reset();

    for (;;) {
        uint64_t now_ms;

         
        if (menu_open) {
            int rc = st_menu("TETRIS", menu_rows, 3, &menu_sel);
            if (rc == ST_MENU_QUIT) { st_score_save("tetris", score); st_exit(); }
            menu_open = (rc != 0);
            if (menu_open) continue;
        }

        while (SYS->read_key(&k) == 0) {
            /* Scancodes this driver actually emits (kernel/hw/kbd.c,
             * extended_to_uefi). The old code tested 0x48/0x4B/0x4D/0x50, which
             * are the raw PS/2 set-1 codes for the arrows -- the driver has
             * already translated them to 0x01..0x04 by the time a .self sees
             * them. So no arrow ever matched a move, and 0x01 (Up) matched the
             * ESC test and quit the game instead. */
            if (k.ScanCode == SC_ESC) { menu_open = 1; break; }
            if (k.UnicodeChar == 'q' || k.UnicodeChar == 'Q') {
                st_score_save("tetris", score);
                 
                st_exit();
            }
            if (k.UnicodeChar == 'r' || k.UnicodeChar == 'R') { reset(); continue; }
            if (over) continue;

             
            int act = 0;                         
            if      (k.ScanCode == SC_LF || k.UnicodeChar == 'a' || k.UnicodeChar == 'A') act = 1;
            else if (k.ScanCode == SC_RT || k.UnicodeChar == 'd' || k.UnicodeChar == 'D') act = 2;
            else if (k.ScanCode == SC_UP || k.UnicodeChar == 'w' || k.UnicodeChar == 'W') act = 3;
            else if (k.ScanCode == SC_DN || k.UnicodeChar == 's' || k.UnicodeChar == 'S') act = 5;
            else if (k.UnicodeChar == 'x' || k.UnicodeChar == 'X') act = 4;
            else if (k.UnicodeChar == 32)      act = 6;   /* space */

            switch (act) {
            case 1: if (fits(px - 1, py, rot)) px--; break;
            case 2: if (fits(px + 1, py, rot)) px++; break;
            case 3: if (fits(px, py, (rot + 1) & 3)) rot = (rot + 1) & 3; break;
            case 4: if (fits(px, py, (rot + 3) & 3)) rot = (rot + 3) & 3; break;
             
            case 5: if (fits(px, py + 1, rot)) py++; break;
            case 6:
                /* Hard drop. Bounded by the field, not by a `while` that
                 * trusts fits(): if a shape mask were ever wrong, an
                 * unbounded py++ here wedges the machine with no way back,
                 * because a .self runs on the desktop thread. The explicit
                 * row limit makes the loop impossible to run away. */
                for (int guard = 0; guard <= ROWS + HID; guard++) {
                    if (!fits(px, py + 1, rot)) break;
                    py++;
                }
                lock_piece();
                spawn();
                last_drop_ms = SYS->tsc() * 1000 / SYS->tsc_hz();
                 
                break;
            }
        }

        now_ms = SYS->tsc() * 1000 / SYS->tsc_hz();
        if (!over && (int)(now_ms - last_drop_ms) >= drop_ms) {
            last_drop_ms = now_ms;
            if (fits(px, py + 1, rot)) py++;
            else { lock_piece(); spawn(); }
        }

         
        drop_ms = scale(620 - (level - 1) * 45, 1, opt_gravity);
        if (drop_ms < 45) drop_ms = 45;

        draw();
    }
}
