#ifndef FBCON_H
#define FBCON_H

#include "../efi.h"

void fbcon_init(void);
 
int  fbcon_headless(void);
void fbcon_clear(void);
void fbcon_putc(char c);
void fbcon_puts(const char *s);
void fbcon_set_color(UINT32 fg, UINT32 bg);

 
void fbcon_flush(void);

 
extern UINT32 g_com1_dropped;

/* Rate-limited present for a caller's main loop. Cheap when nothing has
 * changed. Call it once per frame or per idle iteration. */
void fbcon_tick(void);

 
void klog_group(const char *name);

 
void klog_indent(int up);

 
void klog_summary(const char *what, int count);

 
void fbcon_set_mirror(int on);

 
void fbcon_dbg(const char *s);
void fbcon_dbg_ch(char c);

#endif
