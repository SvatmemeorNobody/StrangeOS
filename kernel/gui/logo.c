#include "logo.h"
#include "../lib/gfx/gfx.h"

 

#define LR_OUT   80       
#define LR_IN    50       
#define LR_GAP_W 42      /* gap width                                       */
#define LR_GAP_D 52       
#define LR_ORB   16      /* the orb's radius                                */
#define LR_SQ_Y  48       

static int clamp_size(int size) {
     
    return size < 14 ? 14 : size;
}

void logo_draw(int cx, int cy, int size, UINT32 mark, UINT32 bg) {
    size = clamp_size(size);
    int u = size / 2;

    int Rout = (u * LR_OUT) / 100;
    int Rin  = (u * LR_IN)  / 100;
    int gw   = (u * LR_GAP_W) / 100;
    int gd   = (u * LR_GAP_D) / 100;
    int sqy  = (u * LR_SQ_Y) / 100;
    if (Rout < 3) Rout = 3;
    if (Rin  < 1) Rin  = 1;
    if (gw   < 1) gw   = 1;

    /* 1. The solid disc. */
    gfx_fill_circle(cx, cy, Rout, mark);

     
    gfx_fill_rect(cx - gw / 2, cy - Rout, gw, gd, bg);

     
    gfx_fill_circle(cx, cy, Rin, mark);

    /* 4. The orb, overlapping the top of the ring. Drawn LAST and after the gap is
     * cut, so it sits in the notch rather than under it.
     *
     * A CIRCLE, not a square. A square in a ring is a plug in a socket -- a
     * repair, something placed. A circle is an orb escaping: different shape from
     * everything else in the mark, round against the ring's curve, and sitting
     * half-in half-out so it reads as in motion rather than positioned. That
     * difference is the whole "strange" feeling, and it costs one primitive. */
    int orb = (u * LR_ORB) / 100;
    if (orb < 2) orb = 2;
    gfx_fill_circle(cx, cy - sqy, orb, mark);
}

void logo_draw_tile(int cx, int cy, int size,
                    UINT32 plate, UINT32 mark, UINT32 accent) {
    size = clamp_size(size);
    int u = size / 2;

     
    int pad  = u / 6;
    int side = 2 * u + 2 * pad;
    gfx_fill_rounded_rect(cx - side / 2, cy - side / 2, side, side, side / 4,
                          plate);

    int Rout = (u * LR_OUT) / 100;
    int Rin  = (u * LR_IN)  / 100;
    int gw   = (u * LR_GAP_W) / 100;
    int gd   = (u * LR_GAP_D) / 100;
    int sqy  = (u * LR_SQ_Y) / 100;
    if (Rout < 3) Rout = 3;
    if (Rin  < 1) Rin  = 1;
    if (gw   < 1) gw   = 1;

     
    gfx_fill_circle(cx, cy, Rout, mark);
    gfx_fill_rect(cx - gw / 2, cy - Rout, gw, gd, plate);
    gfx_fill_circle(cx, cy, Rin, mark);
    int orb = (u * LR_ORB) / 100;
    if (orb < 2) orb = 2;
    gfx_fill_circle(cx, cy - sqy, orb, accent);
}

void logo_wordmark(int x, int y, int size, UINT32 mark_col, UINT32 text_col) {
    logo_draw(x + size / 2, y + size / 2, size, mark_col, text_col);
    gfx_draw_string_scaled("StrangeOS", x + size + size / 4, y + size / 8, 2,
                           text_col);
}