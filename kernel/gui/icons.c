#include "icons.h"
#include "logo_mysti.h"
#include "../lib/gfx/gfx.h"

static void icon_pc(int cx, int cy, int s, UINT32 fg) {
    int mw = s, mh = (s * 3) / 4;
    gfx_fill_rounded_rect(cx - mw/2, cy - mh/2 - 4, mw, mh, 3, fg);
    gfx_fill_rect(cx - mw/2 + 3, cy - mh/2 - 1, mw - 6, mh - 6, RGB(255,255,255));
    gfx_fill_rect(cx - 3, cy + mh/2 - 4, 6, 6, fg);
    gfx_fill_rect(cx - mw/3, cy + mh/2 + 2, (mw*2)/3, 3, fg);
}

static void icon_recycle(int cx, int cy, int s, UINT32 fg) {
    gfx_fill_rounded_rect(cx - s/2, cy - s/2, s, 6, 2, fg);
    gfx_fill_rect(cx - 3, cy - s/2 - 4, 6, 4, fg);
    int topw = s - 4, botw = s - 12, h = s - 8;
    for (int i = 0; i < h; i++) {
        int w = topw + ((botw - topw) * i) / (h ? h : 1);
        gfx_fill_rect(cx - w/2, cy - s/2 + 8 + i, w, 1, fg);
    }
    gfx_fill_rect(cx - 6, cy - s/2 + 12, 2, h - 8, RGB(255,255,255));
    gfx_fill_rect(cx - 1, cy - s/2 + 12, 2, h - 8, RGB(255,255,255));
    gfx_fill_rect(cx + 4, cy - s/2 + 12, 2, h - 8, RGB(255,255,255));
}

static void icon_edge(int cx, int cy, int s, UINT32 bg) {
    gfx_fill_circle(cx, cy, s/2, bg);
    gfx_fill_circle(cx - s/8, cy - s/12, s/3, RGB(255,255,255));
    gfx_fill_circle(cx + s/10, cy + s/10, s/3, bg);
}

static void icon_folder(int cx, int cy, int s, UINT32 fg) {
    int w = s, h = (s*3)/4;
    int x = cx - w/2, y = cy - h/2;
    gfx_fill_rounded_rect(x, y - 4, w/2, 8, 2, fg);
    gfx_fill_rounded_rect(x, y, w, h, 4, fg);
    gfx_fill_rounded_rect(x + 3, y + 3, w - 6, h - 6, 3, RGB(255,255,255));
}

static void icon_search(int cx, int cy, int s, UINT32 fg) {
    int r = (s / 2) - 3;
    if (r < 3) r = 3;
    gfx_draw_circle(cx - 2, cy - 2, r, fg);
    gfx_draw_circle(cx - 2, cy - 2, r - 1, fg);

    int hx = cx + r - 3;
    int hy = cy + r - 3;
    for (int i = 0; i < 6; i++) {
        gfx_fill_rect(hx + i, hy + i, 3, 3, fg);
    }
}

static void icon_settings(int cx, int cy, int s, UINT32 fg) {
    int r = s / 2;
    if (r < 6) r = 6;

    static const int dx[12] = {  1, 1, 0,-1,-1,-1,-1,-1, 0, 1, 1, 1 };
    static const int dy[12] = { -1, 0, 1, 1, 1, 0,-1,-1,-1,-1, 0, 1 };

    for (int i = 0; i < 12; i++) {
        int tx = cx + dx[i] * (r - 1);
        int ty = cy + dy[i] * (r - 1);
        gfx_fill_rect(tx - 1, ty - 1, 3, 3, fg);
    }
    gfx_draw_circle(cx, cy, r - 3, fg);
    gfx_draw_circle(cx, cy, r - 4, fg);
    gfx_fill_circle(cx, cy, 2, RGB(255,255,255));
}

static void icon_view(int cx, int cy, int s, UINT32 fg) {
    int h = (s*2)/3, w = (s*3)/4;
    gfx_fill_rounded_rect(cx - w/2 - 3, cy - h/2 + 2, w, h, 3, fg);
    gfx_fill_rounded_rect(cx - w/2 + 3, cy - h/2 - 2, w, h, 3, fg);
    gfx_fill_rounded_rect(cx - w/2 + 5, cy - h/2, w - 4, h - 4, 2, RGB(255,255,255));
}

static void icon_store(int cx, int cy, int s, UINT32 fg) {
    int w = (s*3)/4, h = (s*4)/5;
    int x = cx - w/2, y = cy - h/2 + 2;
    gfx_fill_rounded_rect(x, y, w, h, 3, fg);
    gfx_fill_circle(cx, y + 2, w/4, RGB(255,255,255));
    gfx_fill_circle(cx, y + 2, w/4 - 2, fg);
}

 
static void icon_shell(int cx, int cy, int s, UINT32 fg) {
    (void)fg;
    int w = s + s / 4;
    int h = (w * 3) / 4;
    int x = cx - w / 2;
    int y = cy - h / 2;

     
    gfx_fill_rounded_rect(x, y, w, h, 4, RGB(20, 22, 28));

    /* Title bar strip */
    gfx_fill_rect(x + 1, y + 1, w - 2, 6, RGB(45, 48, 56));

    /* Traffic-light dots */
    gfx_fill_circle(x + 5,  y + 4, 1, RGB(232, 100, 100));
    gfx_fill_circle(x + 9,  y + 4, 1, RGB(232, 200,  90));
    gfx_fill_circle(x + 13, y + 4, 1, RGB( 90, 200, 110));

    /* Screen area */
    gfx_fill_rect(x + 2, y + 8, w - 4, h - 10, RGB(10, 12, 16));

    /* Green chevron > */
    int px = x + 5;
    int py = y + 11;
    int ph = 6;
    for (int i = 0; i < ph; i++) {
        gfx_fill_rect(px + i, py + i, 1, 1, RGB(120, 220, 120));
        gfx_fill_rect(px + i, py + ph + (ph - i) - 1, 1, 1, RGB(120, 220, 120));
    }

    /* Cursor block */
    gfx_fill_rect(px + ph + 3, py + ph - 1, 4, 2, RGB(120, 220, 120));

    /* Faint text lines */
    gfx_fill_rect(x + 5, y + h - 6, w - 12, 1, RGB(60, 130, 90));
    gfx_fill_rect(x + 5, y + h - 4, w - 16, 1, RGB(60, 130, 90));
}

static void icon_sun(int cx, int cy, int r, UINT32 fg) {
    gfx_fill_circle(cx, cy, r, fg);
    static const int dx[8] = { 1, 1, 0,-1,-1,-1, 0, 1 };
    static const int dy[8] = { 0, 1, 1, 1, 0,-1,-1,-1 };
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 4; j++)
            gfx_fill_rect(cx + dx[i]*(r+2+j) - 1, cy + dy[i]*(r+2+j) - 1, 2, 2, fg);
}

static void icon_volume(int cx, int cy, int s, UINT32 fg) {
    int w = s/3, h = s/2;
    gfx_fill_rect(cx - s/2, cy - h/2, w, h, fg);
    for (int i = 0; i < h; i++) {
        int ww = (h - i);
        gfx_fill_rect(cx - s/2 + w, cy - h/2 + i, ww/2 + 1, 1, fg);
    }
    for (int i = 0; i < 4; i++) {
        gfx_put_pixel(cx + 2 + i, cy - i, fg);
        gfx_put_pixel(cx + 2 + i, cy + i, fg);
        gfx_put_pixel(cx + 2 + i, cy - i - 1, fg);
        gfx_put_pixel(cx + 2 + i, cy + i + 1, fg);
    }
}

static void icon_battery(int cx, int cy, int s, UINT32 fg) {
    int w = (s*5)/6, h = s/3;
    int x = cx - w/2, y = cy - h/2;
    gfx_fill_rounded_rect(x, y, w, h, 2, fg);
     
    gfx_fill_rect(x + w - 2, y + (h - h/2)/2, 2, h/2, fg);
    gfx_fill_rect(x + 2, y + 2, (w - 4) * 3 / 4, h - 4, RGB(80, 200, 100));
}

static void icon_power(int cx, int cy, int s, UINT32 fg) {
    gfx_draw_circle(cx, cy, s/2, fg);
    gfx_fill_rect(cx - 1, cy - s/2 - 2, 3, s/2 + 2, fg);
    gfx_fill_rect(cx - 2, cy - s/2 + 1, 5, 3, fg);
}

static void icon_doc(int cx, int cy, int s, UINT32 fg) {
    int w = s, h = (s*5)/4;
    int x = cx - w/2, y = cy - h/2;
    gfx_fill_rounded_rect(x, y, w, h, 3, fg);
    gfx_fill_rect(x + 3, y + 6,  w - 6, 1, RGB(255,255,255));
    gfx_fill_rect(x + 3, y + 10, w - 6, 1, RGB(255,255,255));
    gfx_fill_rect(x + 3, y + 14, w - 6, 1, RGB(255,255,255));
    gfx_fill_rect(x + 3, y + 18, w - 6, 1, RGB(255,255,255));
}

static void icon_circle(int cx, int cy, int s, UINT32 fg) {
    gfx_fill_circle(cx, cy, s/2, fg);
}

static UINT32 g_mysti_bmp[LOGO_MYSTI_W * LOGO_MYSTI_H];
static int    g_mysti_ready;

static void icon_mysti(int cx, int cy, int s, UINT32 accent) {
    (void)accent;
    if (!g_mysti_ready) {
        logo_mysti_draw(g_mysti_bmp);
        g_mysti_ready = 1;
    }
    int r = s / 2;
    gfx_fill_circle(cx, cy, r, RGB(24, 18, 40));
    for (int y = 0; y < LOGO_MYSTI_H; y++) {
        for (int x = 0; x < LOGO_MYSTI_W; x++) {
             
            int dx = cx - r + (x * s) / LOGO_MYSTI_W;
            int dy = cy - r + (y * s) / LOGO_MYSTI_H;
            UINT32 c = g_mysti_bmp[y * LOGO_MYSTI_W + x];
            if ((c & 0xFFFFFF) == 0) continue;      /* transparent */
            gfx_fill_rect(dx, dy, 1, 1, c);
        }
    }
}

void icon_draw(IconKind kind, int cx, int cy, int s, UINT32 color, UINT32 accent) {
    switch (kind) {
        case ICON_PC:       icon_pc(cx, cy, s, color); break;
        case ICON_RECYCLE:  icon_recycle(cx, cy, s, color); break;
        case ICON_EDGE:     icon_edge(cx, cy, s, accent); break;
        case ICON_FOLDER:   icon_folder(cx, cy, s, accent); break;
        case ICON_SEARCH:   icon_search(cx, cy, s, color); break;
        case ICON_SETTINGS: icon_settings(cx, cy, s, color); break;
        case ICON_VIEW:     icon_view(cx, cy, s, color); break;
        case ICON_STORE:    icon_store(cx, cy, s, accent); break;
        case ICON_SHELL:    icon_shell(cx, cy, s, color); break;
        case ICON_SUN:      icon_sun(cx, cy, s/2, RGB(255, 190, 40)); break;
        case ICON_VOLUME:   icon_volume(cx, cy, s, color); break;
        case ICON_BATTERY:  icon_battery(cx, cy, s, color); break;
        case ICON_MYSTI:    icon_mysti(cx, cy, s, color); break;
        case ICON_POWER:    icon_power(cx, cy, s, color); break;
        case ICON_DOC:      icon_doc(cx, cy, s, color); break;
        case ICON_CIRCLE:   icon_circle(cx, cy, s, color); break;
    }
}
