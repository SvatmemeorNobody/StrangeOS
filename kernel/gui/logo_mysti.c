 

#include "logo_mysti.h"

 
#define C_BG      8,   5,  16      /* near-black violet          */
#define C_DISC    26, 18,  46      /* inner disc                 */
#define C_RING    110,100,255      /* ensō ring                  */
#define C_FLAME_O 88, 52, 200      /* outer flame                */
#define C_FLAME_I 190,130,255      /* inner flame                */
#define C_GLYPH   215,200,255      /* the M                      */
#define C_SPARK   150,130,250      /* sparkles                   */

#define LW 64
#define LH 64

static void px(MystiU32 *fb, int x, int y, int r, int g, int b) {
    if (x < 0 || y < 0 || x >= LW || y >= LH) return;
    fb[y * LW + x] = (MystiU32)(0xFF000000u | ((MystiU32)b << 16) | ((MystiU32)g << 8) | (MystiU32)r);
}

static void rect(MystiU32 *fb, int x0, int y0, int w, int h, int r, int g, int b) {
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++) px(fb, x, y, r, g, b);
}

static void ellipse(MystiU32 *fb, int cx, int cy, int rx, int ry,
                    int r, int g, int b) {
    int x0 = cx - rx, x1 = cx + rx;
    int y0 = cy - ry, y1 = cy + ry;
    if (x1 < 0 || y1 < 0 || x0 >= LW || y0 >= LH) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= LW) x1 = LW - 1;
    if (y1 >= LH) y1 = LH - 1;
    MystiU32 rx2 = (MystiU32)rx * (MystiU32)rx;
    MystiU32 ry2 = (MystiU32)ry * (MystiU32)ry;
    MystiU32 den = rx2 * ry2;
    if (den == 0) return;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            MystiU32 dx = (MystiU32)(x - cx);
            MystiU32 dy = (MystiU32)(y - cy);
             
            if (dx * dx * ry2 + dy * dy * rx2 <= den) px(fb, x, y, r, g, b);
        }
}

 
static int iatan2(int dy, int dx) {
    if (dx == 0 && dy == 0) return 0;
    int neg = 0;
    if (dx < 0) { dx = -dx; dy = -dy; neg = 1; }
     
    int a;
    if (dy >= 0) {
        if (dx >= dy) a = (1000 * dy) / (dx + dy);            /* 0 .. pi/4 */
        else          a = 785 - (1000 * dx) / (dy + dx);     /* pi/4 .. pi/2 */
    } else {
        if (dx >= -dy) a = -((-1000 * dy) / (dx - dy));
        else           a = -785 + (1000 * dx) / (-dy + dx);
    }
    return neg ? (a >= 0 ? a - 3142 : a + 3142) : a;
}

 
static void arc(MystiU32 *fb, int cx, int cy, int r, int t,
                int gapCenter, int gapHalf, int cr, int cg, int cb) {
    int ri = r - t;
    if (ri < 0) ri = 0;
    int x0 = cx - r, x1 = cx + r;
    int y0 = cy - r, y1 = cy + r;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx, dy = y - cy;
            int d2 = dx * dx + dy * dy;
            if (d2 > r * r || d2 < ri * ri) continue;
            int diff = iatan2(dy, dx) - gapCenter;
            while (diff >  3142) diff -= 6284;
            while (diff < -3142) diff += 6284;
            if (diff < 0) diff = -diff;
            if (diff < gapHalf) continue;
            px(fb, x, y, cr, cg, cb);
        }
}

static int isqrt(int v) {
    if (v <= 0) return 0;
    int x = v, y = (x + 1) >> 1;
    while (y < x) { x = y; y = (x + v / x) >> 1; }
    return x;
}

 
static void stroke(MystiU32 *fb, const int path[][2], int n,
                   int r0, int r1, int cr, int cg, int cb) {
    int seg[32];
    int total = 0;
    for (int i = 0; i < n - 1; i++) {
        int dx = path[i+1][0] - path[i][0];
        int dy = path[i+1][1] - path[i][1];
        seg[i] = isqrt(dx * dx + dy * dy);
        total += seg[i];
    }
    int walked = 0;
    for (int i = 0; i < n - 1; i++) {
        int x0 = path[i][0], y0 = path[i][1];
        int x1 = path[i+1][0], y1 = path[i+1][1];
        int steps = seg[i] * 3;
        if (steps < 2) steps = 2;
        for (int s = 0; s <= steps; s++) {
            int u = s * 1000 / steps;
            int x = x0 + ((x1 - x0) * u) / 1000;
            int y = y0 + ((y1 - y0) * u) / 1000;
            int prog = (total > 0) ? (walked + (seg[i] * u) / 1000) * 1000 / total : 0;
            int r = r0 + ((r1 - r0) * prog) / 1000;
            if (r >= 1) ellipse(fb, x, y, r, r, cr, cg, cb);
        }
        walked += seg[i];
    }
}

static void sparkle(MystiU32 *fb, int cx, int cy, int r,
                    int cr, int cg, int cb) {
    ellipse(fb, cx, cy, (r * 20) / 100, r, cr, cg, cb);
    ellipse(fb, cx, cy, r, (r * 20) / 100, cr, cg, cb);
}

static void bitmap(MystiU32 *fb, const char *rows[], int n, int ox, int oy,
                   int cr, int cg, int cb) {
    for (int y = 0; y < n; y++)
        for (int x = 0; rows[y][x]; x++)
            if (rows[y][x] == '#') px(fb, ox + x, oy + y, cr, cg, cb);
}

 

static const char *GLYPH_M[14] = {
    "##...........##",
    "###.........###",
    "####.......####",
    "##..#.....#..##",
    "##...#...#...##",
    "##....#.#....##",
    "##.....#.....##",
    "##.....#.....##",
    "##...........##",
    "##...........##",
    "##...........##",
    "##...........##",
    "##...........##",
    "##...........##"
};

static const int FLAME_OUTER[][2] = {
    {14,44},{17,50},{23,55},{31,57},{40,56},{48,52},
    {55,46},{59,38},{60,29},{57,20},{52,13},{47,8},{44,5}
};
static const int FLAME_INNER[][2] = {
    {18,45},{21,50},{27,53},{34,54},{41,53},{48,49},
    {53,44},{56,37},{57,29},{54,21},{50,15}
};

 
void logo_mysti_draw(MystiU32 *fb) {
    if (!fb) return;
    int cx = 31, cy = 31;

    rect(fb, 0, 0, LW, LH, C_BG);
    ellipse(fb, cx, cy, 22, 22, C_DISC);
    arc(fb, cx, cy, 26, 2, -1100, 450, C_RING);
    stroke(fb, FLAME_OUTER, 13, 3, 0, C_FLAME_O);
    stroke(fb, FLAME_INNER, 11, 2, 0, C_FLAME_I);
    sparkle(fb, 12, 12, 4, C_SPARK);
    sparkle(fb, 12, 50, 2, C_SPARK);
    bitmap(fb, GLYPH_M, 14, 24, 25, C_GLYPH);
}
