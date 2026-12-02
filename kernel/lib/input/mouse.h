#ifndef MOUSE_H
#define MOUSE_H

#include "../efi.h"

typedef struct {
    int x, y;
    int left_down,   left_pressed,   left_released;
    int right_down,  right_pressed,  right_released;
    int middle_down, middle_pressed, middle_released;
    int moved;
     
    int wheel, hwheel;
} MouseState;

int  mouse_init(void);
int  mouse_available(void);
void mouse_clamp(int w, int h);
void mouse_set_pos(int x, int y);
void mouse_poll(MouseState *out);

#endif
