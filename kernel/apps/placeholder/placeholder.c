#include "placeholder.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"

static char g_title[64] = "Coming soon";

void placeholder_set_title(const char *t) {
    int i = 0;
    while (t[i] && i < 63) { g_title[i] = t[i]; i++; }
    g_title[i] = 0;
}

static void ph_open(Window *w) { (void)w; }
static void ph_close(Window *w) { (void)w; }

static void ph_draw(Window *w, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    int msg_w = gfx_string_width("Not implemented yet", 3);
    int msg_x = cx + (cw - msg_w) / 2;
    int msg_y = cy + ch / 2 - 20;
    gfx_draw_string_scaled("Not implemented yet", msg_x, msg_y, 3, T->win_text_dim);

    int sub_w = gfx_string_width(g_title, 2);
    int sub_x = cx + (cw - sub_w) / 2;
    int sub_y = cy + ch / 2 + 20;
    gfx_draw_string_scaled(g_title, sub_x, sub_y, 2, T->win_text);
}

static int ph_key(Window *w, EFI_INPUT_KEY *key) {
    (void)w; (void)key;
}

const App app_placeholder = {
    .name = "Coming soon",
    .icon_kind = ICON_CIRCLE,
    .accent_kind = 0,
    .open = ph_open,
    .draw = ph_draw,
    .key = ph_key,
    .close = ph_close,
};
