#include "cursor.h"
#include "../lib/gfx/gfx.h"
#include "../lib/theme/theme.h"
#include "../../cpu/pit.h"

void cursor_init(void) { }

void cursor_click(int x, int y) { (void)x; (void)y; }

void cursor_tick(void) { }

int cursor_active(void) { return 0; }

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static UINT32 blend_rgb(UINT32 a, UINT32 b, int t, int d) {
    if (d <= 0) return a;
    if (t < 0) t = 0; if (t > d) t = d;
    int ar=(a>>16)&0xFF, ag=(a>>8)&0xFF, ab=a&0xFF;
    int br=(b>>16)&0xFF, bg=(b>>8)&0xFF, bb=b&0xFF;
    int r = ar + (br-ar)*t/d;
    int g = ag + (bg-ag)*t/d;
    int bl= ab + (bb-ab)*t/d;
    return RGB(r,g,bl);
}

static void draw_arrow(int x, int y, int size, UINT32 fill, UINT32 outline, UINT32 accent, int pulse) {
    (void)accent; (void)pulse;
     
    int h = size * 2;
    int w = (size * 3) / 2;
    if (h < 10) h = 10;
    if (w < 7) w = 7;
    for (int dy = 0; dy < h; dy++) {
        int rw;
        if (dy < (h*2)/3) rw = 1 + (dy * w) / ((h*2)/3);
        else rw = 1 + ((h - dy) * (w/2)) / (h/3);
        for (int dx = 0; dx < rw; dx++) {
            int px = x + dx - (dy > (h*2)/3 ? (rw/3) : 0);
            int py = y + dy;
            gfx_put_pixel(px, py, fill);
            if (dx == 0 || dx == rw-1 || dy == 0 || dy == h-1)
                gfx_put_pixel(px, py, outline);
        }
    }
    /* outline edge */
    for (int dy = 0; dy < h; dy++) {
        int rw;
        if (dy < (h*2)/3) rw = 1 + (dy * w) / ((h*2)/3);
        else rw = 1 + ((h - dy) * (w/2)) / (h/3);
        int ox = x - (dy > (h*2)/3 ? (rw/3) : 0);
        gfx_put_pixel(ox, y + dy, outline);
        gfx_put_pixel(ox + rw - 1, y + dy, outline);
    }
}

static void draw_cross(int x, int y, int size, UINT32 fill, UINT32 outline, UINT32 accent) {
    int r = size > 4 ? size : 4;
    for (int i = -r; i <= r; i++) {
        gfx_put_pixel(x + i, y, fill);
        gfx_put_pixel(x, y + i, fill);
        gfx_put_pixel(x + i, y-1, outline);
        gfx_put_pixel(x + i, y+1, outline);
        gfx_put_pixel(x-1, y + i, outline);
        gfx_put_pixel(x+1, y + i, outline);
    }
    gfx_fill_circle(x, y, 2, accent);
}

static void draw_silverpoint(int x, int y, int size, UINT32 fill, UINT32 outline, UINT32 accent, int sway) {
     
    int h = size * 2 + 8;
    if (h < 16) h = 16;
    int ox = sway / 2;

    /* Tip: sharp silver point */
    gfx_put_pixel(x, y, accent);
    gfx_put_pixel(x + 1, y + 1, fill);
    gfx_put_pixel(x, y + 1, outline);
    gfx_put_pixel(x + 1, y, outline);

    /* Shaft: thin tapered stylus */
    for (int i = 2; i < h; i++) {
        int bx = x + (i / 3) + (i > h / 2 ? ox : 0);
        int by = y + i;
        int w = (i < (h * 2) / 3) ? 1 : 2;
        for (int j = 0; j < w; j++) gfx_put_pixel(bx + j, by, fill);
        gfx_put_pixel(bx - 1, by, outline);
        gfx_put_pixel(bx + w, by, outline);
    }

     
    int spiral_start = h / 4;
    int spiral_end = (h * 3) / 4;
    for (int i = spiral_start; i < spiral_end; i++) {
        int bx = x + (i / 3) + (i > h / 2 ? ox : 0);
        int by = y + i;
         
        int phase = i % 4;
        if (phase == 0) {
            gfx_put_pixel(bx - 2, by, accent);
            gfx_put_pixel(bx - 1, by, blend_rgb(accent, outline, 1, 2));
        } else if (phase == 1) {
            gfx_put_pixel(bx - 1, by, accent);
            gfx_put_pixel(bx + 2, by, accent);
        } else if (phase == 2) {
            gfx_put_pixel(bx + 2, by, accent);
            gfx_put_pixel(bx + 3, by, blend_rgb(accent, outline, 1, 2));
        } else {
             
            gfx_put_pixel(bx, by, blend_rgb(accent, fill, 2, 3));
            if (i < spiral_end - 1) gfx_put_pixel(bx + 1, by, blend_rgb(accent, fill, 1, 2));
        }
    }

    /* Ferrule/end cap */
    int ex = x + ((h - 1) / 3) + (h - 1 > h / 2 ? ox : 0);
    int ey = y + h - 1;
    for (int j = -1; j <= 2; j++) gfx_put_pixel(ex + j, ey, outline);
}

static void draw_hand(int x, int y, int size, UINT32 fill, UINT32 outline, UINT32 accent) {
    (void)accent;
    int s = size > 6 ? size : 6;
     
    /* palm */
    gfx_fill_rounded_rect(x - s/3, y + s, (s*5)/4, s + s/2, 2, fill);
    gfx_draw_rect(x - s/3, y + s, (s*5)/4, s + s/2, outline);
    /* index finger */
    gfx_fill_rect(x, y, s/2, s + 2, fill);
    gfx_draw_rect(x, y, s/2, s + 2, outline);
    /* middle finger */
    gfx_fill_rect(x + s/2, y + s/3, s/2, s, fill);
    gfx_draw_rect(x + s/2, y + s/3, s/2, s, outline);
    /* ring finger */
    gfx_fill_rect(x + s, y + s/2, s/2 - 1, s - 1, fill);
    gfx_draw_rect(x + s, y + s/2, s/2 - 1, s - 1, outline);
    /* thumb */
    gfx_fill_rect(x - s/2, y + s + s/3, s/2, (s*2)/3, fill);
    gfx_draw_rect(x - s/2, y + s + s/3, s/2, (s*2)/3, outline);
}

static void draw_ibeam(int x, int y, int size, UINT32 fill, UINT32 outline, UINT32 accent) {
    (void)fill; (void)accent;
    int h = size * 2 + 4;
    if (h < 12) h = 12;
    int w = size / 2 + 2;
    if (w < 3) w = 3;
    /* I-beam text cursor */
    for (int i = -w; i <= w; i++) {
        gfx_put_pixel(x + i, y, outline);
        gfx_put_pixel(x + i, y + h, outline);
    }
    for (int j = 0; j <= h; j++) {
        gfx_put_pixel(x, y + j, outline);
    }
}

static void cursor_draw_line(int x0, int y0, int x1, int y1, UINT32 col) {
    int dx = x1 - x0; if (dx < 0) dx = -dx;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 - y0; if (dy < 0) dy = -dy;
    dy = -dy;
    int err = dx + dy;
    for (;;) {
        gfx_put_pixel(x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += (y0 < y1 ? 1 : -1); }
    }
}

static void draw_custom_cursor(int x, int y, const Theme *T) {
    for (int i = 0; i < T->cursor_cmd_n && i < CURSOR_CMD_MAX; i++) {
        UINT8 type = T->cursor_cmds[i].type;
        INT16 x1=T->cursor_cmds[i].x1, y1=T->cursor_cmds[i].y1;
        INT16 x2=T->cursor_cmds[i].x2, y2=T->cursor_cmds[i].y2;
        UINT8 cc = T->cursor_cmds[i].color;
        UINT32 col = (cc == 1) ? T->cursor_outline : (cc == 2) ? T->cursor_accent : T->cursor_color;
        switch (type) {
            case 1: if (x2 > 0) gfx_fill_circle(x+x1, y+y1, x2, col); else gfx_put_pixel(x+x1, y+y1, col); break;
            case 2: cursor_draw_line(x+x1, y+y1, x+x2, y+y2, col); break;
            case 3: gfx_draw_rect(x+x1, y+y1, x2, y2, col); break;
            case 4: gfx_fill_rect(x+x1, y+y1, x2, y2, col); break;
            case 5: gfx_draw_circle(x+x1, y+y1, x2, col); break;
            case 6: gfx_fill_circle(x+x1, y+y1, x2, col); break;
            default: break;
        }
    }
}

void cursor_draw(int x, int y) {
    const Theme *T = theme_current();
    if (!T) {
        gfx_fill_circle(x, y, 9, RGB(15,15,20));
        gfx_fill_circle(x, y, 7, RGB(250,250,255));
        return;
    }

    int style = T->cursor_style;
    int base  = T->cursor_size > 0 ? T->cursor_size : 9;
    UINT32 fill = T->cursor_color ? T->cursor_color : RGB(250,250,255);
    UINT32 outline = T->cursor_outline ? T->cursor_outline : RGB(15,15,20);
    UINT32 accent = T->cursor_accent ? T->cursor_accent : T->accent;
    int anim = T->cursor_anim;
    int speed = T->cursor_anim_speed > 0 ? T->cursor_anim_speed : 1000;
    unsigned long long t = pit_ticks();
    int phase = (int)(t % (unsigned long long)speed);
    int half = speed / 2;

    (void)half;

     
    int pulse = 0;
    int glow_r = 0;
    int sway = 0;
    if (anim == 1) { /* pulse/breathe */
        int d = half > 0 ? half : 1;
        int v = phase < half ? phase : (speed - phase);
        pulse = (v * 3) / d; /* 0..3 */
    } else if (anim == 2) { /* spin indicator ring */
        glow_r = 2 + (phase * 3 / speed);
    } else if (anim == 3) { /* glow */
        int d = half > 0 ? half : 1;
        int v = phase < half ? phase : (speed - phase);
        glow_r = 2 + (v * 4) / d;
    } else if (anim == 4) { /* sway */
        int d = half > 0 ? half : 1;
        int v = phase < half ? phase : (speed - phase);
        sway = (v * 3) / d; /* 0..3 */
    }

    if (anim == 3 && glow_r > 0) {
        gfx_draw_circle(x, y, base + glow_r + 2, accent);
        gfx_draw_circle(x, y, base + glow_r, blend_rgb(outline, accent, 1, 2));
    }
    if (anim == 4) {
        /* subtle silver shimmer */
        UINT32 shimmer = blend_rgb(accent, fill, 2, 3);
        gfx_fill_circle(x + 2 + sway, y + base + 4, 1, shimmer);
        gfx_fill_circle(x - 1 - sway / 2, y + base + 6, 1, blend_rgb(shimmer, outline, 1, 3));
    }
    if (anim == 2) {
        /* spinning dots around cursor */
        int rspin = base + 5;
        for (int i = 0; i < 8; i++) {
            int idx = (i + (int)(t / 80)) & 7;
            if ((idx & 1) == 0) continue;
            /* approximate 8 directions */
            int dx = 0, dy = 0;
            switch (i) {
                case 0: dx=0; dy=-rspin; break; case 1: dx=rspin*7/10; dy=-rspin*7/10; break;
                case 2: dx=rspin; dy=0; break; case 3: dx=rspin*7/10; dy=rspin*7/10; break;
                case 4: dx=0; dy=rspin; break; case 5: dx=-rspin*7/10; dy=rspin*7/10; break;
                case 6: dx=-rspin; dy=0; break; default: dx=-rspin*7/10; dy=-rspin*7/10; break;
            }
            gfx_fill_circle(x + dx, y + dy, 2, accent);
        }
    }

    int r = clampi(base + pulse, 4, 24);
    if (style == 1) {
        draw_arrow(x, y, r, fill, outline, accent, pulse);
        return;
    }
    if (style == 2) {
        draw_cross(x, y, r, fill, outline, accent);
        return;
    }
    if (style == 3) {
        draw_silverpoint(x, y, r, fill, outline, accent, sway);
        return;
    }
    if (style == 4) {
        draw_hand(x, y, r, fill, outline, accent);
        return;
    }
    if (style == 5) {
        draw_ibeam(x, y, r, fill, outline, accent);
        return;
    }
    if (style == 6) {
        if (T->cursor_cmd_n > 0) { draw_custom_cursor(x, y, T); return; }
         
    }

     
    gfx_fill_circle(x, y, r, outline);
    if (r > 2) gfx_fill_circle(x, y, r - 2, fill);
    if (r > 4) gfx_draw_circle(x, y, r - 4, blend_rgb(fill, outline, 1, 2));
    gfx_fill_circle(x, y, clampi(r/4, 1, 3), accent);
}
