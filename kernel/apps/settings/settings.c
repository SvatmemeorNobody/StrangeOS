#include "settings.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../lib/sysconfig/sysconf.h"
#include "../../hw/kbd.h"
#include "../../lib/driver/driver.h"
#include "../../gui/icons.h"
#include "../../gui/logo.h"
#include "../../gui/wm.h"
#include "../../hw/ata.h"
#include "../../lib/rtc/rtc.h"
#include "../../lib/version.h"

enum { TAB_PERSONALIZE = 0, TAB_SYSTEM, TAB_ABOUT, TAB_N };

#define SC_UP    0x01
#define SC_DOWN  0x02
#define SC_RIGHT 0x03
#define SC_LEFT  0x04
#define SC_HOME  0x05
#define SC_END   0x06
#define SC_PGUP  0x07
#define SC_PGDN  0x08
#define SC_ESC   0x17

#define SYS_ROWS 4

static const char *g_tab_name[TAB_N] = { "Personalization", "System", "About" };

typedef struct {
    int tab;
    int sel_theme;
    int sel_row;
    Rect tab_hit[TAB_N];
    Rect toggle_hit[SYS_ROWS];
    Rect theme_hit[16];
} SettingsState;

static int g_want_tab = SETTINGS_TAB_PERSONALIZE;
void settings_want_tab(int tab) { g_want_tab = tab; }
int  settings_want_tab_get(void) { return g_want_tab; }

static ThemeApplyFn g_theme_apply = 0;
void settings_set_theme_apply(ThemeApplyFn fn) { g_theme_apply = fn; }

static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int utoa_buf(UINT32 v, char *out) {
    char t[16];
    int k = 0;
    if (v == 0) t[k++] = '0';
    while (v > 0 && k < 15) { t[k++] = (char)('0' + (v % 10)); v /= 10; }
    int n = 0;
    while (k > 0) out[n++] = t[--k];
    out[n] = 0;
    return n;
}

static void cat(char *dst, int *n, int cap, const char *s) {
    while (*s && *n < cap - 1) dst[(*n)++] = *s++;
    dst[*n] = 0;
}

static void cat_u(char *dst, int *n, int cap, UINT32 v) {
    char t[16];
    utoa_buf(v, t);
    cat(dst, n, cap, t);
}

static void draw_section_title(const Theme *T, int x, int y, const char *s) {
    gfx_draw_string(s, x, y, T->win_text_dim);
}

static void draw_info_row(const Theme *T, int x, int y, int w, const char *k, const char *v) {
    gfx_draw_string(k, x, y, T->win_text_dim);
    int vx = x + 170;
    int maxw = x + w - vx;
    if (maxw < 40) maxw = 40;
    (void)maxw;
    gfx_draw_string(v, vx, y, T->win_text);
}

static void toggle_row(const Theme *T, Rect r, const char *label, int on,
                       const char *explain, int sel) {
    UINT32 bg = sel ? T->tile_focus : T->tile_bg;
    gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 8, bg);
    if (sel)
        gfx_draw_rect(r.x, r.y, r.w, r.h, T->accent);

    gfx_draw_string(label, r.x + 14, r.y + 8, T->win_text);
    if (explain)
        gfx_draw_string(explain, r.x + 14, r.y + 24, T->win_text_dim);

    int sw = 44;
    int sh = 24;
    int sx = r.x + r.w - sw - 14;
    int sy = r.y + (r.h - sh) / 2;
    UINT32 track = on ? T->accent : T->win_border;
    gfx_fill_rounded_rect(sx, sy, sw, sh, sh / 2, track);
    int knob_r = sh / 2 - 4;
    int kx = on ? (sx + sw - sh / 2) : (sx + sh / 2);
    gfx_fill_circle(kx, sy + sh / 2, knob_r, RGB(255, 255, 255));
}

static void draw_about(const Theme *T, int x, int y, int w, int h) {
    int pad = 0;
    (void)h;

    /* Header card */
    int card_h = 92;
    gfx_fill_rounded_rect(x, y, w, card_h, 10, T->tile_bg);
    logo_draw_tile(x + 20, y + 20, 52, T->panel_bg, T->win_text, T->accent);

    char ver[64];
    int vn = 0;
    cat(ver, &vn, sizeof(ver), "StrangeOS ");
    cat(ver, &vn, sizeof(ver), STRANGEOS_VERSION_STRING);
    gfx_draw_string_scaled(ver, x + 88, y + 20, 2, T->win_text);
    gfx_draw_string("x86_64 UEFI standalone operating system", x + 88, y + 50, T->win_text_dim);
    if (!sysconf_show_version())
        gfx_draw_string("Version label is hidden by System setting", x + 88, y + 66, T->accent);
    else
        gfx_draw_string("Built from source - no telemetry by default", x + 88, y + 66, T->win_text_dim);

    y += card_h + 18;

    /* Info card */
    int info_h = 170;
    gfx_fill_rounded_rect(x, y, w, info_h, 10, T->tile_bg);
    draw_section_title(T, x + 16, y + 14, "System information");
    int iy = y + 38;
    int ix = x + 16;
    int iw = w - 32;

    char b[64];
    int n;

    n = 0;
    cat_u(b, &n, sizeof(b), (UINT32)gfx_width());
    cat(b, &n, sizeof(b), " x ");
    cat_u(b, &n, sizeof(b), (UINT32)gfx_height());
    cat(b, &n, sizeof(b), " px");
    draw_info_row(T, ix, iy, iw, "Display", b); iy += 22;

    AtaDevice *d = ata_get(0);
    if (d && d->present) {
        char model[48];
        int k = 0;
        for (int i = 0; d->model[i] && i < 40 && k < 46; i++) {
            char c = d->model[i];
            model[k++] = c;
        }
        while (k > 0 && model[k - 1] == ' ') k--;
        model[k] = 0;
        draw_info_row(T, ix, iy, iw, "Disk", k ? model : "Detected");
    } else {
        draw_info_row(T, ix, iy, iw, "Disk", "No ATA/AHCI disk detected");
    }
    iy += 22;

    n = 0; cat_u(b, &n, sizeof(b), (UINT32)drv_count());
    draw_info_row(T, ix, iy, iw, "Drivers loaded", b); iy += 22;

    draw_info_row(T, ix, iy, iw, "Theme", theme_current()->name); iy += 22;

    draw_info_row(T, ix, iy, iw, "Kernel apps", sysconf_allow_kernel_apps() ? "Allowed (ring 0 opt-in)" : "Off (sandboxed)"); iy += 22;

    n = 0;
    cat(b, &n, sizeof(b), "StrangeOS ");
    cat(b, &n, sizeof(b), STRANGEOS_VERSION_STRING);
    cat(b, &n, sizeof(b), " (x86_64)");
    draw_info_row(T, ix, iy, iw, "Version", b);

    y += info_h + 14;
    gfx_draw_string("Tip: Left/Right or click tabs to navigate. ESC closes Settings.", x, y, T->win_text_dim);
    (void)pad;
}

static void settings_draw(Window *w, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    SettingsState *st = (SettingsState *)w->state;

    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    int pad = 20;
    int content_x = cx + pad;
    int content_w = cw - pad * 2;
    if (content_w < 100) content_w = 100;

    /* Title */
    gfx_draw_string_scaled("Settings", content_x, cy + 12, 2, T->win_text);

    /* Tabs */
    int tab_y = cy + 46;
    int tx = content_x;
    for (int i = 0; i < TAB_N; i++) {
        const char *name = g_tab_name[i];
        int tw = gfx_string_width(name, 1);
        int hit_w = tw + 20;
        int hit_h = 28;
        Rect r = { tx, tab_y - 4, hit_w, hit_h, i };
        st->tab_hit[i] = r;
        if (st->tab == i) {
            gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 6, T->tile_focus);
            gfx_draw_rect(r.x, r.y, r.w, r.h, T->accent);
        }
        gfx_draw_string(name, tx + 10, tab_y + 2, st->tab == i ? T->win_text : T->win_text_dim);
        tx += hit_w + 8;
    }
    gfx_fill_rect(cx, cy + 78, cw, 1, T->win_border);

    int y = cy + 92;

    if (st->tab == TAB_PERSONALIZE) {
        draw_section_title(T, content_x, y, "Theme");
        y += 20;

        int row_h = 46;
        int gap = 8;
        int max_rows = (cy + ch - y - 34) / (row_h + gap);
        if (max_rows < 1) max_rows = 1;
        int count = theme_count();
        if (count > 16) count = 16;

        for (int i = 0; i < count; i++) {
            const Theme *th = theme_at(i);
            Rect r = { content_x, y, content_w, row_h, i };
            st->theme_hit[i] = r;
            int foc = (i == st->sel_theme);
            UINT32 bg = foc ? T->tile_focus : T->tile_bg;
            gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 8, bg);
            if (foc) gfx_draw_rect(r.x, r.y, r.w, r.h, T->accent);

            int sw = 24;
            int sx = r.x + 12;
            int sy = r.y + (r.h - sw) / 2;
            gfx_fill_rounded_rect(sx, sy, sw, sw, 5, th->panel_bg);
            gfx_fill_rounded_rect(sx + 4, sy + 4, sw - 8, sw - 8, 4, th->accent);

            gfx_draw_string(th->name, r.x + 48, r.y + 15, T->win_text);
            if (theme_at(i) == theme_current())
                gfx_draw_string("Active", r.x + r.w - 64, r.y + 15, T->accent);

            y += row_h + gap;
            if (i + 1 >= max_rows) break;
        }
        for (int i = count; i < 16; i++) st->theme_hit[i] = (Rect){0,0,0,0,0};

        gfx_draw_string("Click a theme to apply. Up/Down + Enter also work.", content_x, cy + ch - 20, T->win_text_dim);

    } else if (st->tab == TAB_SYSTEM) {
        draw_section_title(T, content_x, y, "Security");
        y += 20;

        {
            Rect r = { content_x, y, content_w, 52, 0 };
            st->toggle_hit[0] = r;
            toggle_row(T, r, "Allow kernel apps",
                       sysconf_allow_kernel_apps(),
                       "Allow exec --full to run a .self at ring 0 (default: off).",
                       st->sel_row == 0);
            y += 60;
        }

        gfx_draw_string("AUTORUN.FULL is not affected: it is an ESP file.", content_x, y, T->win_text_dim);
        y += 24;

        draw_section_title(T, content_x, y, "Interface");
        y += 20;

        {
            Rect r = { content_x, y, content_w, 52, 1 };
            st->toggle_hit[1] = r;
            toggle_row(T, r, "Show version in UI",
                       sysconf_show_version(),
                       "Show StrangeOS version in login, shell, and branding.",
                       st->sel_row == 1);
            y += 60;
        }

        draw_section_title(T, content_x, y, "Files and clock");
        y += 20;

        {
            Rect r = { content_x, y, content_w, 52, 2 };
            st->toggle_hit[2] = r;
            toggle_row(T, r, "Show 8.3 aliases in file manager",
                       sysconf_get_int("show_8_3_aliases", 0),
                       "Show short FAT names alongside long names.",
                       st->sel_row == 2);
            y += 60;
        }
        {
            Rect r = { content_x, y, content_w, 52, 3 };
            st->toggle_hit[3] = r;
            toggle_row(T, r, "Show seconds in taskbar clock",
                       sysconf_get_int("show_seconds", 0),
                       "Add :SS to the taskbar clock.",
                       st->sel_row == 3);
            y += 60;
        }

        gfx_draw_string("Click a row or use Up/Down + Enter/Space.", content_x, cy + ch - 20, T->win_text_dim);

    } else {
        draw_about(T, content_x, y, content_w, ch - (y - cy) - 20);
    }
}

static void apply_theme_choice(int idx) {
    if (idx < 0 || idx >= theme_count()) return;
    const Theme *th = theme_at(idx);
    theme_set(th);
    if (g_theme_apply) g_theme_apply(th->name);
    sysconf_set("theme", th->name);
}

static void toggle_sys_row(int row) {
    if (row == 0) sysconf_set_int(SYSCONF_ALLOW_KERNEL_APPS, !sysconf_allow_kernel_apps());
    else if (row == 1) sysconf_set_int(SYSCONF_SHOW_VERSION, !sysconf_show_version());
    else if (row == 2) sysconf_set_int("show_8_3_aliases", !sysconf_get_int("show_8_3_aliases", 0));
    else if (row == 3) sysconf_set_int("show_seconds", !sysconf_get_int("show_seconds", 0));
}

static int settings_key(Window *w, EFI_INPUT_KEY *key) {
    SettingsState *st = (SettingsState *)w->state;
    if (!st) return 0;

    if (KEY_IS_ESC(key) || key->ScanCode == SC_ESC) { wm_close(w); return 1; }

    if (key->UnicodeChar == '\t') {
        st->tab = kbd_mod_shift() ? (st->tab + TAB_N - 1) % TAB_N : (st->tab + 1) % TAB_N;
        st->sel_row = 0;
        return 1;
    }
    if (key->ScanCode == SC_LEFT)  { st->tab = (st->tab + TAB_N - 1) % TAB_N; st->sel_row = 0; return 1; }
    if (key->ScanCode == SC_RIGHT) { st->tab = (st->tab + 1) % TAB_N;         st->sel_row = 0; return 1; }

    if (st->tab == TAB_PERSONALIZE) {
        int count = theme_count();
        if (key->ScanCode == SC_UP && st->sel_theme > 0) { st->sel_theme--; return 1; }
        if (key->ScanCode == SC_DOWN && st->sel_theme < count - 1) { st->sel_theme++; return 1; }
        if (key->ScanCode == SC_HOME) { st->sel_theme = 0; return 1; }
        if (key->ScanCode == SC_END)  { st->sel_theme = count - 1; return 1; }
        if (key->ScanCode == SC_PGUP) { st->sel_theme = clampi(st->sel_theme - 3, 0, count - 1); return 1; }
        if (key->ScanCode == SC_PGDN) { st->sel_theme = clampi(st->sel_theme + 3, 0, count - 1); return 1; }
        if (key->UnicodeChar == '\r') { apply_theme_choice(st->sel_theme); return 1; }
    } else if (st->tab == TAB_SYSTEM) {
        if (key->ScanCode == SC_UP && st->sel_row > 0) { st->sel_row--; return 1; }
        if (key->ScanCode == SC_DOWN && st->sel_row < SYS_ROWS - 1) { st->sel_row++; return 1; }
        if (key->UnicodeChar == '\r' || key->UnicodeChar == ' ') { toggle_sys_row(st->sel_row); return 1; }
    }
    return 0;
}

static void settings_mouse(Window *w, int mx, int my, int kind) {
    if (kind != WM_MOUSE_PRESS) return;
    SettingsState *st = (SettingsState *)w->state;
    if (!st) return;

    for (int i = 0; i < TAB_N; i++) {
        if (rect_hit(st->tab_hit[i], mx, my)) {
            st->tab = i;
            st->sel_row = 0;
            return;
        }
    }

    if (st->tab == TAB_PERSONALIZE) {
        int count = theme_count();
        if (count > 16) count = 16;
        for (int i = 0; i < count; i++) {
            if (!rect_hit(st->theme_hit[i], mx, my)) continue;
            st->sel_theme = i;
            apply_theme_choice(i);
            return;
        }
    } else if (st->tab == TAB_SYSTEM) {
        for (int i = 0; i < SYS_ROWS; i++) {
            if (!rect_hit(st->toggle_hit[i], mx, my)) continue;
            st->sel_row = i;
            toggle_sys_row(i);
            return;
        }
    }
}

static void settings_close(Window *w) { (void)w; }

static void settings_open(Window *w) {
    SettingsState *st = (SettingsState *)w->state;
    st->tab = g_want_tab;
    st->sel_row = 0;
    st->sel_theme = 0;
    int count = theme_count();
    for (int i = 0; i < count; i++) {
        if (theme_at(i) == theme_current()) { st->sel_theme = i; break; }
    }
    for (int i = 0; i < TAB_N; i++) st->tab_hit[i] = (Rect){0,0,0,0,0};
    for (int i = 0; i < SYS_ROWS; i++) st->toggle_hit[i] = (Rect){0,0,0,0,0};
    for (int i = 0; i < 16; i++) st->theme_hit[i] = (Rect){0,0,0,0,0};
}

const App app_settings = {
    .name = "Settings",
    .icon_kind = ICON_SETTINGS,
    .accent_kind = 1,
    .default_w = 780,
    .default_h = 520,
    .open = settings_open,
    .draw = settings_draw,
    .key = settings_key,
    .close = settings_close,
    .mouse = settings_mouse,
};
