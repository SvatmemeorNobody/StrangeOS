#ifndef TLS_H
#define TLS_H

#include "../net.h"

int  tls_connect(UINT32 ip, UINT16 port, const char *hostname);
int  tls_write(int h, const void *data, int len);
int  tls_read(int h, void *buf, int max);
void tls_close(int h);

 
int  tls_last_error(void);

#endif
