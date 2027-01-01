#ifndef GFX_H
#define GFX_H

#include "../efi.h"

/* ---- lifecycle ---- */
void   gfx_init(void);
/* Push a user buffer of pixels to the screen.

   A ring 3 program CANNOT be handed the framebuffer pointer to write into:
   the framebuffer is physical memory well above SELF_USER_LIMIT, so a store
   there is a #PF no matter what the SysTable says. (It was measured: base
   0xc0000000, user window ending at 0x50000000, err=0x7 on the first pixel.)
   So the copy happens on this side, where the framebuffer is reachable.

   `stride` is in PIXELS and is the SOURCE's row pitch. The destination pitch
   is g_stride and is deliberately not the caller's problem -- GOP pads rows
   and a program that assumed stride == w would shear on a real display. */
int    gfx_upload(void *src, int w, int h, int stride);

void   gfx_set_buffers(void *wall_buf, void *work_buf, UINTN size);
/* Redirect all primitives into a caller-owned surface (w*h*4, packed, stride=w).
 * gfx_width()/gfx_height() report the surface size while active. */
void   gfx_target_set(void *fb, int w, int h);
void   gfx_target_clear(void);

/* ---- frame ops ---- */
void   gfx_begin(void);       
void   gfx_snapshot(void);    
void   gfx_present(void);    /* work -> hw    (blit to screen)              */

/* ---- threading ---- */
void   gfx_lock(void);
void   gfx_unlock(void);

 
void   gfx_blit(const UINT32 *src, int sx, int sy,
                int dx, int dy, int w, int h);

/* ---- queries ---- */
int    gfx_width(void);
void   gfx_set_clip(int x, int y, int w, int h);
void   gfx_clear_clip(void);
int    gfx_height(void);

/* ---- primitives ---- */
void   gfx_put_pixel(int x, int y, UINT32 color);
UINT32 gfx_get_pixel(int x, int y);
void   gfx_blend_pixel(int x, int y, UINT32 color, int alpha);

void   gfx_fill_screen(UINT32 color);
void   gfx_fill_rect(int x, int y, int w, int h, UINT32 color);
void   gfx_draw_rect(int x, int y, int w, int h, UINT32 color);
void   gfx_fill_circle(int cx, int cy, int r, UINT32 color);
void   gfx_draw_circle(int cx, int cy, int r, UINT32 color);
void   gfx_fill_ellipse(int cx, int cy, int rx, int ry, UINT32 color);
void   gfx_fill_ellipse_blend(int cx, int cy, int rx, int ry,
                              UINT32 color, int alpha);
void   gfx_fill_rounded_rect(int x, int y, int w, int h, int r,
                             UINT32 color);

/* ---- regions ---- */
void   gfx_save_region(int x, int y, int w, int h, UINT32 *buf);
void   gfx_restore_region(int x, int y, int w, int h, const UINT32 *buf);

 
void   gfx_blend_region(int x, int y, int w, int h,
                        const UINT32 *behind, int alpha);

 
void   gfx_scroll_up(int y, int height, int lines);

/* ---- text ---- */
void   gfx_draw_char(char c, int x, int y, UINT32 color);
void   gfx_draw_char_scaled(char c, int x, int y, int scale, UINT32 color);
void   gfx_draw_string(const char *s, int x, int y, UINT32 color);
void   gfx_draw_string_scaled(const char *s, int x, int y, int scale,
                              UINT32 color);
int    gfx_string_width(const char *s, int scale);

#define RGB(r, g, b) ((UINT32)((b) | ((g) << 8) | ((r) << 16)))

#endif
