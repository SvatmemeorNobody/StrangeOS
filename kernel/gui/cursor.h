#ifndef CURSOR_H
#define CURSOR_H

void cursor_init(void);
void cursor_draw(int x, int y);
 
void cursor_click(int x, int y);
 
void cursor_tick(void);
 
int  cursor_active(void);

#endif
