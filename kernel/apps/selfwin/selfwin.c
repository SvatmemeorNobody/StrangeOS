#include "selfwin.h"
#include "lib/i18n/i18n.h"
#include "../../exec/self.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/wm.h"
#include "../../gui/icons.h"
#include "../../hw/kbd.h"
#include "../../lib/fsbrowse/fsbrowse.h"
#include "../../fs/fat32.h"

extern Fat32 *g_root_fs;

typedef struct {
    char path[128];
    int  launched;
} SWState;

static void sw_open(Window *w) {
    SWState *st = (SWState*)w->state;
    if (!st) return;
    st->path[0] = 0;
    st->launched = 0;
    char want[APP_HANDOFF_MAX];
    if (app_handoff_take(want, sizeof(want)) && want[0]) {
        int i=0; for (; want[i] && i<127; i++) st->path[i]=want[i];
        st->path[i]=0;
    }
    if (st->path[0]) {
        /* surface sized to window client minus title/status */
        int sw = w->w - 24, sh = w->h - 70;
        if (self_win_launch(st->path, sw, sh) == 0) st->launched = 1;
    }
}

static void sw_close(Window *w) {
    (void)w;
    if (self_win_active()) self_win_close();
}

static void sw_draw(Window *w, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    SWState *st = (SWState*)w->state;
    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    if (!st || !st->path[0]) {
        gfx_draw_string("No program selected.", cx+16, cy+20, T->win_text_dim);
        gfx_draw_string("Open a .SELF from Files or App Empire.", cx+16, cy+40, T->win_text_dim);
        return;
    }
    if (!st->launched) {
        gfx_draw_string("Could not start the program.", cx+16, cy+20, T->danger);
        gfx_draw_string("Press Q/ESC to close.", cx+16, cy+40, T->win_text_dim);
        return;
    }

    UINT32 *pix=0; int pw=0, ph=0;
    self_win_surface(&pix, &pw, &ph);
    int running = self_win_active();

    int top = cy + 8;
    int bar_h = 22;
    gfx_fill_rounded_rect(cx+8, top, cw-16, bar_h, 6, T->tile_bg);
    gfx_draw_string("StrangeELF", cx+16, top+6, T->accent);
    const char *leaf=st->path;
    for (const char *p=st->path; *p; p++) if (*p=='/') leaf=p+1;
    gfx_draw_string(leaf, cx+110, top+6, T->win_text_dim);
    gfx_draw_string(running ? "[running]" : "[exited]", cx+110+gfx_string_width(leaf,2)+12, top+6, running?T->accent:T->win_text_dim);
    gfx_fill_rounded_rect(cx+cw-96, top+2, 80, bar_h-4, 6, T->tile_focus);
    gfx_draw_string(running ? "Stop" : i18n_t("Close","Закрыть"), cx+cw-84, top+7, T->win_text);

    int sx = cx + 12;
    int sy = top + bar_h + 8;
    int avail_w = cw - 24, avail_h = ch - (sy-cy) - 24;
    if (avail_w < 16 || avail_h < 16) return;
    int dw = (pix && pw < avail_w) ? pw : avail_w;
    int dh = (pix && ph < avail_h) ? ph : avail_h;
    gfx_fill_rect(sx, sy, dw, dh, 0x0B0E14);
    if (pix) gfx_blit(pix, 0, 0, sx, sy, dw, dh);

    if(running)
        gfx_draw_string("Keys go to this window. Q/ESC stops and closes.", sx, sy+dh+6, T->win_text_dim);
    else
        gfx_draw_string("Program exited. Press Q/ESC or Close to return.", sx, sy+dh+6, T->accent);
}

static int sw_key(Window *w, EFI_INPUT_KEY *key) {
    SWState *st=(SWState*)w->state;
    if (!st) return 0;
    if (key->ScanCode == 0x17 || (key->UnicodeChar=='q' || key->UnicodeChar=='Q')) {
        self_win_close();
        wm_close(w);
        return 1;
    }
    if (st->launched) self_win_key(*key);
    return 1;
}

static void sw_mouse(Window *w, int mx, int my, int kind) {
    if (kind != WM_MOUSE_PRESS) return;
    const Theme *T=theme_current(); (void)T;
    /* Close button at top-right of content */
    int bx = w->w - 96, by = 8; /* content-relative */
    if (mx>=bx && mx<bx+80 && my>=by && my<by+22) {
        self_win_close();
        wm_close(w);
    }
}

static void sw_tick(Window *w) { (void)w; }

const App app_selfwin = {
    .name = "StrangeELF",
    .icon_kind = ICON_DOC,
    .accent_kind = 0,
    .default_w = 840,
    .default_h = 620,
    .open = sw_open,
    .draw = sw_draw,
    .key = sw_key,
    .tick = sw_tick,
    .close = sw_close,
    .mouse = sw_mouse,
};
