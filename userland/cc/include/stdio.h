 
#ifndef CC_STDIO_H
#define CC_STDIO_H

#include <stddef.h>
#include <stdarg.h>

typedef struct FILE FILE;

#define EOF (-1)
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

FILE   *fopen(const char *path, const char *mode);
int     fclose(FILE *f);
size_t  fread(void *p, size_t size, size_t n, FILE *f);
size_t  fwrite(const void *p, size_t size, size_t n, FILE *f);
int     fseek(FILE *f, long off, int whence);
long    ftell(FILE *f);
int     fgetc(FILE *f);
int     fputc(int c, FILE *f);
int     fputs(const char *s, FILE *f);
int     fprintf(FILE *f, const char *fmt, ...);
int     printf(const char *fmt, ...);
int     sprintf(char *buf, const char *fmt, ...);
int     snprintf(char *buf, size_t n, const char *fmt, ...);
int     vfprintf(FILE *f, const char *fmt, va_list ap);
int     vprintf(const char *fmt, va_list ap);
int     vsprintf(char *buf, const char *fmt, va_list ap);
int     vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int     fflush(FILE *f);

/* Memory-backed streams: the compiler's code generator emits assembly text
 * into one of these and never touches the disk for it. */
FILE   *fmemopen(void *buf, size_t cap);
char   *fmemdata(FILE *f, size_t *len);
 
FILE   *open_memstream(char **buf, size_t *len);

extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

#endif
