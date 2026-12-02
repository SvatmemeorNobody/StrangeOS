#ifndef LIBSTRANGE_H
#define LIBSTRANGE_H

#include "sysapi.h"

 
extern char *g_argv[8];

 
static inline uint64_t st_dyn_bind(const char *name) { return SYS->dyn_bind(name); }

 
static inline void st_exit(void) { SYS->prog_exit(); }

/* Wait, in milliseconds. */
static inline void st_delay(uint32_t ms) { SYS->delay(ms); }

 
static inline int st_poll_key(EFI_INPUT_KEY *k, uint32_t ms) {
    uint64_t hz = SYS->tsc_hz();
    if (hz == 0) hz = 1000000000ULL;
    uint64_t end = SYS->tsc() + ((uint64_t)ms * hz) / 1000ULL;
    for (;;) {
        if (SYS->read_key(k) == 0) return 1;
        if (SYS->tsc() >= end) return 0;
    }
}

 

 
static inline int st_dns(const char *host, UINT32 *out_ip) {
    return SYS->net_dns(host, out_ip);
}

 
static inline int st_http_get(const char *url, void *buf, int cap) {
    return SYS->http_get(url, buf, cap, 0);
}

 

#define RGB(r,g,b) ((uint32_t)((b)|((g)<<8)|((r)<<16)))

/* --- file I/O ---
 *
 * Handles are small non-negative ints (0..7) and every call returns one of the
 * codes below; a negative return is always an error. A file is limited to
 * 64 KB, and there are 8 handles open at once -- both are kernel-side
 * constants (SELF_FS_SLOT, SELF_MAX_HANDLES in kernel/exec/self.c).
 *
 * Paths are root-relative and at most one directory deep: "cache.db" and
 * "/cache.db" are the same file, "cache/x" means "x inside the cache
 * directory", and "a/b/c", ".", ".." and "" are all rejected. A leading '/'
 * is optional; there is no other way out of the root. Names are stored 8.3 by
 * the FAT32 driver, so a longer name is truncated and can collide.
 */

 
static inline const char *st_strerror(int e) {
    switch (e) {
        case ST_OK:      return "ok";
        case ST_EINVAL:  return "bad argument";
        case ST_ENOENT:  return "no such file";
        case ST_EIO:     return "disk error";
        case ST_EBADF:   return "bad handle";
        case ST_EFBIG:   return "file too big";
        case ST_ENOSPC:  return "out of space";
        case ST_EMFILE:  return "too many open files";
        case ST_EACCES:  return "not open for this";
        case ST_ENOTDIR: return "not a directory";
        default:         return "unknown error";
    }
}

int      st_open (const char *path, int flags);
int      st_read (int h, void *buf, uint32_t len);
int      st_write(int h, const void *buf, uint32_t len);
int      st_close(int h);
int64_t  st_seek (int h, int64_t off);
int      st_mkdir (const char *path);
int      st_unlink(const char *path);
 
char    *st_gets (int h, char *dst, uint32_t max);
 
int      fgetc   (int h);
 
int      st_zero (int h, uint32_t len);

 
int      st_score_load(const char *tag);
int      st_score_save(const char *tag, int value);

 
typedef struct {
    const char *label;
    int        *value;      /* read AND written in place */
    int         min, max;   /* inclusive */
    int         step;        
    const char *suffix;      
    const char *choices[8];  
} Setting;

#define ST_MENU_QUIT 0x10000    

 
int      st_menu(const char *title, Setting *rows, int n, int *sel);

 
#ifndef LIBC_STRING_DECLS
#define LIBC_STRING_DECLS 1
void   *memcpy(void *d, const void *s, uint64_t n);
void   *memmove(void *d, const void *s, uint64_t n);
void   *memset(void *d, int c, uint64_t n);
int     memcmp(const void *a, const void *b, uint64_t n);
uint64_t strlen(const char *s);
int     strcmp(const char *a, const char *b);
char   *strcpy(char *d, const char *s);
char   *strncpy(char *d, const char *s, uint64_t n);
#endif
char   *strchr(const char *s, int c);
char   *strstr(const char *hay, const char *needle);
int     atoi(const char *s);
 
char   *itoa(int64_t v, char *dst, int base);
int     printf(const char *fmt, ...);
void    putc(char c);
void    puts(const char *s);

/* Key wait helper */
void    wait_key(void);

 
static inline int st_putchar(int c)      { return SYS->term_putchar(c); }
static inline int st_getchar(void)       { return SYS->term_getchar(); }
static inline int st_readline(char *buf, int max) { return SYS->term_readline(buf, max); }
static inline int st_kbhit(void)         { return SYS->term_kbhit(); }

 
#define ST_SND_BOUNCE  0
#define ST_SND_SCORE   1
#define ST_SND_PICKUP  2
#define ST_SND_DIE     3
#define ST_SND_CLEAR   4
#define ST_SND_LOCK    5
#define ST_SND_BEEP    6
#define ST_SND_HIT     7
void st_sound(int kind);

 
typedef struct {
    int type;
    int scan;
    int unicode;
    int mx, my;
    int buttons;
    int param;
} StWinEvent;

#define ST_WIN_NONE   0
#define ST_WIN_KEY    1
#define ST_WIN_MOUSE  2
#define ST_WIN_CLOSE  3
#define ST_WIN_EXPOSE 4

static inline int st_win_open(const char *title, int w, int h) { return SYS->win_open(title, w, h); }
static inline int st_win_close(int h) { return SYS->win_close(h); }
static inline int st_win_poll(int h, StWinEvent *ev) { return SYS->win_poll_event(h, ev); }
static inline int st_win_size(int h, int *w, int *out_h) { return SYS->win_get_size(h, w, out_h); }
static inline void st_win_fill(int h, int x, int y, int w, int ht, uint32_t color) { SYS->win_fill_rect(h, x, y, w, ht, color); }
static inline void st_win_text(int h, int x, int y, const char *s, uint32_t color, int scale) { SYS->win_draw_string(h, x, y, s, color, scale); }
static inline void st_win_present(int h) { SYS->win_present(h); }
static inline int st_win_title(int h, const char *title) { return SYS->win_set_title(h, title); }

#endif
