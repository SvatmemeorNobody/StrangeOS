 

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#include "include/stdio.h"
#include "include/stdlib.h"
#include "include/string.h"
#include "include/ctype.h"
#include "include/errno.h"
#include "include/assert.h"
#include "include/time.h"
#include "include/unistd.h"
#include "include/libgen.h"
#include "include/sys/stat.h"
#include "include/glob.h"

 
#include "../lib/sysapi.h"

int errno = 0;

 

typedef struct {
    uint64_t magic;
    uint64_t size;
} MemHdr;

#define MEM_MAGIC 0x5A17C0DE5A17C0DEULL

void *malloc(size_t n) {
    MemHdr *h = (MemHdr *)SYS->malloc((uint64_t)n + sizeof(MemHdr));
    if (!h) return NULL;
    h->magic = MEM_MAGIC;
    h->size = (uint64_t)n;
    return (void *)(h + 1);
}

void *calloc(size_t n, size_t size) {
    size_t total = n * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void free(void *p) {
    if (!p) return;
    MemHdr *h = ((MemHdr *)p) - 1;
    if (h->magic != MEM_MAGIC) return;       
    h->magic = 0;
    SYS->free(h);
}

void *realloc(void *p, size_t n) {
    if (!p) return malloc(n);
    if (n == 0) { free(p); return NULL; }
    MemHdr *h = ((MemHdr *)p) - 1;
    if (h->magic != MEM_MAGIC) return NULL;
    void *np = malloc(n);
    if (!np) return NULL;
    size_t old = (size_t)h->size;
    memcpy(np, p, old < n ? old : n);
    free(p);
    return np;
}

 

void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    for (size_t i = 0; i < n; i++) dd[i] = ss[i];
    return d;
}

void *memmove(void *d, const void *s, size_t n) {
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    if (dd == ss || n == 0) return d;
    if (dd < ss) { for (size_t i = 0; i < n; i++) dd[i] = ss[i]; }
    else { for (size_t i = n; i > 0; i--) dd[i - 1] = ss[i - 1]; }
    return d;
}

void *memset(void *d, int c, size_t n) {
    unsigned char *dd = (unsigned char *)d;
    for (size_t i = 0; i < n; i++) dd[i] = (unsigned char)c;
    return d;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    }
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x != y) return (int)x - (int)y;
        if (!x) break;
    }
    return 0;
}

char *strcpy(char *d, const char *s) {
    char *r = d;
    while ((*d++ = *s++)) {}
    return r;
}

char *strncpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}

char *strcat(char *d, const char *s) {
    char *r = d;
    while (*d) d++;
    while ((*d++ = *s++)) {}
    return r;
}

char *strchr(const char *s, int c) {
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strrchr(const char *s, int c) {
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c) last = s;
        if (!*s) break;
    }
    return (char *)last;
}

char *strstr(const char *hay, const char *needle) {
    if (!*needle) return (char *)hay;
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
        if (strncmp(hay, needle, nl) == 0) return (char *)hay;
    }
    return NULL;
}

char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

char *strndup(const char *s, size_t n) {
    size_t l = 0;
    while (l < n && s[l]) l++;
    char *p = (char *)malloc(l + 1);
    if (!p) return NULL;
    memcpy(p, s, l);
    p[l] = 0;
    return p;
}

int strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y) return x - y;
        a++; b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y) return x - y;
        if (!x) break;
    }
    return 0;
}

void bzero(void *p, size_t n) { memset(p, 0, n); }

 

int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isprint(int c) { return c >= 0x20 && c < 0x7F; }
int iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7F; }
int ispunct(int c) { return isprint(c) && !isalnum(c) && c != ' '; }
int isgraph(int c) { return c > 0x20 && c < 0x7F; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }
int toupper(int c) { return islower(c) ? c - 32 : c; }

 

#define ATEXIT_MAX 8
static void (*g_atexit[ATEXIT_MAX])(void);
static int g_atexit_n;

int atexit(void (*fn)(void)) {
    if (g_atexit_n >= ATEXIT_MAX) return -1;
    g_atexit[g_atexit_n++] = fn;
    return 0;
}

void exit(int code) __attribute__((noreturn));

void exit(int code) {
    (void)code;
    for (int i = g_atexit_n - 1; i >= 0; i--) g_atexit[i]();
    SYS->prog_exit();
    for (;;) {}
}

int atoi(const char *s) {
    int sign = 1;
    while (isspace((unsigned char)*s)) s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') s++;
    int v = 0;
    while (isdigit((unsigned char)*s)) v = v * 10 + (*s++ - '0');
    return sign * v;
}

static int digit_value(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}

unsigned long strtoul(const char *s, char **end, int base) {
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') { base = 8; s++; }
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }
    unsigned long v = 0;
    for (;;) {
        int d = digit_value((unsigned char)*s);
        if (d < 0 || d >= base) break;
        v = v * (unsigned long)base + (unsigned long)d;
        s++;
    }
    if (end) *end = (char *)s;
    return neg ? (unsigned long)(-(long)v) : v;
}

long strtol(const char *s, char **end, int base) {
    return (long)strtoul(s, end, base);
}

long long strtoll(const char *s, char **end, int base) {
    return (long long)strtoul(s, end, base);
}

unsigned long long strtoull(const char *s, char **end, int base) {
    return (unsigned long long)strtoul(s, end, base);
}

char *getenv(const char *name) { (void)name; return NULL; }

 
char *strerror(int e) {
    switch (e) {
    case 0:         return "success";
    case EPERM:     return "operation not permitted";
    case ENOENT:    return "no such file or directory";
    case EIO:       return "input/output error";
    case ENOMEM:    return "out of memory";
    case EACCES:    return "permission denied";
    case EINVAL:    return "invalid argument";
    case ENOSPC:    return "no space left on device";
    case ERANGE:    return "numeric result out of range";
    case ST_EINVAL: return "invalid argument";
    case ST_ENOENT: return "no such file or directory";
    case ST_EIO:    return "input/output error";
    case ST_EBADF:  return "bad file descriptor";
    case ST_EFBIG:  return "file too large";
    case ST_ENOSPC: return "no space left on device";
    case ST_EMFILE: return "too many open files";
    case ST_EACCES: return "file not open for this direction";
    case ST_ENOTDIR:return "not a directory";
    default:        return "unknown error";
    }
}

 
long double strtold(const char *s, char **end) {
    (void)s;
    (void)end;
    fprintf(stderr, "cc: floating point is not supported by this target\n");
    exit(1);
}

int abs(int v) { return v < 0 ? -v : v; }

void qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *)) {
     
    unsigned char *b = (unsigned char *)base;
    for (size_t i = 1; i < n; i++) {
        for (size_t j = i; j > 0; j--) {
            unsigned char *x = b + (j - 1) * size;
            unsigned char *y = b + j * size;
            if (cmp(x, y) <= 0) break;
            for (size_t k = 0; k < size; k++) {
                unsigned char t = x[k]; x[k] = y[k]; y[k] = t;
            }
        }
    }
}

void *bsearch(const void *key, const void *base, size_t n, size_t size,
               int (*cmp)(const void *, const void *)) {
    const unsigned char *b = (const unsigned char *)base;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = cmp(key, b + mid * size);
        if (c == 0) return (void *)(b + mid * size);
        if (c < 0) hi = mid;
        else lo = mid + 1;
    }
    return NULL;
}

 

 
time_t time(time_t *t) {
    time_t now = 0;
    if (t) *t = now;
    return now;
}

struct tm *localtime(const time_t *t) {
    static struct tm tm;
    time_t v = t ? *t : 0;
     
    long days = (long)(v / 86400);
    long secs = (long)(v % 86400);
    tm.tm_sec = (int)(secs % 60);
    tm.tm_min = (int)((secs / 60) % 60);
    tm.tm_hour = (int)(secs / 3600);
    tm.tm_mday = 1;
    tm.tm_mon = 0;
    tm.tm_year = 70;
    tm.tm_wday = (int)((days + 4) % 7);
    tm.tm_yday = 0;
    tm.tm_isdst = 0;
    return &tm;
}

char *ctime_r(const time_t *t, char *buf) {
    struct tm *tm = localtime(t);
    const char *mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
     
    char *p = buf;
    const char *m = mon[tm->tm_mon % 12];
    for (int i = 0; i < 3; i++) *p++ = m[i];
    *p++ = ' ';
    *p++ = (char)('0' + (tm->tm_mday / 10) % 10);
    *p++ = (char)('0' + tm->tm_mday % 10);
    *p++ = ' ';
    *p++ = (char)('0' + (tm->tm_hour / 10) % 10);
    *p++ = (char)('0' + tm->tm_hour % 10);
    *p++ = ':';
    *p++ = (char)('0' + (tm->tm_min / 10) % 10);
    *p++ = (char)('0' + tm->tm_min % 10);
    *p++ = ':';
    *p++ = (char)('0' + (tm->tm_sec / 10) % 10);
    *p++ = (char)('0' + tm->tm_sec % 10);
    *p++ = ' ';
    *p++ = '1'; *p++ = '9'; *p++ = '7'; *p++ = '0';
    *p++ = '\n';
    *p = 0;
    return buf;
}

 

void __assert_fail(const char *expr, const char *file, int line) {
    fprintf(stderr, "assertion failed: %s at %s:%d\n", expr, file, line);
    exit(1);
}

 

int stat(const char *path, struct stat *st) {
    (void)path;
    if (!st) return -1;
    st->st_size = 0;
    st->st_mtime = 0;
    st->st_mode = 0;
    return 0;
}

int glob(const char *pattern, int flags, int (*errfunc)(const char *, int),
         glob_t *pglob) {
    (void)pattern; (void)flags; (void)errfunc; (void)pglob;
    return GLOB_NOMATCH;
}

char *basename(char *path) {
    char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

char *dirname(char *path) {
    char *slash = strrchr(path, '/');
    if (!slash) return ".";
    if (slash == path) return "/";
    *slash = 0;
    return path;
}

 

#define CONSOLE_FD (-2)

struct FILE {
    int      fd;           
    int      writable;
    int      owned;
    long     pos;
    unsigned char *buf;   /* memory stream */
    size_t   cap;
    size_t   len;
     
    char   **out_buf;
    size_t  *out_len;
};

static FILE g_stdout_file = { CONSOLE_FD, 1, 0, 0, NULL, 0, 0, NULL, NULL };
static FILE g_stderr_file = { CONSOLE_FD, 1, 0, 0, NULL, 0, 0, NULL, NULL };
static FILE g_stdin_file  = { -1, 0, 0, 0, NULL, 0, 0, NULL, NULL };

FILE *stdin  = &g_stdin_file;
FILE *stdout = &g_stdout_file;
FILE *stderr = &g_stderr_file;

FILE *fmemopen(void *buf, size_t cap) {
    FILE *f = (FILE *)calloc(1, sizeof(FILE));
    if (!f) return NULL;
    f->fd = -1;
    f->writable = 1;
    f->buf = (unsigned char *)buf;
    f->cap = cap;
    f->len = 0;
    return f;
}

 
FILE *open_memstream(char **buf, size_t *len) {
    FILE *f = (FILE *)calloc(1, sizeof(FILE));
    if (!f) return NULL;
    f->fd = -1;
    f->writable = 1;
    f->cap = 4096;
    f->buf = (unsigned char *)malloc(f->cap);
    if (!f->buf) { free(f); return NULL; }
    f->out_buf = buf;
    f->out_len = len;
    return f;
}

char *fmemdata(FILE *f, size_t *len) {
    if (len) *len = f->len;
    return (char *)f->buf;
}

FILE *fopen(const char *path, const char *mode) {
    int wr = 0;
    if (mode && mode[0] == 'w') wr = 1;
    else if (mode && mode[0] == 'a') wr = 1;
    else if (mode && mode[0] == 'r') wr = 0;
    else return NULL;

    int flags = wr ? (ST_WRITE | ST_APPEND) : ST_READ;
    int fd = SYS->open(path, flags);
    if (fd < 0) { errno = ENOENT; return NULL; }

    FILE *f = (FILE *)calloc(1, sizeof(FILE));
    if (!f) { SYS->close(fd); return NULL; }
    f->fd = fd;
    f->writable = wr;
    f->owned = 1;
    f->pos = 0;
    return f;
}

int fclose(FILE *f) {
    if (!f) return EOF;
    if (f->owned && f->fd >= 0) SYS->close(f->fd);
     
    if (f != stdin && f != stdout && f != stderr) free(f);
    return 0;
}

size_t fread(void *p, size_t size, size_t n, FILE *f) {
    if (!f || !size || !n) return 0;
    if (f->fd == CONSOLE_FD) return 0;

    if (f->fd < 0) {                 /* memory stream */
        size_t avail = f->len - (size_t)f->pos;
        size_t want = size * n;
        if (avail < want) want = avail;
        memcpy(p, f->buf + f->pos, want);
        f->pos += (long)want;
        return want / size;
    }

    size_t got = 0;
    unsigned char *dst = (unsigned char *)p;
    while (got < n) {
        int r = SYS->read(f->fd, dst + got * size, (uint32_t)size);
        if (r <= 0) break;
        got += (size_t)r;
    }
    f->pos += (long)(got * size);
    return got;
}

size_t fwrite(const void *p, size_t size, size_t n, FILE *f) {
    if (!f || !size || !n) return 0;
    size_t bytes = size * n;

    if (f->fd == CONSOLE_FD) {
         
        char tmp[1024];
        size_t done = 0;
        while (done < bytes) {
            size_t chunk = bytes - done;
            if (chunk > sizeof(tmp) - 1) chunk = sizeof(tmp) - 1;
            memcpy(tmp, (const unsigned char *)p + done, chunk);
            tmp[chunk] = 0;
            SYS->puts(tmp);
            done += chunk;
        }
        return n;
    }

    if (f->fd < 0) {                 /* memory stream */
        if (f->out_buf) {
             
            if (f->len + bytes > f->cap) {
                size_t nc = f->cap ? f->cap : 4096;
                while (nc < f->len + bytes) nc *= 2;
                unsigned char *nb = (unsigned char *)realloc(f->buf, nc);
                if (!nb) return 0;
                f->buf = nb;
                f->cap = nc;
            }
        } else if (f->len + bytes > f->cap) {
            return 0;                /* fixed-size stream: no room */
        }
        memcpy(f->buf + f->len, p, bytes);
        f->len += bytes;
        f->pos = (long)f->len;
        return n;
    }

    int w = SYS->write(f->fd, p, (uint32_t)bytes);
    if (w < 0) return 0;
    f->pos += w;
    return (size_t)w / size;
}

int fseek(FILE *f, long off, int whence) {
    if (!f) return -1;
    if (f->fd == CONSOLE_FD) return -1;
    long target;
    if (whence == SEEK_SET) target = off;
    else if (whence == SEEK_CUR) target = f->pos + off;
    else target = f->pos + off;       
    if (f->fd < 0) {
        if (target < 0) return -1;
        f->pos = target;
        return 0;
    }
    if (SYS->seek(f->fd, (int64_t)target) < 0) return -1;
    f->pos = target;
    return 0;
}

long ftell(FILE *f) { return f ? f->pos : -1; }

int fgetc(FILE *f) {
    unsigned char c;
    if (!f) return EOF;
    if (f->fd < 0) {
        if ((size_t)f->pos >= f->len) return EOF;
        return f->buf[f->pos++];
    }
    if (SYS->read(f->fd, &c, 1) != 1) return EOF;
    f->pos++;
    return (int)c;
}

int fputc(int c, FILE *f) {
    unsigned char b = (unsigned char)c;
    if (!f) return EOF;
    if (fwrite(&b, 1, 1, f) != 1) return EOF;
    return (int)c;
}

int fputs(const char *s, FILE *f) {
    size_t n = strlen(s);
    if (fwrite(s, 1, n, f) != n) return EOF;
    return (int)n;
}

int fflush(FILE *f) {
     
    if (f && f->out_buf) {
        *f->out_buf = (char *)f->buf;
        if (f->out_len) *f->out_len = f->len;
    }
    return 0;
}

 

typedef struct {
    char  *buf;
    size_t cap;      /* including the NUL */
    size_t len;       
} Sink;

static void sink_putc(Sink *s, char c) {
    if (s->cap && s->len + 1 < s->cap) s->buf[s->len] = c;
    s->len++;
}

static void sink_puts(Sink *s, const char *p, int n) {
    for (int i = 0; i < n; i++) sink_putc(s, p[i]);
}

static void sink_pad(Sink *s, char c, int n) {
    for (int i = 0; i < n; i++) sink_putc(s, c);
}

static int utoa_buf(uint64_t v, int base, int upper, char *out) {
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[72];
    int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v && n < (int)sizeof(tmp)) { tmp[n++] = dig[v % (uint64_t)base]; v /= (uint64_t)base; }
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
    return n;
}

 
static int vformat(Sink *s, const char *fmt, va_list ap) {
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { sink_putc(s, *p); continue; }
        p++;
        if (*p == '%') { sink_putc(s, '%'); continue; }

        int left = 0, zero = 0, plus = 0, space = 0;
        for (;; p++) {
            if (*p == '-') left = 1;
            else if (*p == '0') zero = 1;
            else if (*p == '+') plus = 1;
            else if (*p == ' ') space = 1;
            else break;
        }

        int width = 0;
        if (*p == '*') { width = va_arg(ap, int); p++; if (width < 0) { left = 1; width = -width; } }
        else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');

        int prec = -1;
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') { prec = va_arg(ap, int); p++; }
            else while (*p >= '0' && *p <= '9') prec = prec * 10 + (*p++ - '0');
        }

        int lmod = 0;    
        for (;;) {
            if (*p == 'l') { lmod = (lmod == 1) ? 2 : 1; p++; }
            else if (*p == 'z') { lmod = 3; p++; }
            else if (*p == 'j') { lmod = 2; p++; }
            else if (*p == 'h') { lmod = (lmod == 4) ? 5 : 4; p++; }
            else break;
        }

        char conv = *p;
        char num[80];
        int neg = 0;
        uint64_t uval = 0;
        int slen = 0;
        char sign = 0;

        switch (conv) {
        case 'd': case 'i': {
            int64_t v;
            if (lmod == 1 || lmod == 2) v = va_arg(ap, int64_t);
            else if (lmod == 3) v = (int64_t)va_arg(ap, size_t);
            else v = va_arg(ap, int);
            if (v < 0) { neg = 1; uval = (uint64_t)(-v); } else uval = (uint64_t)v;
            if (neg) sign = '-';
            else if (plus) sign = '+';
            else if (space) sign = ' ';
            slen = utoa_buf(uval, 10, 0, num);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            uint64_t v;
            if (lmod == 1 || lmod == 2) v = va_arg(ap, uint64_t);
            else if (lmod == 3) v = (uint64_t)va_arg(ap, size_t);
            else if (lmod == 4) v = (uint64_t)(unsigned short)va_arg(ap, unsigned int);
            else if (lmod == 5) v = (uint64_t)(unsigned char)va_arg(ap, unsigned int);
            else v = (uint64_t)va_arg(ap, unsigned int);
            int base = (conv == 'u') ? 10 : (conv == 'o' ? 8 : 16);
            slen = utoa_buf(v, base, conv == 'X', num);
            break;
        }
        case 'p': {
            void *v = va_arg(ap, void *);
            num[0] = '0'; num[1] = 'x';
            slen = 2 + utoa_buf((uint64_t)(uintptr_t)v, 16, 0, num + 2);
            break;
        }
        case 'c': {
            num[0] = (char)va_arg(ap, int);
            num[1] = 0;
            slen = 1;
            break;
        }
        case 's': {
            const char *v = va_arg(ap, const char *);
            if (!v) v = "(null)";
            int n = 0;
            while (v[n] && (prec < 0 || n < prec)) n++;
            sink_puts(s, v, n);
            slen = -1;                /* already written */
            break;
        }
        default:
            sink_putc(s, '%');
            sink_putc(s, conv);
            continue;
        }

        if (slen < 0) continue;

        int zeros = 0;
        if (prec >= 0 && prec > slen) zeros = prec - slen;

        int total = slen + zeros + (sign ? 1 : 0);
        int pad = width > total ? width - total : 0;

        if (!left && !(zero && prec < 0)) sink_pad(s, ' ', pad);
        if (sign) sink_putc(s, sign);
        if (!left && zero && prec < 0) sink_pad(s, '0', pad);
        sink_pad(s, '0', zeros);
        sink_puts(s, num, slen);
        if (left) sink_pad(s, ' ', pad);
    }

    if (s->cap) s->buf[s->len < s->cap ? s->len : s->cap - 1] = 0;
    return (int)s->len;
}

int vfprintf(FILE *f, const char *fmt, va_list ap) {
    char tmp[4096];
    Sink s = { tmp, sizeof(tmp), 0 };
    int n = vformat(&s, fmt, ap);
    if (n < 0) return n;
    size_t wrote = (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1;
    fwrite(tmp, 1, wrote, f);
    return n;
}

int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    Sink s = { buf, n, 0 };
    return vformat(&s, fmt, ap);
}

int vsprintf(char *buf, const char *fmt, va_list ap) {
    return vsnprintf(buf, (size_t)-1, fmt, ap);
}

int fprintf(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}

int printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, (size_t)-1, fmt, ap);
    va_end(ap);
    return n;
}

int snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

 

int close(int fd) { return SYS->close(fd); }

ssize_t read(int fd, void *buf, size_t n) { return SYS->read(fd, buf, (uint32_t)n); }

ssize_t write(int fd, const void *buf, size_t n) { return SYS->write(fd, buf, (uint32_t)n); }

int unlink(const char *path) { return SYS->unlink(path); }
