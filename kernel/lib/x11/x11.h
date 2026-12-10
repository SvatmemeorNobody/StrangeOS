#ifndef X11SRV_H
#define X11SRV_H

#include "../../lib/efi.h"

void x11_init(void);
int  x11_active(void);
int  x11_client_connect(void);
int  x11_create_window(int x, int y, int w, int h, const char *title);
int  x11_client_feed(int client, const void *buf, int len);
int  x11_client_poll(int client, void *buf, int max);
void x11_pump(void);
void x11_set_blocking(int on);
void x11_reset(void);

#endif
