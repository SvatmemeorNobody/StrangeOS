#ifndef LIBC_STDLIB_H
#define LIBC_STDLIB_H

#include "stddef.h"

void  abort(void) __attribute__((noreturn));
int   abs(int v);
int   atoi(const char *s);

#endif
