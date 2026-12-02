#ifndef WM_H
#define WM_H

#include "../apps/app.h"
#include "../lib/efi.h"

void    wm_init(void);
int     wm_count(void);
Window *wm_at(int idx);
Window *wm_focused(void);
Window *wm_top_at(int x, int y);

Window *wm_create(const App *app);
void    wm_close(Window *w);
void    wm_close_all(void);
void    wm_bring_to_front(Window *w);
void    wm_minimize(Window *w);
void    wm_restore(Window *w);

void    wm_draw_all(void);
void wm_handle_hover(int x, int y);

int     wm_handle_left_press(int x, int y);
int     wm_handle_left_release(int x, int y);
int     wm_handle_middle_press(int x, int y);
int     wm_handle_right_press(int x, int y);
int     wm_handle_move(int x, int y);
 
int     wm_handle_wheel(int x, int y, int dy, int dx);
int     wm_handle_key(EFI_INPUT_KEY *key);

int     wm_is_dragging(void);

#endif
