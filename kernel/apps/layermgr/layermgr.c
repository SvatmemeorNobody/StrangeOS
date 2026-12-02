#include "layermgr.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"
#include "../../lib/sysconfig/sysconf.h"

 

typedef struct {
    int sel;
} LayerMgrState;

static void lm_open(Window *w) {
    LayerMgrState *st = (LayerMgrState *)w->state;
    st->sel = 0;
}

static void lm_close(Window *w) { (void)w; }

static void lm_draw(Window *w, int cx, int cy, int cw, int ch) {
    LayerMgrState *st = (LayerMgrState *)w->state;
    const Theme *T = theme_current();
    (void)st;
    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    int pad = 16;
    int y = cy + 12;
    gfx_draw_string_scaled("Layer Manager", cx + pad, y, 2, T->win_text);
    y += 28;
    if (sysconf_show_version()) {
        gfx_draw_string("StrangeOS 0.32", cx + pad, y, T->win_text_dim);
        y += 14;
    }

    gfx_fill_rounded_rect(cx + pad, y, cw - pad*2, 34, 8, T->panel_bg);
    gfx_draw_rect(cx + pad, y, cw - pad*2, 34, T->accent);
    gfx_draw_string_scaled("In Progress (branched)", cx + pad + 12, y + 9, 2, T->accent);
    y += 48;

    gfx_draw_string("This is the main branch build of Layer Manager.", cx + pad, y, T->win_text); y += 16;
    gfx_draw_string("Status: In Progress (branched).", cx + pad, y, T->win_text); y += 22;

    gfx_draw_string("Advanced work is on git branch:  layer-branch", cx + pad, y, T->accent); y += 18;
    gfx_draw_string("  - Kernel-secured layers (RAM+Disk allocation, isolated, no escapes)", cx + pad, y, T->win_text_dim); y += 14;
    gfx_draw_string("  - Holds a tiny OS or app (SUPER UNSUPPORTED if not on list)", cx + pad, y, T->win_text_dim); y += 14;
    gfx_draw_string("  - Popular providers: Ubuntu 24.04 X11 (LTS), Debian X11, StrangeOS", cx + pad, y, T->win_text_dim); y += 14;
    gfx_draw_string("  - Display as Virtual Desktop (VD) or as its own Window (like a VM, not a VM)", cx + pad, y, T->win_text_dim); y += 22;

    gfx_draw_string("To try the advanced Layer Branch build:", cx + pad, y, T->win_text); y += 14;
    gfx_draw_string("  git checkout layer-branch   (or use the layer-branch worktree)", cx + pad, y, T->panel_text); y += 14;
    gfx_draw_string("  make clean && make -j4", cx + pad, y, T->panel_text); y += 22;

    gfx_fill_rounded_rect(cx + pad, y, cw - pad*2, 54, 6, T->panel_bg);
    gfx_draw_rect(cx + pad, y, cw - pad*2, 54, T->panel_bd);
    gfx_draw_string("Security model (planned/advanced): each layer is a kernel-secured", cx + pad + 10, y + 10, T->panel_text);
    gfx_draw_string("RAM+Disk allocation sandbox. Nothing breaks nor escapes.", cx + pad + 10, y + 24, T->panel_text);
    gfx_draw_string("Unsupported images/OSes are refused.", cx + pad + 10, y + 38, T->panel_text);

    gfx_draw_string("Esc = close window", cx + pad, cy + ch - 20, T->win_text_dim);
}

static int lm_key(Window *w, EFI_INPUT_KEY *key) {
    (void)w; (void)key;
    return 0;  
}

static void lm_tick(Window *w) { (void)w; }

const App app_layermgr = {
    .name = "Layer Manager",
    .icon_kind = ICON_FOLDER,
    .accent_kind = 0,
    .default_w = 900,
    .default_h = 520,
    .open = lm_open,
    .draw = lm_draw,
    .key = lm_key,
    .tick = lm_tick,
    .close = lm_close,
};
