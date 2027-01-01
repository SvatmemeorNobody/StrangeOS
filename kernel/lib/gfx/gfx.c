#include "gfx.h"
#include "../gop/gop.h"
#include "../font/font.h"
#include "../../kernel.h"

/* ============================================================
 * Three buffers, one active target.
 *
 *   g_hw    -> the real MMIO framebuffer from GOP
 *   g_wall  -> wallpaper cache, the static background
 *   g_work  -> working draw buffer
 *   g_fb    -> alias of g_work, where every primitive writes
 *
 * Frame lifecycle:
 *   gfx_begin()     wall -> work
 *   ... draw ...
 *   gfx_snapshot()  work -> wall     (only when the frame is "static")
 *   gfx_present()   work -> hw
 * ============================================================ */

static UINT32 *g_hw   = 0;
static UINT32 *g_wall = 0;
static UINT32 *g_work = 0;
static UINT32 *g_fb   = 0;

static int g_clip_on = 0;
static int g_clip_x0 = 0, g_clip_y0 = 0, g_clip_x1 = 0, g_clip_y1 = 0;

static int     g_w      = 0;
static int     g_h      = 0;
static UINT32  g_stride = 0;
static UINTN   g_size   = 0;

/* ---- lock ---- */

static volatile int g_locked = 0;

void gfx_lock(void) {
    while (__sync_lock_test_and_set(&g_locked, 1))
        __asm__ __volatile__("pause");
}

void gfx_unlock(void) {
    __sync_lock_release(&g_locked);
}

/* ---- raw copy ---- */

static void buf_copy(UINT32 *dst, const UINT32 *src, UINTN bytes) {
    UINT64 *d = (UINT64 *)dst;
    const UINT64 *s = (const UINT64 *)src;
    UINTN n = bytes / 8;
    while (n--) *d++ = *s++;

    UINT8 *db = (UINT8 *)d;
    const UINT8 *sb = (const UINT8 *)s;
    n = bytes % 8;
    while (n--) *db++ = *sb++;
}

/* ---- init ---- */

void gfx_init(void) {
    g_hw     = gop_framebuffer();
    g_w      = (int)gop_width();
    g_h      = (int)gop_height();
    g_stride = gop_stride();
    g_size   = (UINTN)g_stride * (UINTN)g_h * 4;
    g_fb     = g_work;    
}

 
int gfx_upload(void *src, int w, int h, int stride) {
    if (!src || !g_fb || w <= 0 || h <= 0 || stride < w) return 0;

    /* Copies into the work buffer only. It does NOT present.
     *
     * That is the same contract every other gfx primitive has: draw, then call
     * gfx_present() when you want the frame on the hardware. Presenting here as
     * well meant every upload also pushed the buffer to the screen mid-program,
     * which stomped the console's own frame -- and during the boot autorun the
     * console is what the log is drawn into. The program presenting explicitly
     * also means the negative tests below do not blank the screen as a side
     * effect of being refused. */
    const UINT32 *srow = (const UINT32 *)src;
    int copied = 0;
    for (int y = 0; y < h; y++) {
        if (y >= g_h) break;
        UINT32 *drow = g_fb + (UINTN)y * g_stride;
        const UINT32 *row = srow + (UINTN)y * (UINTN)stride;
        int n = (w < g_w) ? w : g_w;
        for (int x = 0; x < n; x++) drow[x] = row[x];
        copied++;
    }
    return copied;
}

void gfx_set_buffers(void *wall_buf, void *work_buf, UINTN size) {
    g_wall = (UINT32 *)wall_buf;
    g_work = (UINT32 *)work_buf;
    g_fb   = g_work;
    g_size = size;
}

/* ---- target override (windowed SELF surfaces) ---- */
static UINT32 *g_saved_fb=0;
static int     g_saved_w=0, g_saved_h=0;
static UINT32  g_saved_stride=0;
static int     g_target_on=0;

void gfx_target_set(void *fb, int w, int h) {
    if (g_target_on) gfx_target_clear();
    g_saved_fb = g_fb; g_saved_w = g_w; g_saved_h = g_h;
    g_saved_stride = g_stride;
    g_fb = (UINT32*)fb; g_w = w; g_h = h; g_stride = (UINT32)w;
    g_clip_on = 0; /* clip against the new surface bounds */
    g_target_on = 1;
}
void gfx_target_clear(void) {
    if (!g_target_on) return;
    g_fb = g_saved_fb; g_w = g_saved_w; g_h = g_saved_h;
    g_stride = g_saved_stride;
    g_target_on = 0;
}
int gfx_target_active(void) { return g_target_on; }

/* ---- frame ops ---- */

void gfx_begin(void) {
    if (g_wall && g_work) buf_copy(g_work, g_wall, g_size);
}

void gfx_snapshot(void) {
    if (g_wall && g_work) buf_copy(g_wall, g_work, g_size);
}

void gfx_present(void) {
    if (g_hw && g_work) buf_copy(g_hw, g_work, g_size);
}

/* ---- blit ---- */

 
void gfx_blit(const UINT32 *src, int sx, int sy,
            int dx, int dy, int w, int h);

void gfx_scroll_up(int y, int height, int lines) {
    if (!g_work) return;
    if (lines <= 0 || lines >= height) return;
    int w = g_w;
    if (w <= 0 || height <= 0) return;

     
    gfx_blit(g_work, 0, y + lines, 0, y, g_w, height - lines);
}

void gfx_blit(const UINT32 *src, int sx, int sy,
              int dx, int dy, int w, int h) {
    if (!g_fb || !src || w <= 0 || h <= 0) return;

    for (int y = 0; y < h; y++) {
        int ty = dy + y;
        if (ty < 0 || ty >= g_h) continue;

        UINT32 *drow = g_fb + (UINTN)ty * g_stride;
        const UINT32 *srow = src + (UINTN)(sy + y) * (UINTN)w + (UINTN)sx;

        for (int x = 0; x < w; x++) {
            int tx = dx + x;
            if (tx < 0 || tx >= g_w) continue;
            if (g_clip_on && (tx < g_clip_x0 || ty < g_clip_y0 || tx >= g_clip_x1 || ty >= g_clip_y1)) continue;
            drow[tx] = srow[x];
        }
    }
}

/* ---- clip ---- */

void gfx_set_clip(int x, int y, int w, int h) {
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    g_clip_x0 = x0; g_clip_y0 = y0; g_clip_x1 = x1; g_clip_y1 = y1;
    g_clip_on = 1;
}
void gfx_clear_clip(void) { g_clip_on = 0; }
int gfx_clip_enabled(void) { return g_clip_on; }

/* ---- queries ---- */

int gfx_width(void)  { return g_w; }
int gfx_height(void) { return g_h; }

/* ---- primitives ---- */

void gfx_put_pixel(int x, int y, UINT32 c) {
    if (!g_fb || x < 0 || y < 0 || x >= g_w || y >= g_h) return;
    if (g_clip_on && (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)) return;
    g_fb[(UINTN)y * g_stride + (UINTN)x] = c;
}

UINT32 gfx_get_pixel(int x, int y) {
    if (!g_fb || x < 0 || y < 0 || x >= g_w || y >= g_h) return 0;
    if (g_clip_on && (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)) return 0;
    return g_fb[(UINTN)y * g_stride + (UINTN)x];
}

void gfx_blend_pixel(int x, int y, UINT32 c, int a) {
    if (!g_fb || x < 0 || y < 0 || x >= g_w || y >= g_h || a <= 0) return;
    if (g_clip_on && (x < g_clip_x0 || y < g_clip_y0 || x >= g_clip_x1 || y >= g_clip_y1)) return;
    if (a >= 255) { gfx_put_pixel(x, y, c); return; }

    UINT32 base = g_fb[(UINTN)y * g_stride + (UINTN)x];
    UINT8 br = (base >> 16) & 0xFF;
    UINT8 bg = (base >>  8) & 0xFF;
    UINT8 bb =  base        & 0xFF;
    UINT8 cr = (c >> 16) & 0xFF;
    UINT8 cg = (c >>  8) & 0xFF;
    UINT8 cb =  c        & 0xFF;

    UINT8 nr = (UINT8)(br + ((cr - br) * a) / 255);
    UINT8 ng = (UINT8)(bg + ((cg - bg) * a) / 255);
    UINT8 nb = (UINT8)(bb + ((cb - bb) * a) / 255);

    g_fb[(UINTN)y * g_stride + (UINTN)x] = RGB(nr, ng, nb);
}

void gfx_fill_screen(UINT32 c) { gfx_fill_rect(0, 0, g_w, g_h, c); }

void gfx_fill_rect(int x, int y, int w, int h, UINT32 c) {
    if (!g_fb || w <= 0 || h <= 0) return;

    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > g_h) y1 = g_h;
    if (g_clip_on) {
        if (x0 < g_clip_x0) x0 = g_clip_x0;
        if (y0 < g_clip_y0) y0 = g_clip_y0;
        if (x1 > g_clip_x1) x1 = g_clip_x1;
        if (y1 > g_clip_y1) y1 = g_clip_y1;
    }

    for (int yy = y0; yy < y1; yy++) {
        UINT32 *row = g_fb + (UINTN)yy * g_stride;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void gfx_draw_rect(int x, int y, int w, int h, UINT32 c) {
    gfx_fill_rect(x,       y,       w, 1, c);
    gfx_fill_rect(x,       y + h-1, w, 1, c);
    gfx_fill_rect(x,       y,       1, h, c);
    gfx_fill_rect(x + w-1, y,       1, h, c);
}

void gfx_fill_circle(int cx, int cy, int r, UINT32 c) {
    if (r <= 0) return;
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx*dx + dy*dy <= r2)
                gfx_put_pixel(cx + dx, cy + dy, c);
}

void gfx_draw_circle(int cx, int cy, int r, UINT32 c) {
    if (r <= 0) return;
    int ro2 = r * r;
    int ri  = r - 2; if (ri < 0) ri = 0;
    int ri2 = ri * ri;
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx*dx + dy*dy;
            if (d2 <= ro2 && d2 >= ri2)
                gfx_put_pixel(cx + dx, cy + dy, c);
        }
}

void gfx_fill_ellipse(int cx, int cy, int rx, int ry, UINT32 c) {
    if (rx <= 0 || ry <= 0) return;
    long long rxx = (long long)rx * rx;
    long long ryy = (long long)ry * ry;
    long long rr  = rxx * ryy;
    for (int y = -ry; y <= ry; y++) {
        long long yy = (long long)y * y;
        for (int x = -rx; x <= rx; x++) {
            long long xx = (long long)x * x;
            if (xx * ryy + yy * rxx <= rr)
                gfx_put_pixel(cx + x, cy + y, c);
        }
    }
}

void gfx_fill_ellipse_blend(int cx, int cy, int rx, int ry, UINT32 c, int a) {
    if (rx <= 0 || ry <= 0) return;
    long long rxx = (long long)rx * rx;
    long long ryy = (long long)ry * ry;
    long long rr  = rxx * ryy;
    for (int y = -ry; y <= ry; y++) {
        long long yy = (long long)y * y;
        for (int x = -rx; x <= rx; x++) {
            long long xx = (long long)x * x;
            if (xx * ryy + yy * rxx <= rr)
                gfx_blend_pixel(cx + x, cy + y, c, a);
        }
    }
}

void gfx_fill_rounded_rect(int x, int y, int w, int h, int r, UINT32 c) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { gfx_fill_rect(x, y, w, h, c); return; }
    if (r*2 > w) r = w/2;
    if (r*2 > h) r = h/2;

    gfx_fill_rect(x + r,     y,         w - 2*r, h,       c);
    gfx_fill_rect(x,         y + r,     r,       h - 2*r, c);
    gfx_fill_rect(x + w - r, y + r,     r,       h - 2*r, c);

    gfx_fill_circle(x + r,         y + r,         r, c);
    gfx_fill_circle(x + w - r - 1, y + r,         r, c);
    gfx_fill_circle(x + r,         y + h - r - 1, r, c);
    gfx_fill_circle(x + w - r - 1, y + h - r - 1, r, c);
}

/* ---- regions ---- */

void gfx_blend_region(int x, int y, int w, int h,
                     const UINT32 *behind, int alpha) {
    if (!g_fb || !behind) return;
    if (alpha < 0) alpha = 0;
    if (alpha > 256) alpha = 256;
    if (alpha == 256) return;               
    if (alpha == 0) { gfx_fill_rect(x, y, w, h, 0); return; }

     
    int ia = 256 - alpha;
    for (int yy = 0; yy < h; yy++) {
        int sy = y + yy;
        if (sy < 0 || sy >= g_h) continue;
        UINT32 *row = &g_fb[(UINTN)sy * g_stride];
        const UINT32 *brow = behind + (UINTN)yy * w;
        for (int xx = 0; xx < w; xx++) {
            int sx = x + xx;
            if (sx < 0 || sx >= g_w) continue;
            UINT32 f = row[sx], b = brow[xx];
            int fr = (int)((f >> 16) & 0xFF), fg = (int)((f >> 8) & 0xFF),
                fb = (int)(f & 0xFF);
            int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF),
                bb = (int)(b & 0xFF);
            row[sx] = (UINT32)((((fr * alpha + br * ia) >> 8) & 0xFF) << 16
                             | ((((fg * alpha + bg * ia) >> 8) & 0xFF) << 8)
                             |  ((((fb * alpha + bb * ia) >> 8) & 0xFF)));
        }
    }
}

void gfx_save_region(int x, int y, int w, int h, UINT32 *buf) {
    if (!g_fb || !buf) return;
    for (int yy = 0; yy < h; yy++)
        for (int xx = 0; xx < w; xx++) {
            int sx = x + xx, sy = y + yy;
            UINT32 v = 0;
            if (sx >= 0 && sy >= 0 && sx < g_w && sy < g_h)
                v = g_fb[(UINTN)sy * g_stride + (UINTN)sx];
            buf[yy * w + xx] = v;
        }
}

void gfx_restore_region(int x, int y, int w, int h, const UINT32 *buf) {
    if (!g_fb || !buf) return;
    for (int yy = 0; yy < h; yy++)
        for (int xx = 0; xx < w; xx++) {
            int dx = x + xx, dy = y + yy;
            if (dx >= 0 && dy >= 0 && dx < g_w && dy < g_h)
                g_fb[(UINTN)dy * g_stride + (UINTN)dx] = buf[yy * w + xx];
        }
}

/* ---- text ---- */

void gfx_draw_char_scaled(char ch, int x, int y, int scale, UINT32 color) {
    if (scale <= 0) scale = 1;
    const UINT8 *g = font8x8_get(ch);
    for (int row = 0; row < FONT_H; row++) {
        UINT8 bits = g[row];
        for (int col = 0; col < FONT_W; col++) {
            if (bits & (1 << col)) {
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++)
                        gfx_put_pixel(x + col*scale + sx,
                                      y + row*scale + sy, color);
            }
        }
    }
}

void gfx_draw_char(char c, int x, int y, UINT32 color) {
    gfx_draw_char_scaled(c, x, y, 1, color);
}

void gfx_draw_string_scaled(const char *s, int x, int y, int scale, UINT32 color) {
    int cx = x;
    while (*s) {
        gfx_draw_char_scaled(*s, cx, y, scale, color);
        cx += FONT_ADV * scale;
        s++;
    }
}

void gfx_draw_string(const char *s, int x, int y, UINT32 color) {
    gfx_draw_string_scaled(s, x, y, 1, color);
}

int gfx_string_width(const char *s, int scale) {
    int n = 0;
    while (*s++) n++;
    return n * FONT_ADV * scale;
}
