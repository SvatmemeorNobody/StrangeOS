#ifndef SYSAPI_H
#define SYSAPI_H

 

#include <stdint.h>

 
typedef uint8_t  UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef uint64_t UINTN;

 
#ifndef EFI_INPUT_KEY_DEFINED
#define EFI_INPUT_KEY_DEFINED 1
typedef struct {
    uint16_t ScanCode;
    uint16_t UnicodeChar;
} EFI_INPUT_KEY;
#endif

 
#define SELF_MS_ABI __attribute__((ms_abi))

typedef struct {
    uint32_t version;
    void   (*SELF_MS_ABI puts)(const char *s);
    int    (*SELF_MS_ABI gfx_width)(void);
    int    (*SELF_MS_ABI gfx_height)(void);
    void   (*SELF_MS_ABI gfx_fill_rect)(int x, int y, int w, int h, uint32_t color);
    void   (*SELF_MS_ABI gfx_draw_string)(const char *s, int x, int y, uint32_t color);
    void   (*SELF_MS_ABI gfx_draw_string_scaled)(const char *s, int x, int y, int scale, uint32_t color);
    void   (*SELF_MS_ABI gfx_present)(void);
    uint64_t (*SELF_MS_ABI tsc)(void);
    uint64_t (*SELF_MS_ABI tsc_hz)(void);
    int    (*SELF_MS_ABI read_key)(EFI_INPUT_KEY *out);
    void  *(*SELF_MS_ABI malloc)(uint64_t size);
    void   (*SELF_MS_ABI free)(void *p);
     
    int    (*SELF_MS_ABI open)(const char *path, int flags);
    int    (*SELF_MS_ABI read)(int h, void *buf, uint32_t len);
    int    (*SELF_MS_ABI write)(int h, const void *buf, uint32_t len);
    int    (*SELF_MS_ABI close)(int h);
    int64_t (*SELF_MS_ABI seek)(int h, int64_t off);
    int    (*SELF_MS_ABI mkdir)(const char *path);
    int    (*SELF_MS_ABI unlink)(const char *path);
    /* Input and primitives the kernel always had but a .self could never
     * reach. Same append-only rule, same ms_abi requirement. */
    void   (*SELF_MS_ABI gfx_draw_rect)(int x, int y, int w, int h, uint32_t color);
    void   (*SELF_MS_ABI gfx_fill_circle)(int cx, int cy, int r, uint32_t color);
    int    (*SELF_MS_ABI mouse_x)(void);
    int    (*SELF_MS_ABI mouse_y)(void);
    uint32_t (*SELF_MS_ABI mouse_buttons)(void);
     
    void   (*SELF_MS_ABI gfx_draw_circle)(int cx, int cy, int r, uint32_t color);
    void   (*SELF_MS_ABI gfx_fill_ellipse)(int cx, int cy, int rx, int ry, uint32_t color);
    void   (*SELF_MS_ABI gfx_fill_rounded_rect)(int x, int y, int w, int h, int r, uint32_t color);
     
    int    (*SELF_MS_ABI spawn_next)(const char *path);
     
    int    (*SELF_MS_ABI audio_ready)(void);              /* 1 if a codec was found */
    int    (*SELF_MS_ABI audio_tone)(uint32_t hz, uint32_t ms, int shape);
    int    (*SELF_MS_ABI audio_play)(const void *pcm16_stereo, uint32_t bytes);
    int    (*SELF_MS_ABI audio_stop)(void);
    int    (*SELF_MS_ABI audio_volume)(int pct);
     
    void   (*SELF_MS_ABI prog_exit)(void);

     
    int    (*SELF_MS_ABI net_dns)(const char *host, UINT32 *out_ip);
    int    (*SELF_MS_ABI tcp_connect)(UINT32 ip, UINT16 port);
    int    (*SELF_MS_ABI tcp_send)(int h, const void *data, int len);
    int    (*SELF_MS_ABI tcp_recv)(int h, void *buf, int max, int timeout_ms);
    int    (*SELF_MS_ABI tcp_close)(int h);
    int    (*SELF_MS_ABI http_get)(const char *url, void *buf, int buf_len,
                                   int *out_len);

     
    void  *(*SELF_MS_ABI mmap)(void *addr, UINTN len, int prot, int flags);
    int    (*SELF_MS_ABI munmap)(void *addr, UINTN len);
    int    (*SELF_MS_ABI mprotect)(void *addr, UINTN len, int prot);

     
    uint64_t (*SELF_MS_ABI dyn_bind)(const char *name);

     
    int (*SELF_MS_ABI gfx_upload)(void *src, int w, int h, int stride);

     
    int  (*SELF_MS_ABI drv_register)(void *drv);
    int  (*SELF_MS_ABI drv_list)(void *out, int max);
    int  (*SELF_MS_ABI drv_probe)(int idx);
    int  (*SELF_MS_ABI drv_start)(int idx);
    int  (*SELF_MS_ABI drv_stop)(int idx);
    int  (*SELF_MS_ABI drv_ioctl)(int idx, UINT32 req, void *arg);
    void (*SELF_MS_ABI drv_fill)(void *drv);

     
    void (*SELF_MS_ABI delay)(uint32_t ms);

     
    int  (*SELF_MS_ABI get_argv)(void *out);
    int  (*SELF_MS_ABI set_argv)(void *in);

     
    int  (*SELF_MS_ABI input_inject)(int scancode);

     
    int  (*SELF_MS_ABI term_putchar)(int c);
    int  (*SELF_MS_ABI term_getchar)(void);
    int  (*SELF_MS_ABI term_readline)(char *buf, int max);
    int  (*SELF_MS_ABI term_kbhit)(void);

     
    int  (*SELF_MS_ABI win_open)(const char *title, int w, int h);
    int  (*SELF_MS_ABI win_close)(int h);
    int  (*SELF_MS_ABI win_poll_event)(int h, void *ev);
    int  (*SELF_MS_ABI win_get_size)(int h, int *w, int *h_out);
    void (*SELF_MS_ABI win_fill_rect)(int h, int x, int y, int w, int ht, UINT32 color);
    void (*SELF_MS_ABI win_draw_string)(int h, int x, int y, const char *s, UINT32 color, int scale);
    void (*SELF_MS_ABI win_present)(int h);
    int  (*SELF_MS_ABI win_set_title)(int h, const char *title);

    int  (*SELF_MS_ABI x11_connect)(void);
    int  (*SELF_MS_ABI x11_send)(int h, const void *buf, int len);
    int  (*SELF_MS_ABI x11_recv)(int h, void *buf, int max);

    UINT64 (*SELF_MS_ABI uptime_ms)(void);
    UINT32 (*SELF_MS_ABI mem_free_kb)(void);
} SysTable;

 
#define PROT_READ    1
#define PROT_WRITE   2
#define PROT_EXEC    4
#define MAP_PRIVATE  0x02
#define MAP_FIXED    0x10
#define MAP_ANONYMOUS 0x20

 
_Static_assert(sizeof(SysTable) == 0x250, "SysTable size drifted from the kernel");
_Static_assert(__builtin_offsetof(SysTable, dyn_bind)   == 0x160, "SysTable.dyn_bind offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_upload)  == 0x168, "SysTable.gfx_upload offset drifted");
_Static_assert(__builtin_offsetof(SysTable, drv_register)== 0x170, "SysTable.drv_register offset drifted");
_Static_assert(__builtin_offsetof(SysTable, drv_fill)    == 0x1A0, "SysTable.drv_fill offset drifted");
_Static_assert(__builtin_offsetof(SysTable, delay)      == 0x1A8, "SysTable.delay offset drifted");
_Static_assert(__builtin_offsetof(SysTable, get_argv)  == 0x1B0, "SysTable.get_argv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, set_argv)  == 0x1B8, "SysTable.set_argv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, input_inject) == 0x1C0, "SysTable.input_inject offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_putchar)  == 0x1C8, "SysTable.term_putchar offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_getchar)  == 0x1D0, "SysTable.term_getchar offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_readline) == 0x1D8, "SysTable.term_readline offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_kbhit)    == 0x1E0, "SysTable.term_kbhit offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_open)       == 0x1E8, "SysTable.win_open offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_close)      == 0x1F0, "SysTable.win_close offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_poll_event) == 0x1F8, "SysTable.win_poll_event offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_get_size)   == 0x200, "SysTable.win_get_size offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_fill_rect)  == 0x208, "SysTable.win_fill_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_draw_string)== 0x210, "SysTable.win_draw_string offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_present)    == 0x218, "SysTable.win_present offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_set_title)  == 0x220, "SysTable.win_set_title offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_ready) == 0xE8, "audio_ready offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_tone)  == 0xF0, "audio_tone offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_play)  == 0xF8, "audio_play offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_stop)  == 0x100, "audio_stop offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_volume)== 0x108, "audio_volume offset drifted");
_Static_assert(__builtin_offsetof(SysTable, prog_exit)     == 0x110, "prog_exit offset drifted");
_Static_assert(__builtin_offsetof(SysTable, puts)                == 0x08, "SysTable.puts offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_width)          == 0x10, "SysTable.gfx_width offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_height)         == 0x18, "SysTable.gfx_height offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_rect)      == 0x20, "SysTable.gfx_fill_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_draw_string)    == 0x28, "SysTable.gfx_draw_string offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_draw_string_scaled) == 0x30, "SysTable.gfx_draw_string_scaled offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_present)        == 0x38, "SysTable.gfx_present offset drifted");
_Static_assert(__builtin_offsetof(SysTable, tsc)                == 0x40, "SysTable.tsc offset drifted");
_Static_assert(__builtin_offsetof(SysTable, tsc_hz)             == 0x48, "SysTable.tsc_hz offset drifted");
_Static_assert(__builtin_offsetof(SysTable, read_key)           == 0x50, "SysTable.read_key offset drifted");
_Static_assert(__builtin_offsetof(SysTable, malloc)             == 0x58, "SysTable.malloc offset drifted");
_Static_assert(__builtin_offsetof(SysTable, free)               == 0x60, "SysTable.free offset drifted");
_Static_assert(__builtin_offsetof(SysTable, open)               == 0x68, "SysTable.open offset drifted");
_Static_assert(__builtin_offsetof(SysTable, read)               == 0x70, "SysTable.read offset drifted");
_Static_assert(__builtin_offsetof(SysTable, write)              == 0x78, "SysTable.write offset drifted");
_Static_assert(__builtin_offsetof(SysTable, close)              == 0x80, "SysTable.close offset drifted");
_Static_assert(__builtin_offsetof(SysTable, seek)               == 0x88, "SysTable.seek offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mkdir)              == 0x90, "SysTable.mkdir offset drifted");
_Static_assert(__builtin_offsetof(SysTable, unlink)             == 0x98, "SysTable.unlink offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_draw_rect)      == 0xA0, "SysTable.gfx_draw_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_circle)    == 0xA8, "SysTable.gfx_fill_circle offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mouse_x)            == 0xB0, "SysTable.mouse_x offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mouse_y)            == 0xB8, "SysTable.mouse_y offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mouse_buttons)      == 0xC0, "SysTable.mouse_buttons offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_draw_circle)    == 0xC8, "SysTable.gfx_draw_circle offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_ellipse)   == 0xD0, "SysTable.gfx_fill_ellipse offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_rounded_rect) == 0xD8, "SysTable.gfx_fill_rounded_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, spawn_next) == 0xE0, "SysTable.spawn_next offset drifted");
_Static_assert(__builtin_offsetof(SysTable, net_dns)     == 0x118, "SysTable.net_dns offset drifted");
_Static_assert(__builtin_offsetof(SysTable, tcp_connect) == 0x120, "SysTable.tcp_connect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, tcp_send)    == 0x128, "SysTable.tcp_send offset drifted");
_Static_assert(__builtin_offsetof(SysTable, tcp_recv)    == 0x130, "SysTable.tcp_recv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, tcp_close)   == 0x138, "SysTable.tcp_close offset drifted");
_Static_assert(__builtin_offsetof(SysTable, http_get)    == 0x140, "SysTable.http_get offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mmap)        == 0x148, "SysTable.mmap offset drifted");
_Static_assert(__builtin_offsetof(SysTable, drv_register)== 0x170, "SysTable.drv_register offset drifted");
_Static_assert(__builtin_offsetof(SysTable, drv_fill)    == 0x1A0, "SysTable.drv_fill offset drifted");
_Static_assert(__builtin_offsetof(SysTable, delay)      == 0x1A8, "SysTable.delay offset drifted");
_Static_assert(__builtin_offsetof(SysTable, get_argv)  == 0x1B0, "SysTable.get_argv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, set_argv)  == 0x1B8, "SysTable.set_argv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, munmap)      == 0x150, "SysTable.munmap offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mprotect)    == 0x158, "SysTable.mprotect offset drifted");

#define SYS ((SysTable *)0x50000000ULL)

#define ST_READ    0x1
#define ST_WRITE   0x2      
#define ST_APPEND  0x4      

#define ST_OK       0
#define ST_EINVAL  -1
#define ST_ENOENT  -2
#define ST_EIO     -3
#define ST_EBADF   -4
#define ST_EFBIG   -5
#define ST_ENOSPC  -6
#define ST_EMFILE  -7
#define ST_EACCES  -8
#define ST_ENOTDIR -9

#endif /* SYSAPI_H */
