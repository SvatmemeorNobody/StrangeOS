#ifndef DESKTOP_H
#define DESKTOP_H

#include "../lib/input/mouse.h"

void desktop_run(void);
/* Lightweight frame pump for blocking contexts (LEmu/X11). Keeps mouse,
 * cursor, and WM rendering alive without stealing keyboard from X11. */
void desktop_pump_blocking(void);
void desktop_pump_blocking_nopoll(void);
MouseState *desktop_mouse_state(void);
int desktop_has_mouse(void);

#endif
