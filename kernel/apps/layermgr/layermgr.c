#include "layermgr.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"
#include "../../lib/sysconfig/sysconf.h"
#include "../../lib/libc/string.h"
#include "../../fs/fat32.h"

extern Fat32 *g_root_fs;

#define LM_MAX 24
#define LM_NAME 48
#define LM_PATH 96

typedef struct {
    char name[LM_NAME];
    char path[LM_PATH];
    char kind[16];
    int  ready;
} Layer;

typedef struct {
    Layer layers[LM_MAX];
    int count;
    int sel;
    int scroll;
    char status[96];
} LayerMgrState;

static void s_copy(char *dst, const char *src, int max) {
    int i = 0;
    if (!dst || max <= 0) return;
    if (!src) { dst[0] = 0; return; }
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static void s_append(char *dst, const char *src, int max) {
    int d = (int)strlen(dst);
    int i = 0;
    if (!src) return;
    while (src[i] && d + i < max - 1) { dst[d + i] = src[i]; i++; }
    dst[d + i] = 0;
}

static int s_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static void lm_set_status(LayerMgrState *st, const char *s) { s_copy(st->status, s, (int)sizeof(st->status)); }

static void lm_add(LayerMgrState *st, const char *name, const char *path, const char *kind, int ready) {
    if (st->count >= LM_MAX) return;
    Layer *l = &st->layers[st->count++];
    s_copy(l->name, name, LM_NAME);
    s_copy(l->path, path, LM_PATH);
    s_copy(l->kind, kind, (int)sizeof(l->kind));
    l->ready = ready;
}

static int dir_exists_layers(const char *name) {
    if (!g_root_fs) return 0;
    UINT32 layers = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "LAYERS");
    if (!layers) return 0;
    UINT32 c = fat32_lookup(g_root_fs, layers, name);
    return c != 0;
}

static void lm_scan(LayerMgrState *st) {
    st->count = 0;
    st->sel = 0;
    st->scroll = 0;
    lm_add(st, "StrangeOS Native", "/", "native", 1);
    lm_add(st, "LEmu Linux Runtime", "/LAYERS/LEMU", "elf", dir_exists_layers("LEMU"));
    lm_add(st, "Ubuntu Base", "/LAYERS/UBUNTU", "ubuntu", dir_exists_layers("UBUNTU"));
    lm_add(st, "Debian Base", "/LAYERS/DEBIAN", "debian", dir_exists_layers("DEBIAN"));
    lm_add(st, "Alpine Base", "/LAYERS/ALPINE", "alpine", dir_exists_layers("ALPINE"));

    if (g_root_fs) {
        UINT32 layers = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "LAYERS");
        if (layers) {
            Fat32Entry e[32];
            int n = fat32_list(g_root_fs, layers, e, 32);
            for (int i = 0; i < n && st->count < LM_MAX; i++) {
                if (!(e[i].attr & 0x10)) continue;
                if (e[i].name[0] == '.') continue;
                if (s_eq_ci(e[i].name, "LEMU") || s_eq_ci(e[i].name, "UBUNTU") ||
                    s_eq_ci(e[i].name, "DEBIAN") || s_eq_ci(e[i].name, "ALPINE")) continue;
                char p[LM_PATH];
                s_copy(p, "/LAYERS/", LM_PATH);
                s_append(p, e[i].name, LM_PATH);
                lm_add(st, e[i].name, p, "custom", 1);
            }
        }
    }
    if (st->count == 0) lm_set_status(st, "No layers found");
    else lm_set_status(st, "Select a layer. Enter: details, R: rescan, N: create /LAYERS");
}

static void lm_open(Window *w) {
    LayerMgrState *st = (LayerMgrState *)w->state;
    memset(st, 0, sizeof(*st));
    lm_scan(st);
}

static void lm_close(Window *w) { (void)w; }

static void draw_row(LayerMgrState *st, int i, int x, int y, int wdt, const Theme *T) {
    Layer *l = &st->layers[i];
    int sel = (i == st->sel);
    UINT32 bg = sel ? T->accent : T->panel_bg;
    UINT32 fg = sel ? 0xFF000000u : T->win_text;
    UINT32 dim = sel ? 0xFF202020u : T->win_text_dim;
    gfx_fill_rounded_rect(x, y, wdt, 34, 6, bg);
    if (!sel) gfx_draw_rect(x, y, wdt, 34, T->win_border);
    gfx_draw_string_scaled(l->name, x + 10, y + 6, 2, fg);
    gfx_draw_string(l->kind, x + 10, y + 22, dim);
    gfx_draw_string(l->path, x + 180, y + 12, dim);
    const char *stxt = l->ready ? "ready" : "missing";
    UINT32 sc = l->ready ? 0xFF66CC88u : 0xFFCC6666u;
    if (sel) sc = dim;
    int sw = (int)strlen(stxt) * 8;
    gfx_draw_string(stxt, x + wdt - sw - 12, y + 12, sc);
}

static void lm_draw(Window *w, int cx, int cy, int cw, int ch) {
    LayerMgrState *st = (LayerMgrState *)w->state;
    const Theme *T = theme_current();
    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    int pad = 14;
    int y = cy + 10;
    gfx_draw_string_scaled("Layer Manager", cx + pad, y, 2, T->win_text);
    gfx_draw_string("Layers  |  LEmu  |  ELF", cx + pad, y + 24, T->win_text_dim);
    if (sysconf_show_version())
        gfx_draw_string("StrangeOS 0.34", cx + cw - pad - 13 * 8, y + 4, T->win_text_dim);

    y += 44;
    gfx_fill_rounded_rect(cx + pad, y, cw - pad * 2, 28, 6, T->panel_bg);
    gfx_draw_rect(cx + pad, y, cw - pad * 2, 28, T->win_border);
    gfx_draw_string(st->status, cx + pad + 8, y + 10, T->win_text_dim);
    y += 38;

    int list_h = ch - (y - cy) - 52;
    int row_h = 38;
    int visible = list_h / row_h;
    if (visible < 1) visible = 1;
    if (st->sel < st->scroll) st->scroll = st->sel;
    if (st->sel >= st->scroll + visible) st->scroll = st->sel - visible + 1;

    for (int i = 0; i < visible && st->scroll + i < st->count; i++) {
        draw_row(st, st->scroll + i, cx + pad, y + i * row_h, cw - pad * 2, T);
    }

    int footer_y = cy + ch - 40;
    gfx_fill_rect(cx, footer_y, cw, 40, T->panel_bg);
    gfx_draw_rect(cx, footer_y, cw, 1, T->win_border);
    gfx_draw_string("Up/Down select  Enter info  R rescan  N create /LAYERS", cx + pad, footer_y + 14, T->win_text_dim);
}

static void lm_select_info(LayerMgrState *st) {
    if (st->sel < 0 || st->sel >= st->count) return;
    Layer *l = &st->layers[st->sel];
    char msg[96];
    s_copy(msg, l->ready ? "Ready: " : "Missing: ", (int)sizeof(msg));
    s_append(msg, l->name, (int)sizeof(msg));
    s_append(msg, " (", (int)sizeof(msg));
    s_append(msg, l->kind, (int)sizeof(msg));
    s_append(msg, ")", (int)sizeof(msg));
    lm_set_status(st, msg);
}

static int lm_key(Window *w, EFI_INPUT_KEY *key) {
    LayerMgrState *st = (LayerMgrState *)w->state;
    if (key->ScanCode == 0x01) { if (st->sel > 0) { st->sel--; lm_select_info(st); } return 1; }
    if (key->ScanCode == 0x02) { if (st->sel < st->count - 1) { st->sel++; lm_select_info(st); } return 1; }
    char c = (char)key->UnicodeChar;
    if (c == '\r' || c == '\n') { lm_select_info(st); return 1; }
    if (c == 'r' || c == 'R') { lm_scan(st); lm_set_status(st, "Rescanned layers"); return 1; }
    if (c == 'n' || c == 'N') {
        if (g_root_fs) {
            UINT32 layers = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "LAYERS");
            if (!layers) fat32_mkdir(g_root_fs, g_root_fs->root_cluster, "LAYERS");
        }
        lm_scan(st);
        lm_set_status(st, "Ensured /LAYERS exists; rescan complete");
        return 1;
    }
    if (key->ScanCode == 0x17) return 0;
    return 0;
}

static void lm_tick(Window *w) { (void)w; }

static void lm_mouse(Window *w, int mx, int my, int kind) {
    LayerMgrState *st = (LayerMgrState *)w->state;
    if (kind != WM_MOUSE_PRESS) return;
    int pad = 14;
    int list_y = 10 + 44 + 38;
    int row_h = 38;
    int rel = my - list_y;
    if (rel < 0) return;
    int idx = st->scroll + rel / row_h;
    if (mx < pad || mx > w->w - pad) return;
    if (idx >= 0 && idx < st->count) { st->sel = idx; lm_select_info(st); }
}

const App app_layermgr = {
    .name        = "Layer Manager",
    .icon_kind   = ICON_SETTINGS,
    .accent_kind = 1,
    .default_w   = 760,
    .default_h   = 460,
    .open        = lm_open,
    .draw        = lm_draw,
    .key         = lm_key,
    .tick        = lm_tick,
    .close       = lm_close,
    .mouse       = lm_mouse,
};
