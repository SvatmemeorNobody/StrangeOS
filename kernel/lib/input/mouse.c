#include "mouse.h"
#include "../../hw/ps2.h"

extern int usb_mouse_poll(int *dx, int *dy, int *btn);

static int  g_x = 400, g_y = 300;
static int  g_w = 1920, g_h = 1080;
static int  g_prev_left = 0, g_prev_right = 0, g_prev_middle = 0;
static int  g_ready = 0;
static int  g_wheel_seen = 0;    

int mouse_init(void) { ps2_init(); g_ready = 1; return 0; }
int mouse_available(void) { return g_ready; }

void mouse_clamp(int w, int h) {
    g_w = w; g_h = h;
    if (g_x < 0) g_x = 0;
    if (g_y < 0) g_y = 0;
    if (g_x >= g_w) g_x = g_w - 1;
    if (g_y >= g_h) g_y = g_h - 1;
}

void mouse_set_pos(int x, int y) { g_x = x; g_y = y; mouse_clamp(g_w, g_h); }

void mouse_poll(MouseState *out) {
    out->x = g_x; out->y = g_y;
    out->moved = 0;
    out->left_pressed = out->left_released = 0;
    out->right_pressed = out->right_released = 0;
    out->middle_pressed = out->middle_released = 0;
    out->wheel = out->hwheel = 0;
    out->left_down = g_prev_left;
    out->right_down = g_prev_right;
    out->middle_down = g_prev_middle;

    if (!g_ready) return;

    int last_left = g_prev_left;
    int last_right = g_prev_right;
    int last_middle = g_prev_middle;

    for (int i = 0; i < 16; i++) {
        int dx, dy, btn;
        int got = ps2_mouse_poll(&dx, &dy, &btn);
        if (!got) got = usb_mouse_poll(&dx, &dy, &btn);
        if (!got) break;

        if (dx || dy) {
            int nx = g_x + dx;
            int ny = g_y + dy;
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx >= g_w) nx = g_w - 1;
            if (ny >= g_h) ny = g_h - 1;
            if (nx != g_x || ny != g_y) { g_x = nx; g_y = ny; out->moved = 1; }
        }
        last_left   = (btn & 1) ? 1 : 0;
        last_right  = (btn & 2) ? 1 : 0;
        last_middle = (btn & 4) ? 1 : 0;
    }

     
    ps2_mouse_wheel_take(&out->wheel, &out->hwheel);

    if (last_left   != g_prev_left)   { if (last_left)   out->left_pressed   = 1; else out->left_released   = 1; g_prev_left = last_left; }
    if (last_right  != g_prev_right)  { if (last_right)  out->right_pressed  = 1; else out->right_released  = 1; g_prev_right = last_right; }
    if (last_middle != g_prev_middle) { if (last_middle) out->middle_pressed = 1; else out->middle_released = 1; g_prev_middle = last_middle; }

    out->x = g_x; out->y = g_y;
    out->left_down = g_prev_left;
    out->right_down = g_prev_right;
    out->middle_down = g_prev_middle;
}
