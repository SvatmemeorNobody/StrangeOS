#ifndef LOGO_H
#define LOGO_H

#include "../lib/efi.h"

 

 
void logo_draw(int cx, int cy, int size, UINT32 mark, UINT32 bg);

 
void logo_draw_tile(int cx, int cy, int size,
                    UINT32 plate, UINT32 mark, UINT32 accent);

 
void logo_wordmark(int x, int y, int size, UINT32 mark_col, UINT32 text_col);

#endif