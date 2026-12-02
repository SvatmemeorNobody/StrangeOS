#ifndef PS2_H
#define PS2_H

#include "../lib/efi.h"

void ps2_init(void);

 
int  ps2_kbd_poll(void);

 
void ps2_kbd_irq(void);

 
int  ps2_kbd_dropped(void);

 
int  ps2_mouse_poll(int *dx, int *dy, int *btn);

 
int  ps2_mouse_wheel_take(int *dy, int *dx);

 
int  ps2_mouse_type(void);

 
void ps2_mouse_enable(int on);

#endif
