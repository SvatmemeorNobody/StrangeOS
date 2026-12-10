#include "wm.h"
#include "../../hw/kbd.h"
#include "../kernel.h"
#include "../lib/gfx/gfx.h"
#include "../lib/theme/theme.h"
#include "../lib/theme/theme_sth.h"
#include "../lib/console/fbcon.h"

extern void *kzalloc(UINTN);

#define WM_MAX 16

 
#define BTN_CLOSE_X   24
#define BTN_MINIM_X   58
#define BTN_MAXIM_X   92
#define BTN_CLOSE_R   16
#define BTN_MINIM_R   14
#define BTN_MAXIM_R   14

 
static int win_ttl(Window *w) {
    const Theme *T = theme_current();
    const SthTheme *st = (const SthTheme *)T->sth;
    if (!st || !w || !w->app) return T->titlebar_height;
    int ri = sth_find_rule(st, w->app->name);
    if (ri < 0) return T->titlebar_height;
    return sth_rule_int(st, ri, "title_height", T->titlebar_height);
}

 
static UINT32 wm_blend(UINT32 base, UINT32 fg, int a) {
    int br = (base >> 16) & 0xFF, bg = (base >> 8) & 0xFF, bb = base & 0xFF;
    int fr = (fg  >> 16) & 0xFF, fgn = (fg  >> 8) & 0xFF, fb = fg  & 0xFF;
    int r = br + ((fr - br) * a) / 255;
    int g = bg + ((fgn - bg) * a) / 255;
    int b = bb + ((fb - bb) * a) / 255;
    return RGB(r, g, b);
}

static Window *g_stack[WM_MAX];
static int     g_n = 0;

static Window *g_drag_win = 0;
static int     g_drag_off_x = 0, g_drag_off_y = 0;
static int     g_drag_active = 0;

 
 
#define WM_GRIP 16
#define WM_MIN_W 220
#define WM_MIN_H 120

static Window *g_resize_win = 0;
static int     g_resize_px = 0, g_resize_py = 0;
static int     g_resize_ow = 0, g_resize_oh = 0;
static int     g_resize_active = 0;

static int on_resize_grip(Window *w, int x, int y) {
    return x >= w->x + w->w - WM_GRIP && x < w->x + w->w &&
           y >= w->y + w->h - WM_GRIP && y < w->y + w->h;
}

static Rect client_rect(Window *w) {
    int ttl = win_ttl(w);
    Rect r = {0, 0, 0, 0, 0};
    r.x = w->x + 1;
    r.y = w->y + ttl + 1;
    r.w = w->w - 2;
    r.h = w->h - ttl - 2;
    return r;
}
void wm_init(void) {
    for (int i = 0; i < WM_MAX; i++) g_stack[i] = 0;
    g_n = 0;
    g_drag_win = 0;
    g_drag_active = 0;
    g_resize_win = 0;
    g_resize_active = 0;
}

int wm_count(void) { return g_n; }

Window *wm_at(int idx) {
    return (idx >= 0 && idx < g_n) ? g_stack[idx] : 0;
}

Window *wm_focused(void) {
    for (int i = g_n - 1; i >= 0; i--)
        if (!g_stack[i]->minimized) return g_stack[i];
    return 0;
}

static int index_of(Window *w) {
    for (int i = 0; i < g_n; i++) if (g_stack[i] == w) return i;
    return -1;
}

void wm_bring_to_front(Window *w) {
    int idx = index_of(w);
    if (idx < 0) return;
    w->minimized = 0;
    if (idx == g_n - 1) {
        for (int i = 0; i < g_n; i++)
            g_stack[i]->focused = (i == g_n - 1);
        return;
    }
    for (int i = idx; i < g_n - 1; i++) g_stack[i] = g_stack[i + 1];
    g_stack[g_n - 1] = w;
    for (int i = 0; i < g_n; i++)
        g_stack[i]->focused = (i == g_n - 1);
}

Window *wm_create(const App *app) {
    if (g_n >= WM_MAX || !app) return 0;
    Window *w = (Window *)kzalloc(sizeof(Window));
    if (!w) return 0;

     
    w->w = (app->default_w > 0) ? app->default_w : gfx_width() * 3 / 4;
    w->h = (app->default_h > 0) ? app->default_h : gfx_height() * 3 / 4;
    if (!app->default_w && w->w > 1000) w->w = 1000;
    if (!app->default_h && w->h > 700)  w->h = 700;
    if (w->w > gfx_width()  - 40) w->w = gfx_width()  - 40;
    if (w->h > gfx_height() - 80) w->h = gfx_height() - 80;
    if (w->w < 240) w->w = 240;
    if (w->h < 160) w->h = 160;

    int cascade = (g_n % 6) * 24;
    w->x = (gfx_width()  - w->w) / 2 + cascade - 60;
    w->y = (gfx_height() - w->h) / 2 - 10 + cascade - 60;
    if (w->x < 0) w->x = 0;
    if (w->y < 0) w->y = 0;

    w->app = app;
    w->state = kzalloc(8192);   /* MystiState + future apps need more than 4 KB */
    w->focused = 1;
    w->minimized = 0;
    w->title[0] = 0;

    if (app->open) app->open(w);

    if (g_n > 0) g_stack[g_n - 1]->focused = 0;
    g_stack[g_n++] = w;
    return w;
}

void wm_close(Window *w) {
    int idx = index_of(w);
    if (idx < 0) return;

    if (w->app && w->app->close) w->app->close(w);
    if (g_drag_win == w) { g_drag_win = 0; g_drag_active = 0; }
    if (g_resize_win == w) { g_resize_win = 0; g_resize_active = 0; }

    for (int i = idx; i < g_n - 1; i++) g_stack[i] = g_stack[i + 1];
    g_n--;
    if (g_n >= 0 && g_n < WM_MAX) g_stack[g_n] = 0;

    for (int i = 0; i < g_n; i++) g_stack[i]->focused = 0;
    Window *top = wm_focused();
    if (top) top->focused = 1;
}

void wm_close_all(void) { while (g_n > 0) wm_close(g_stack[g_n - 1]); }

void wm_minimize(Window *w) {
    if (!w || w->minimized) return;
    w->minimized = 1;
    w->focused = 0;
    if (g_drag_win == w) { g_drag_win = 0; g_drag_active = 0; }
    if (g_resize_win == w) { g_resize_win = 0; g_resize_active = 0; }
    Window *top = wm_focused();
    if (top) top->focused = 1;
}

void wm_restore(Window *w) {
    if (!w) return;
    wm_bring_to_front(w);
}

static int pt_in(Window *w, int x, int y) {
    return x >= w->x && x < w->x + w->w &&
           y >= w->y && y < w->y + w->h;
}

Window *wm_top_at(int x, int y) {
    for (int i = g_n - 1; i >= 0; i--) {
        if (g_stack[i]->minimized) continue;
        if (pt_in(g_stack[i], x, y)) return g_stack[i];
    }
    return 0;
}

static int on_titlebar(Window *w, int x, int y) {
    int ttl = win_ttl(w);
    return y >= w->y && y < w->y + ttl &&
           x >= w->x && x < w->x + w->w;
}

static int on_button(Window *w, int x, int y, int offset, int radius) {
    int ttl = win_ttl(w);
    int bx = w->x + w->w - offset;
    int by = w->y + ttl / 2;
    int dx = x - bx, dy = y - by;
    return (dx*dx + dy*dy) <= radius * radius;
}

static void draw_one(Window *win) {
    const Theme *T = theme_current();
    int r = T->corner_radius;
    int ttl = win_ttl(win);
    int bs = T->border_size;
    UINT32 col_bg = T->win_bg, col_title = T->win_title_bg;
    UINT32 col_ttext = T->win_title_text, col_border = T->win_border;
    extern const App app_x11win;
    int is_x11 = (win->app == &app_x11win);
    if (is_x11) {
        col_title = win->focused ? RGB(20, 90, 95) : RGB(18, 55, 60);
        col_ttext = RGB(220, 255, 250);
        col_border = RGB(40, 160, 150);
    }

     
    const SthTheme *st = (const SthTheme *)T->sth;
    int ri = st ? sth_find_rule(st, win->app->name) : -1;
    if (ri >= 0) {
        r  = sth_rule_int(st, ri, "rounding", r);
        ttl = sth_rule_int(st, ri, "title_height", ttl);
        bs  = sth_rule_int(st, ri, "border_size", bs);
        sth_rule_colour(st, ri, "col.bg",         &col_bg);
        sth_rule_colour(st, ri, "col.title_bg",   &col_title);
        sth_rule_colour(st, ri, "col.title_text", &col_ttext);
        sth_rule_colour(st, ri, "col.border",     &col_border);
    }

     
    if (T->shadow_on) {
        gfx_fill_rounded_rect(win->x + T->shadow_x, win->y + T->shadow_y,
                              win->w, win->h, r, T->shadow_col);
    } else {
        UINT32 shadow = win->focused ? RGB(8, 12, 20) : RGB(30, 40, 55);
        for (int i = 4; i >= 1; i--) {
            gfx_fill_rounded_rect(win->x - i, win->y - i,
                                  win->w + 2*i, win->h + 2*i, r + i, shadow);
        }
    }

     
    if (bs > 0)
        gfx_fill_rounded_rect(win->x - bs, win->y - bs,
                              win->w + 2*bs, win->h + 2*bs, r + bs, col_border);

    gfx_fill_rounded_rect(win->x, win->y, win->w, win->h, r, col_bg);

    UINT32 title_bg = win->focused ? col_title :
        RGB((((col_title >> 16) & 0xFF) * 3) / 4,
            (((col_title >>  8) & 0xFF) * 3) / 4,
            (( col_title        & 0xFF) * 3) / 4);

    if (T->wall_style >= 1) {
        gfx_fill_rect(win->x + r, win->y, win->w - 2*r, ttl, title_bg);
        gfx_fill_rect(win->x, win->y + r, r, ttl - r, title_bg);
        gfx_fill_rect(win->x + win->w - r, win->y + r, r, ttl - r, title_bg);
        gfx_fill_circle(win->x + r, win->y + r, r, title_bg);
        gfx_fill_circle(win->x + win->w - r - 1, win->y + r, r, title_bg);
        gfx_fill_rect(win->x + r, win->y, win->w - 2*r, 1, title_bg);
    } else {
        gfx_fill_rounded_rect(win->x, win->y, win->w, ttl + r, r, title_bg);
    }

    const char *tname = (win->title[0]) ? win->title : win->app->name;
    gfx_draw_string(tname, win->x + 14, win->y + (ttl - 8)/2,
                    col_ttext);

    int by = win->y + ttl / 2;

     
    if (T->title_ticks) {
        int tx0 = win->x + 14 + gfx_string_width(tname, 1) + 10;
        int tx1 = win->x + win->w - BTN_MAXIM_X - 10;
        UINT32 tc = wm_blend(title_bg, col_ttext, 115);
        for (int tx = tx0; tx + 1 < tx1; tx += 6)
            gfx_fill_rect(tx, by - 5, 2, 10, tc);
    }

    if (T->btn_style == 1) {
         
        int s = ttl - 10;
        if (s > 18) s = 18;
        if (s < 12) s = 12;
        int h = s / 2;

        int cxc = win->x + win->w - BTN_CLOSE_X;
        gfx_draw_rect(cxc - h, by - h, s, s, col_ttext);
        gfx_draw_rect(cxc - h + 1, by - h + 1, s - 2, s - 2, col_ttext);
        for (int i = -3; i <= 3; i++) {
            gfx_fill_rect(cxc + i, by + i, 1, 1, T->danger);
            gfx_fill_rect(cxc + i, by - i, 1, 1, T->danger);
        }

        int mx = win->x + win->w - BTN_MINIM_X;
        gfx_draw_rect(mx - h, by - h, s, s, col_ttext);
        gfx_draw_rect(mx - h + 1, by - h + 1, s - 2, s - 2, col_ttext);
        gfx_fill_rect(mx - 3, by, 7, 2, col_ttext);

        int xx = win->x + win->w - BTN_MAXIM_X;
        gfx_draw_rect(xx - h, by - h, s, s, col_ttext);
        gfx_draw_rect(xx - h + 1, by - h + 1, s - 2, s - 2, col_ttext);
        gfx_draw_rect(xx - 4, by - 4, 8, 8, col_ttext);
    } else {
    /* Close (red) with white X */
    int cxc = win->x + win->w - BTN_CLOSE_X;
    gfx_fill_circle(cxc, by, 10, RGB(220, 60, 60));
    for (int i = -4; i <= 4; i++) {
        gfx_fill_rect(cxc + i, by + i, 1, 1, RGB(255,255,255));
        gfx_fill_rect(cxc + i, by - i, 1, 1, RGB(255,255,255));
    }

     
    int mx = win->x + win->w - BTN_MINIM_X;
    gfx_fill_circle(mx, by, 9, RGB(230, 195, 70));
    gfx_fill_rect(mx - 4, by - 1, 9, 2, RGB(60, 50, 20));

     
    int xx = win->x + win->w - BTN_MAXIM_X;
    gfx_fill_circle(xx, by, 9, RGB(90, 200, 110));
    gfx_draw_rect(xx - 4, by - 4, 8, 8, RGB(20, 60, 30));
    }

    int cx = win->x + 1;
    int cy = win->y + ttl + 1;
    int cw = win->w - 2;
    int ch = win->h - ttl - 2;
    if (win->app->draw) {
        gfx_set_clip(cx, cy, cw, ch);
        win->app->draw(win, cx, cy, cw, ch);
        gfx_clear_clip();
    }

     
    if (win->focused) {
        int gx = win->x + win->w - 3, gy = win->y + win->h - 3;
        for (int i = 1; i <= 3; i++) {
            gfx_fill_rect(gx - i * 3, gy - 1, 3, 1, T->win_border);
            gfx_fill_rect(gx - 1, gy - i * 3, 1, 3, T->win_border);
        }
    }

    if (win->app->tick) win->app->tick(win);
}

 
void wm_draw_all(void) {
    for (int i = 0; i < g_n; i++) {
        if (g_stack[i]->minimized) continue;
        draw_one(g_stack[i]);
    }
}

 
void wm_defocus_all(void) {
    for (int i = 0; i < g_n; i++) g_stack[i]->focused = 0;
}

int wm_handle_left_press(int x, int y) {
    Window *w = wm_top_at(x, y);
    if (!w) {
        wm_defocus_all();
        return 0;               
    }

     
    if (on_resize_grip(w, x, y)) {
        wm_bring_to_front(w);
        g_resize_win = w;
        g_resize_px = x;
        g_resize_py = y;
        g_resize_ow = w->w;
        g_resize_oh = w->h;
        g_resize_active = 0;
        return 1;
    }

    if (on_button(w, x, y, BTN_CLOSE_X, BTN_CLOSE_R)) { wm_close(w); return 1; }
    if (on_button(w, x, y, BTN_MINIM_X, BTN_MINIM_R)) { wm_minimize(w); return 1; }
    if (on_button(w, x, y, BTN_MAXIM_X, BTN_MAXIM_R)) { return 1; }

    wm_bring_to_front(w);

    if (on_titlebar(w, x, y)) {
        g_drag_win = w;
        g_drag_off_x = x - w->x;
        g_drag_off_y = y - w->y;
        g_drag_active = 0;
        return 1;
    }

    if (w->app->mouse) {
        Rect c = client_rect(w);
        w->app->mouse(w, x - c.x, y - c.y, WM_MOUSE_PRESS);
    }
    return 1;
}

int wm_handle_left_release(int x, int y) {
    if (g_resize_win) { g_resize_win = 0; g_resize_active = 0; return 1; }
    if (g_drag_win) { g_drag_win = 0; g_drag_active = 0; return 1; }

    Window *w = wm_top_at(x, y);
    if (w && w->app->mouse) {
        Rect c = client_rect(w);
        w->app->mouse(w, x - c.x, y - c.y, WM_MOUSE_RELEASE);
        return 1;
    }
    return 0;
}

int wm_handle_middle_press(int x, int y) {
    for (int i = g_n - 1; i >= 0; i--) {
        if (g_stack[i]->minimized) continue;
        if (pt_in(g_stack[i], x, y)) { wm_close(g_stack[i]); return 1; }
    }
    return 0;
}

int wm_handle_right_press(int x, int y) {
    Window *w = wm_top_at(x, y);
    if (!w) return 0;
    wm_bring_to_front(w);

     
    Rect c = client_rect(w);
    if (w->app->context_menu) {
        w->app->context_menu(w, x - c.x, y - c.y);
    } else if (w->app->mouse) {
        w->app->mouse(w, x - c.x, y - c.y, WM_MOUSE_RIGHT);
    }
    return 1;
}

 
int wm_handle_wheel(int x, int y, int dy, int dx) {
    if (!dy && !dx) return 0;
    Window *w = wm_top_at(x, y);
    if (!w || !w->app->wheel) return 0;
    w->app->wheel(w, dy, dx);
    return 1;
}

int wm_handle_move(int x, int y) {
    if (g_resize_win) {
        Window *w = g_resize_win;
        int nw = g_resize_ow + (x - g_resize_px);
        int nh = g_resize_oh + (y - g_resize_py);

        if (!g_resize_active) {
            if (nw == w->w && nh == w->h) return 0;
            g_resize_active = 1;
        }

        if (nw < WM_MIN_W) nw = WM_MIN_W;
        if (nh < WM_MIN_H) nh = WM_MIN_H;
         
        int maxw = gfx_width()  - w->x;
        int maxh = gfx_height() - w->y;
        if (nw > maxw) nw = maxw;
        if (nh > maxh) nh = maxh;
        if (nw < WM_MIN_W) nw = WM_MIN_W;

        w->w = nw;
        w->h = nh;
        return 1;
    }

    if (!g_drag_win) return 0;
    int nx = x - g_drag_off_x;
    int ny = y - g_drag_off_y;

    if (!g_drag_active) {
        if (nx == g_drag_win->x && ny == g_drag_win->y) return 0;
        g_drag_active = 1;
    }

    if (ny < 0) ny = 0;
    if (nx < -g_drag_win->w + 80) nx = -g_drag_win->w + 80;
    if (nx > gfx_width() - 80)    nx = gfx_width() - 80;

    g_drag_win->x = nx;
    g_drag_win->y = ny;
    return 1;
}

int wm_handle_key(EFI_INPUT_KEY *key) {
    Window *w = wm_focused();
    if (!w) return 0;

     
    if (key->UnicodeChar == 0 && key->ScanCode == KBD_SC_ALT_F4) {
        wm_close(w);
        return 1;
    }

    int is_esc = (key->UnicodeChar == 0 && key->ScanCode == 0x17);

     
    if (w->app->key && w->app->key(w, key)) return 1;
    if (is_esc) { wm_close(w); return 1; }
    return 1;
}

int wm_is_dragging(void) { return g_drag_active; }
static Window *g_last_hover = 0;

void wm_handle_hover(int x, int y) {
    Window *w = wm_top_at(x, y);

    if (w != g_last_hover) {
        if (g_last_hover && g_last_hover->app->mouse)
            g_last_hover->app->mouse(g_last_hover, 0, 0, WM_MOUSE_LEAVE);
        g_last_hover = w;
    }
    if (!w || !w->app->mouse) return;

    Rect c = client_rect(w);
    w->app->mouse(w, x - c.x, y - c.y, WM_MOUSE_HOVER);
}
