#ifndef CC_UNISTD_H
#define CC_UNISTD_H
#include <stddef.h>
typedef long ssize_t;
int    close(int fd);
ssize_t read(int fd, void *buf, size_t n);
ssize_t write(int fd, const void *buf, size_t n);
int    unlink(const char *path);
#endif
