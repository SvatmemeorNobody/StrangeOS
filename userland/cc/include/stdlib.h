 
#ifndef CC_STDLIB_H
#define CC_STDLIB_H

#include <stddef.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

void   *malloc(size_t n);
void   *calloc(size_t n, size_t size);
void   *realloc(void *p, size_t n);
void    free(void *p);
void    exit(int code) __attribute__((noreturn));
int     atexit(void (*fn)(void));
int     atoi(const char *s);
long    strtol(const char *s, char **end, int base);
unsigned long strtoul(const char *s, char **end, int base);
long long strtoll(const char *s, char **end, int base);
unsigned long long strtoull(const char *s, char **end, int base);
char   *getenv(const char *name);
 
char   *strerror(int errnum);
 
long double strtold(const char *s, char **end);
int     abs(int v);
void    qsort(void *base, size_t n, size_t size,
               int (*cmp)(const void *, const void *));
void   *bsearch(const void *key, const void *base, size_t n, size_t size,
                int (*cmp)(const void *, const void *));

#endif
