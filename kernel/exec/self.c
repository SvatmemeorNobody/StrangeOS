#include "self.h"
#include "../cpu/gdt.h"
#include "../kernel.h"
#include "../cpu/cpu.h"
#include "../fs/fat32.h"
#include "../lib/console/fbcon.h"
#include "lib/dbg/dbg.h"
#include "lib/dynload/dynload.h"
#include "../lib/fsbrowse/fsbrowse.h"
#include "../lib/driver/driver.h"
#include "../lib/sysconfig/sysconf.h"
#include "../lib/x11/x11.h"
#include "../sched/thread.h"
#include "../cpu/pit.h"
#include "../lib/gfx/gfx.h"
#include "../mem/paging.h"
#include "../lib/input/mouse.h"
#include "../hw/hda.h"
#include "../net/net.h"
#include "../hw/kbd.h"

extern void self_call(void *entry, void *stack_top);
extern void self_user_kill(void);
extern void self_syscall_entry(void);
extern void self_exc_dispatch(void *frame, UINT16 cs);
extern void  *self_isr_table[32];
extern void *kmalloc(UINTN size);
extern void  kfree(void *p);
 
extern void self_call_ring0(void *entry, void *stack_top);
extern Fat32 *g_root_fs;
 
extern void isr_dispatch(CpuRegs *r);

/* ==============================================================
 * Windowed SELF host ("StrangeELF").
 *
 * A windowed program renders into a private offscreen surface and gets
 * its input from a queue filled by the host window.  It runs on its own
 * cooperative thread; s_delay()/s_present() yield so the desktop keeps
 * alive.  This is the safe mode: the program never touches the real
 * framebuffer or the global keyboard ring.
 * ============================================================== */
#define SELF_WIN_Q 64
typedef struct {
    int     active;          /* a windowed program is running */
    int     w, h;
    UINT32 *pix;             /* w*h packed */
    EFI_INPUT_KEY q[SELF_WIN_Q];
    int      qh, qt;
    int      close_req;      /* host asked the program to stop */
    int      done;           /* program returned/exited */
} SelfWindowHost;
static SelfWindowHost g_win;

void self_win_surface(UINT32 **pix, int *w, int *h) {
    *pix = g_win.pix; *w = g_win.w; *h = g_win.h;
}
int  self_win_done(void) { return g_win.done; }
int  self_win_active(void) { return g_win.active; }
void self_win_key(EFI_INPUT_KEY k) {
    if (!g_win.active) return;
    int next = (g_win.qt + 1) % SELF_WIN_Q;
    if (next == g_win.qh) return; /* full */
    g_win.q[g_win.qt] = k; g_win.qt = next;
}
void self_win_close(void) { g_win.close_req = 1; }

typedef struct {
    UINT32 version;
    void   (*puts)(const char *s);
    int    (*gfx_width)(void);
    int    (*gfx_height)(void);
    void   (*gfx_fill_rect)(int x, int y, int w, int h, UINT32 color);
    void   (*gfx_draw_string)(const char *s, int x, int y, UINT32 color);
    void   (*gfx_draw_string_scaled)(const char *s, int x, int y, int scale, UINT32 color);
    void   (*gfx_present)(void);
    UINT64 (*tsc)(void);
    UINT64 (*tsc_hz)(void);
    int    (*read_key)(EFI_INPUT_KEY *out);
    void  *(*malloc)(UINTN size);
    void   (*free)(void *p);
     
    int    (*open)(const char *path, int flags);
    int    (*read)(int h, void *buf, UINT32 len);
    int    (*write)(int h, const void *buf, UINT32 len);
    int    (*close)(int h);
    INT64  (*seek)(int h, INT64 off);
    int    (*mkdir)(const char *path);
    int    (*unlink)(const char *path);
    /* Input and primitives the kernel has always had but a .self could never
     * reach. Appended under the same rule as above. */
    void   (*gfx_draw_rect)(int x, int y, int w, int h, UINT32 color);
    void   (*gfx_fill_circle)(int cx, int cy, int r, UINT32 color);
    int    (*mouse_x)(void);
    int    (*mouse_y)(void);
    UINT32 (*mouse_buttons)(void);    
     
    void   (*gfx_draw_circle)(int cx, int cy, int r, UINT32 color);
    void   (*gfx_fill_ellipse)(int cx, int cy, int rx, int ry, UINT32 color);
    void   (*gfx_fill_rounded_rect)(int x, int y, int w, int h, int r, UINT32 color);
     
    int    (*spawn_next)(const char *path);
     
    int    (*audio_ready)(void);
    int    (*audio_tone)(UINT32 hz, UINT32 ms, int shape);
    int    (*audio_play)(const void *pcm16_stereo, UINT32 bytes);
    int    (*audio_stop)(void);
    int    (*audio_volume)(int pct);
     
    void   (*prog_exit)(void);
     
    int    (*net_dns)(const char *host, UINT32 *out_ip);      /* 0 = ok */
    int    (*tcp_connect)(UINT32 ip, UINT16 port);            /* >=0 handle, <0 error */
    int    (*tcp_send)(int h, const void *data, int len);
    int    (*tcp_recv)(int h, void *buf, int max, int timeout_ms);
    int    (*tcp_close)(int h);
     
    int    (*http_get)(const char *url, void *buf, int buf_len, int *out_len);

    /* ---- memory mapping ---------------------------------------------
     * APPENDED AT THE END, like everything after version. Slot numbers ARE table
     * offsets, so inserting here would shift every later field and silently
     * corrupt the trampoline calls of any program already built.
     *
     * This is what an ELF loader needs, and what a heap or a browser will want.
     * They exist at ring 3 rather than only at ring 0 because a program limited
     * to a fixed 8 MB arena cannot grow, and that ceiling is exactly what makes a
     * dynamic linker useless.
     *
     * Only SELF_USER_BASE .. SELF_USER_LIMIT is mappable. The trampoline page and
     * the syscall table live *inside* that window and are refused explicitly: a
     * program that could remap the code it calls back into would make the
     * privilege boundary a suggestion. */
    void  *(*mmap)(void *addr, UINTN len, int prot, int flags);
    int    (*munmap)(void *addr, UINTN len);
    int    (*mprotect)(void *addr, UINTN len, int prot);

     
    UINT64 (*dyn_bind)(const char *name);

    /* ---- software 3D --------------------------------------------
     * APPENDED AT THE END. One slot:
     *
     *   int gfx_upload(void *src, int w, int h, int stride)
     *       Copy w*h pixels out of the program and onto the screen, then
     *       present. `stride` is the SOURCE row pitch in pixels.
     *
     * It copies rather than handing back a framebuffer pointer, and that is
     * not a shortcut. A ring 3 program cannot write to the framebuffer at
     * all: it is physical memory well above SELF_USER_LIMIT, so the store
     * faults. Measured, giving a program the base pointer: cr2=0xc0000000,
     * err=0x7, a fault storm, every pixel. So the copy is on this side,
     * where the framebuffer is actually mapped.
     *
     * ptr_ok_range covers the whole w*h*4 source before the first read. */
    int  (*gfx_upload)(void *src, int w, int h, int stride);

     
    int  (*drv_register)(void *drv);
    int  (*drv_list)(void *out, int max);
    int  (*drv_probe)(int idx);
    int  (*drv_start)(int idx);
    int  (*drv_stop)(int idx);
    int  (*drv_ioctl)(int idx, UINT32 req, void *arg);
    void (*drv_fill)(void *drv);

     
    void (*delay)(UINT32 ms);

     
    int  (*get_argv)(void *out);
    int  (*set_argv)(void *in);

     
    int  (*input_inject)(int scancode);

     
    int  (*term_putchar)(int c);
    int  (*term_getchar)(void);
    int  (*term_readline)(char *buf, int max);
    int  (*term_kbhit)(void);

     
    int  (*win_open)(const char *title, int w, int h);
    int  (*win_close)(int h);
    int  (*win_poll_event)(int h, void *ev);
    int  (*win_get_size)(int h, int *w, int *h_out);
    void (*win_fill_rect)(int h, int x, int y, int w, int ht, UINT32 color);
    void (*win_draw_string)(int h, int x, int y, const char *s, UINT32 color, int scale);
    void (*win_present)(int h);
    int  (*win_set_title)(int h, const char *title);

    int  (*x11_connect)(void);
    int  (*x11_send)(int h, const void *buf, int len);
    int  (*x11_recv)(int h, void *buf, int max);

    UINT64 (*uptime_ms)(void);
    UINT32 (*mem_free_kb)(void);

} SysTable;

 
static int g_run_mode;

 
static SysTable g_sys;
static SysTable g_pub;

 
static int g_ring3_ready = 0;

 
_Static_assert(sizeof(SysTable) == 0x250, "SysTable size drifted from userland");
_Static_assert(__builtin_offsetof(SysTable, dyn_bind)  == 0x160, "SysTable.dyn_bind offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_upload) == 0x168, "SysTable.gfx_upload offset drifted");
_Static_assert(__builtin_offsetof(SysTable, drv_register) == 0x170, "SysTable.drv_register offset drifted");
_Static_assert(__builtin_offsetof(SysTable, drv_fill)     == 0x1A0, "SysTable.drv_fill offset drifted");
_Static_assert(__builtin_offsetof(SysTable, delay)       == 0x1A8, "SysTable.delay offset drifted");
_Static_assert(__builtin_offsetof(SysTable, get_argv)   == 0x1B0, "SysTable.get_argv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, set_argv) == 0x1B8, "SysTable.set_argv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, input_inject) == 0x1C0, "SysTable.input_inject offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_putchar)  == 0x1C8, "SysTable.term_putchar offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_getchar)  == 0x1D0, "SysTable.term_getchar offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_readline) == 0x1D8, "SysTable.term_readline offset drifted");
_Static_assert(__builtin_offsetof(SysTable, term_kbhit)    == 0x1E0, "SysTable.term_kbhit offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_open)       == 0x1E8, "SysTable.win_open offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_close)      == 0x1F0, "SysTable.win_close offset drifted");
_Static_assert(__builtin_offsetof(SysTable, x11_connect)    == 0x228, "SysTable.x11_connect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, x11_send)       == 0x230, "SysTable.x11_send offset drifted");
_Static_assert(__builtin_offsetof(SysTable, x11_recv)       == 0x238, "SysTable.x11_recv offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_poll_event) == 0x1F8, "SysTable.win_poll_event offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_get_size)   == 0x200, "SysTable.win_get_size offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_fill_rect)  == 0x208, "SysTable.win_fill_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_draw_string)== 0x210, "SysTable.win_draw_string offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_present)    == 0x218, "SysTable.win_present offset drifted");
_Static_assert(__builtin_offsetof(SysTable, win_set_title)  == 0x220, "SysTable.win_set_title offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mmap)     == 0x148, "SysTable.mmap offset drifted");
_Static_assert(__builtin_offsetof(SysTable, munmap)   == 0x150, "SysTable.munmap offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mprotect) == 0x158, "SysTable.mprotect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_ready)  == 0xE8, "SysTable.audio_ready offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_tone)   == 0xF0, "SysTable.audio_tone offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_play)   == 0xF8, "SysTable.audio_play offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_stop)   == 0x100, "SysTable.audio_stop offset drifted");
_Static_assert(__builtin_offsetof(SysTable, audio_volume) == 0x108, "SysTable.audio_volume offset drifted");
_Static_assert(__builtin_offsetof(SysTable, prog_exit)     == 0x110, "SysTable.exit offset drifted");
_Static_assert(__builtin_offsetof(SysTable, spawn_next) == 0xE0, "SysTable.spawn_next offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_draw_circle) == 0xC8, "SysTable.gfx_draw_circle offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_ellipse) == 0xD0, "SysTable.gfx_fill_ellipse offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_rounded_rect) == 0xD8, "SysTable.gfx_fill_rounded_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, free)       == 0x60, "SysTable.free offset drifted");
_Static_assert(__builtin_offsetof(SysTable, open)       == 0x68, "SysTable.open offset drifted");
_Static_assert(__builtin_offsetof(SysTable, read)       == 0x70, "SysTable.read offset drifted");
_Static_assert(__builtin_offsetof(SysTable, write)      == 0x78, "SysTable.write offset drifted");
_Static_assert(__builtin_offsetof(SysTable, close)      == 0x80, "SysTable.close offset drifted");
_Static_assert(__builtin_offsetof(SysTable, seek)       == 0x88, "SysTable.seek offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mkdir)      == 0x90, "SysTable.mkdir offset drifted");
_Static_assert(__builtin_offsetof(SysTable, unlink)     == 0x98, "SysTable.unlink offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_draw_rect)  == 0xA0, "SysTable.gfx_draw_rect offset drifted");
_Static_assert(__builtin_offsetof(SysTable, gfx_fill_circle)== 0xA8, "SysTable.gfx_fill_circle offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mouse_x)    == 0xB0, "SysTable.mouse_x offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mouse_y)    == 0xB8, "SysTable.mouse_y offset drifted");
_Static_assert(__builtin_offsetof(SysTable, mouse_buttons) == 0xC0, "SysTable.mouse_buttons offset drifted");

#define SYS_TABLE_ADDR 0x50000000ULL

 
#define SELF_USER_BASE   0x40000000ULL
#define SELF_USER_LIMIT  0x50000000ULL          /* == SYS_TABLE_ADDR, exclusive */
#define SELF_MAX_IMAGE   (64ULL * 1024 * 1024)
#define SELF_STACK_OFF   0x1000000ULL           /* stack top: 16 MB above base */
#define SELF_STACK_SPAN  0x100000ULL            /* accepted stack depth: 1 MB */

 

 
#define SELF_TRAMP_ADDR  0x4FF00000ULL
#define SELF_TRAMP_STRIDE 4
#define SELF_TRAMP_PAGES 1

 
#define SELF_VEC         0x80
#define SELF_VEC_OFF     0xEE       
#define SELF_IST         1

 
#define SELF_SLOT0       __builtin_offsetof(SysTable, puts)
#define SELF_N_SLOTS     ((sizeof(SysTable) - SELF_SLOT0) / sizeof(void *))

 
#define SELF_STACK_BYTES (64 * 1024)
static UINT8 g_rsp0_stack[SELF_STACK_BYTES] __attribute__((aligned(16)));
static UINT8 g_ist1_stack[SELF_STACK_BYTES] __attribute__((aligned(16)));

/* 64-bit TSS. Offsets are fixed by the architecture (Intel SDM Vol 3A
 * Table 3-11); sizeof is asserted.
 *
 * Note the reserved 8-byte field at 0x1C between RSP2 and IST1. It exists only
 * in the 64-bit TSS, and omitting it -- which this struct used to do -- shifts
 * every IST down by 8: IST1 lands on 0x1C (the reserved slot), so TSS.IST1
 * stays 0 and the IST-1 syscall gate loads RSP = 0. sizeof still comes out at
 * 0x68 either way, which is exactly why the bug survived a _Static_assert. */
typedef struct __attribute__((packed)) {
    UINT32 reserved0;                     /* 0x00 */
    UINT64 rsp0;                          /* 0x04 */
    UINT64 rsp1;                          /* 0x0C */
    UINT64 rsp2;                          /* 0x14 */
    UINT64 reserved1;                     /* 0x1C  64-bit TSS only; 8 bytes */
    UINT64 ist1;                          /* 0x24 */
    UINT64 ist2;                          /* 0x2C */
    UINT64 ist3;                          /* 0x34 */
    UINT8  reserved[0x66 - 0x3C];         /* 0x3C */
    UINT16 iomap_base;                    /* 0x66 */
} SelfTss64;
_Static_assert(sizeof(SelfTss64) == 0x68, "SelfTss64 must be 104 bytes");
_Static_assert(__builtin_offsetof(SelfTss64, rsp0) == 0x04, "TSS.RSP0 offset");
_Static_assert(__builtin_offsetof(SelfTss64, ist1) == 0x24, "TSS.IST1 offset");
_Static_assert(__builtin_offsetof(SelfTss64, ist3) == 0x34, "TSS.IST3 offset");
_Static_assert(__builtin_offsetof(SelfTss64, iomap_base) == 0x66, "TSS.iomap_base offset");

 
static SelfTss64 g_tss __attribute__((aligned(16)));

 
volatile UINT16 g_dbg_sel_tss;
volatile UINT16 g_dbg_gdt_limit;
volatile UINT32 g_dbg_used;
volatile UINT64 g_dbg_tss_addr;
volatile UINT8  g_dbg_tsd[16];

 
volatile UINT64 g_self_kern_rsp = 0;
volatile UINT64 g_self_user_rsp = 0;
volatile UINT16 g_self_cs = 0;
volatile UINT16 g_self_ss = 0;

 
volatile UINT64 g_self_tcb = 0;

void self_tls_set(UINT64 addr) {
     
    if (addr != 0 && addr < SELF_USER_BASE) { g_self_tcb = 0; return; }
    g_self_tcb = addr;
}

UINT64 self_tls_get(void) { return g_self_tcb; }

 

static void put_hex(char *b, UINT64 v, int digits);

 
static int self_gdt_install(void) {
    extern void gdt_set_tss(UINT64 base, UINT32 limit);

    g_self_cs = GDT_SEL_UCODE3;
    g_self_ss = GDT_SEL_UDATA3;

     
    gdt_set_tss((UINT64)(UINTN)&g_tss, (UINT32)(sizeof(SelfTss64) - 1));

    g_dbg_sel_tss = GDT_SEL_TSS;
    g_dbg_gdt_limit = (UINT16)gdt_limit();
    g_dbg_used = (UINT32)(GDT_SEL_TSS / 8);
    g_dbg_tss_addr = (UINT64)(UINTN)&g_tss;

    fbcon_puts("self: ltr ");
    {
        char h[2 + 4 + 1]; put_hex(h, GDT_SEL_TSS, 4); fbcon_puts(h);
    }
    fbcon_puts("\n");
    fbcon_flush();

    __asm__ __volatile__("ltr %0" :: "r"((UINT16)GDT_SEL_TSS) : "memory");

    fbcon_puts("self: ltr ok\n");
    self_tss_dump();
    fbcon_flush();
    return 0;
}

static int self_tss_init(void) {

    for (UINTN i = 0; i < sizeof(g_tss); i++) ((UINT8 *)&g_tss)[i] = 0;

    g_tss.rsp0 = (UINT64)(UINTN)&g_rsp0_stack[SELF_STACK_BYTES];
    g_tss.ist1 = (UINT64)(UINTN)&g_ist1_stack[SELF_STACK_BYTES];

    /* iomap_base sits at 0x66 and the descriptor's limit is 0x67, i.e. the
     * bitmap starts one byte past the end of the segment. That is the
     * architecturally defined "no I/O permission bitmap": every port read
     * from CPL > 0 is denied, so a .self cannot issue `out`. Only consulted
     * above ring 0, so it costs the kernel nothing.
     *
     * Do NOT set iomap_base to sizeof(SelfTss64). That would put the bitmap
     * inside the descriptor's 0x68-byte limit while leaving every bitmap byte
     * zero, and `ltr` faults with a #GP on a TSS whose IOPB length is
     * inconsistent. */
    g_tss.iomap_base = sizeof(SelfTss64);

    return self_gdt_install();
}

 
typedef struct __attribute__((packed)) {
    UINT16 offset_low;
    UINT16 selector;
    UINT8  ist;
    UINT8  type_attr;
    UINT16 offset_mid;
    UINT32 offset_high;
    UINT32 reserved;
} SelfIdtEntry;

_Static_assert(sizeof(SelfIdtEntry) == 16, "IDT gate must be 16 bytes");

typedef struct __attribute__((packed)) {
    UINT16 limit;
    UINT64 base;
} IdtPtr;

static void idt_put(SelfIdtEntry *e, UINT64 handler, UINT16 sel,
                    UINT8 ist, UINT8 type) {
    e->offset_low  = (UINT16)(handler & 0xFFFF);
    e->selector    = sel;
    e->ist         = ist;
    e->type_attr   = type;
    e->offset_mid  = (UINT16)((handler >> 16) & 0xFFFF);
    e->offset_high = (UINT32)(handler >> 32);
    e->reserved    = 0;
}

static void put_hex(char *b, UINT64 v, int digits) {
    const char *hex = "0123456789abcdef";
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < digits; i++) b[2 + i] = hex[(v >> ((digits - 1 - i) * 4)) & 0xF];
    b[2 + digits] = 0;
}

 
 
static void self_pub_fill(void) {
    g_pub.version = g_sys.version;
    UINT8 *pub = (UINT8 *)&g_pub;
    UINT8 *sys = (UINT8 *)&g_sys;
    for (UINTN i = 0; i < sizeof(g_sys) - SELF_SLOT0; i++)
        pub[SELF_SLOT0 + i] = sys[SELF_SLOT0 + i];
    for (UINTN i = 0; i < SELF_N_SLOTS; i++) {
        UINT64 t = g_ring3_ready
                 ? (UINT64)(SELF_TRAMP_ADDR + i * SELF_TRAMP_STRIDE)
                 : (UINT64)(UINTN)*(void **)((UINT8 *)&g_sys + SELF_SLOT0
                                             + i * sizeof(void *));
        for (int b = 0; b < 8; b++)
            pub[SELF_SLOT0 + i * sizeof(void *) + b] = (UINT8)(t >> (b * 8));
    }
}

static void self_tramps_build(void) {
    UINT8 *base = (UINT8 *)(UINTN)SELF_TRAMP_ADDR;
    for (UINTN i = 0; i < SELF_TRAMP_STRIDE * SELF_N_SLOTS + 64; i++) base[i] = 0xCC;
    for (UINTN i = 0; i < SELF_N_SLOTS; i++) {
        UINT8 *t = base + i * SELF_TRAMP_STRIDE;
        t[0] = 0xCD;
        t[1] = (UINT8)SELF_VEC;
        t[2] = 0xC3;
        t[3] = 0xCC;
    }
}

 
 
static int ptr_ok(const void *p);
static int ptr_ok_range(const void *p, UINT64 n);
static int vma_ok(UINT64 a, UINT64 n);

typedef struct __attribute__((packed)) {
    UINT64 shadow[4];
    UINT64 a1, a2, a3, a4;
    UINT64 gate_frame;
     
    UINT64 caller_cs;
} SelfCallArgs;

typedef struct __attribute__((packed)) {
    UINT64 num, rdi, rsi, rdx, r10, r8, r9, rip, rflags, rsp;
} LinuxSyscallArgs;

volatile UINT64 g_linux_syscall_frame = 0;
UINT64 g_linux_user_rsp_tmp = 0;
static UINT8 g_linux_syscall_stackbuf[16384] __attribute__((aligned(16)));
UINT64 g_linux_syscall_stack = (UINT64)(UINTN)(g_linux_syscall_stackbuf + sizeof(g_linux_syscall_stackbuf));
extern volatile UINT64 g_self_user_rsp;
extern void self_user_kill(void);

static UINT64 linux_sys_brk(UINT64 addr) {
    static UINT64 brk_cur = 0;
    static UINT64 brk_base = 0;
    if (brk_base == 0) { brk_base = 0x45000000ULL; brk_cur = brk_base; }
    if (addr == 0) return brk_cur;
    if (addr < brk_base) return brk_cur;
    if (addr > brk_base + (16ULL * 1024 * 1024)) return brk_cur;
    if (addr > brk_cur) {
        UINT64 s = (brk_cur + 0xFFFULL) & ~0xFFFULL;
        UINT64 e = (addr + 0xFFFULL) & ~0xFFFULL;
        if (e > s) {
            paging_make_user(s, (UINTN)(e - s));
            paging_set_range_flags(s, (UINTN)(e - s), PTE_USER | PTE_WRITE);
        }
    }
    brk_cur = addr;
    return brk_cur;
}



static volatile UINT64 g_last_prog_rsp;

 
UINT64 self_syscall_dispatch(SelfCallArgs *sa, UINT32 ret_addr) {
     
    UINT64 prog = 0;
    if (sa->gate_frame >= 0x1000 && sa->gate_frame < 0x400000000000ULL)
        prog = ((const UINT64 *)(UINTN)sa->gate_frame)[3];
    g_last_prog_rsp = prog;

     
    if (ret_addr < SELF_TRAMP_ADDR + 2) return 0;
    UINT64 span = (UINT64)SELF_TRAMP_STRIDE * SELF_N_SLOTS;
    if (ret_addr >= SELF_TRAMP_ADDR + 2 + span) return 0;

    UINT64 off = (UINT64)ret_addr - SELF_TRAMP_ADDR - 2;
    if (off % SELF_TRAMP_STRIDE) return 0;
    UINTN slot = (UINTN)(off / SELF_TRAMP_STRIDE);
    if (slot >= SELF_N_SLOTS) return 0;

    UINT64 a1 = sa->a1, a2 = sa->a2, a3 = sa->a3, a4 = sa->a4;
     
#define ARG5 (*(const UINT32 *)(UINTN)(prog + 40))

    switch (slot) {
     
    case  0: g_sys.puts((const char *)(UINTN)a1); break;
    case 1: return (UINT64)(UINTN)g_sys.gfx_width();
    case 2: return (UINT64)(UINTN)g_sys.gfx_height();
    case  3: g_sys.gfx_fill_rect((int)a1, (int)a2, (int)a3, (int)a4, ARG5); break;
    case  4: g_sys.gfx_draw_string((const char *)(UINTN)a1, (int)a2, (int)a3, ARG5); break;
    case  5: g_sys.gfx_draw_string_scaled((const char *)(UINTN)a1, (int)a2,
                                          (int)a3, (int)a4, ARG5); break;
    case  6: g_sys.gfx_present(); break;
    case 7: return (UINT64)(UINTN)g_sys.tsc();
    case 8: return (UINT64)(UINTN)g_sys.tsc_hz();
    case 9: return (UINT64)(UINTN)g_sys.read_key((EFI_INPUT_KEY *)(UINTN)a1);
    case 10: return (UINT64)(UINTN)g_sys.malloc((UINTN)a1);
    case 11: g_sys.free((void *)(UINTN)a1); break;
    case 12: return (UINT64)(UINTN)g_sys.open((const char *)(UINTN)a1, (int)a2);
    case 13: return (UINT64)(UINTN)g_sys.read((int)a1, (void *)(UINTN)a2, (UINT32)a3);
    case 14: return (UINT64)(UINTN)g_sys.write((int)a1, (void *)(UINTN)a2, (UINT32)a3);
    case 15: return (UINT64)(UINTN)g_sys.close((int)a1);
    case 16: return (UINT64)(UINTN)g_sys.seek((int)a1, (INT64)a2);
    case 17: return (UINT64)(UINTN)g_sys.mkdir((const char *)(UINTN)a1);
    case 18: return (UINT64)(UINTN)g_sys.unlink((const char *)(UINTN)a1);
    case 19: g_sys.gfx_draw_rect((int)a1, (int)a2, (int)a3, (int)a4, ARG5); break;
    case 20: g_sys.gfx_fill_circle((int)a1, (int)a2, (int)a3, ARG5); break;
    case 21: return (UINT64)(UINTN)g_sys.mouse_x();
    case 22: return (UINT64)(UINTN)g_sys.mouse_y();
    case 23: return (UINT64)(UINTN)g_sys.mouse_buttons();
    case 24: g_sys.gfx_draw_circle((int)a1, (int)a2, (int)a3, ARG5); break;
    case 25: g_sys.gfx_fill_ellipse((int)a1, (int)a2, (int)a3, (int)a4, ARG5); break;
    case 26: g_sys.gfx_fill_rounded_rect((int)a1, (int)a2, (int)a3, (int)a4,
                                         (int)ARG5, *(const UINT32 *)(UINTN)(prog + 48)); break;
    case 27: {
         
        return (UINT64)(UINTN)g_sys.spawn_next((const char *)(UINTN)a1);
    }
    case 28: return (UINT64)(UINTN)g_sys.audio_ready();
    case 29: return (UINT64)(UINTN)g_sys.audio_tone((UINT32)a1, (UINT32)a2, (int)a3);
    case 30: return (UINT64)(UINTN)g_sys.audio_play((const char *)(UINTN)a1, (UINT32)a2);
    case 31: return (UINT64)(UINTN)g_sys.audio_stop();
    case 32: return (UINT64)(UINTN)g_sys.audio_volume((int)a1);
     
    case 34: return (UINT64)(UINTN)g_sys.net_dns((const char *)(UINTN)a1,
                                                 (UINT32 *)(UINTN)a2);
    case 35: return (UINT64)(UINTN)g_sys.tcp_connect((UINT32)a1, (UINT16)a2);
    case 36: return (UINT64)(UINTN)g_sys.tcp_send((int)a1, (const void *)(UINTN)a2,
                                                 (int)a3);
    case 37: return (UINT64)(UINTN)g_sys.tcp_recv((int)a1, (void *)(UINTN)a2,
                                                 (int)a3, (int)a4);
    case 38: return (UINT64)(UINTN)g_sys.tcp_close((int)a1);
    case 39: return (UINT64)(UINTN)g_sys.http_get((const char *)(UINTN)a1,
                                                 (void *)(UINTN)a2, (int)a3,
                                                 (int *)(UINTN)a4);
     
    case 40: return (UINT64)(UINTN)g_sys.mmap((void *)(UINTN)a1, (UINTN)a2,
                                              (int)a3, (int)a4);
    case 41: return (UINT64)(UINTN)g_sys.munmap((void *)(UINTN)a1, (UINTN)a2);
    case 42: return (UINT64)(INT64)g_sys.mprotect((void *)(UINTN)a1,
                                                  (UINTN)a2, (int)a3);
    case 43: return (UINT64)g_sys.dyn_bind((const char *)(UINTN)a1);
    case 44: {
         
        UINT64 w = (UINT64)(UINT32)a2, h = (UINT64)(UINT32)a3;
        if (w == 0 || h == 0) break;
        if (w > 0x10000u || h > 0x10000u) break;           
        if (w > (UINT64)(UINT32)a4) break;                /* stride < w */
        if (w * h > 0x4000000ULL) break;                 /* 64M pixels max */
        if (!ptr_ok_range((const void *)(UINTN)a1, w * h * 4)) break;
        return (UINT64)(UINT64)(INT64)g_sys.gfx_upload((void *)(UINTN)a1,
                                                       (int)w, (int)h,
                                                       (int)(UINT32)a4);
    }
    case 33:
         
        g_sys.prog_exit();
        break;

     
    case 45: {                                  /* drv_register */
        if (g_run_mode != SELF_MODE_RING0) {
            fbcon_dbg("drv: register REFUSED at ring 3 -- a driver runs at "
                      "ring 0 (exec --full, or AUTORUN.FULL)\n");
            return (UINT64)(UINT64)(INT64)-1;
        }
        return (UINT64)(UINT64)(INT64)g_sys.drv_register((void *)(UINTN)a1);
    }
    case 46: {                                  /* drv_list */
        return (UINT64)(UINT64)(INT64)g_sys.drv_list((void *)(UINTN)a1,
                                                      (int)(UINT32)a2);
    }
    case 47: return (UINT64)(UINT64)(INT64)g_sys.drv_probe((int)(INT64)a1);
    case 48: return (UINT64)(UINT64)(INT64)g_sys.drv_start((int)(INT64)a1);
    case 49: return (UINT64)(UINT64)(INT64)g_sys.drv_stop((int)(INT64)a1);
    case 50: return (UINT64)(UINT64)(INT64)g_sys.drv_ioctl((int)(INT64)a1,
                                                          (UINT32)a2,
                                                          (void *)(UINTN)a3);
    case 51:                                  /* drv_fill */
         
        g_sys.drv_fill((void *)(UINTN)a1);
        return 0;
    case 52:                                  /* delay */
        g_sys.delay((UINT32)a1);
        return 0;
    case 53: return (UINT64)g_sys.get_argv((void *)(UINTN)a1);   /* get_argv */
    case 54: return (UINT64)g_sys.set_argv((void *)(UINTN)a1);   /* set_argv */
    case 55: return (UINT64)g_sys.input_inject((int)a1);        /* input_inject */
    case 56: return (UINT64)(UINT64)(INT64)g_sys.term_putchar((int)a1);
    case 57: return (UINT64)(UINT64)(INT64)g_sys.term_getchar();
    case 58: return (UINT64)(UINT64)(INT64)g_sys.term_readline((char *)(UINTN)a1, (int)a2);
    case 59: return (UINT64)g_sys.term_kbhit();
    case 60: return (UINT64)(UINT64)(INT64)g_sys.win_open((const char *)(UINTN)a1, (int)a2, (int)a3);
    case 61: return (UINT64)(UINT64)(INT64)g_sys.win_close((int)a1);
    case 62: return (UINT64)(UINT64)(INT64)g_sys.win_poll_event((int)a1, (void *)(UINTN)a2);
    case 63: return (UINT64)(UINT64)(INT64)g_sys.win_get_size((int)a1, (int *)(UINTN)a2, (int *)(UINTN)a3);
    case 64: g_sys.win_fill_rect((int)a1, (int)a2, (int)a3, (int)a4, (int)ARG5, *(const UINT32 *)(UINTN)(prog + 48)); return 0;
    case 65: g_sys.win_draw_string((int)a1, (int)a2, (int)a3, (const char *)(UINTN)a4, ARG5, (int)*(const UINT32 *)(UINTN)(prog + 48)); return 0;
    case 66: g_sys.win_present((int)a1); return 0;
    case 67: return (UINT64)(UINT64)(INT64)g_sys.win_set_title((int)a1, (const char *)(UINTN)a2);
    case 68: return (UINT64)(UINT64)(INT64)g_sys.x11_connect();
    case 69: return (UINT64)(UINT64)(INT64)g_sys.x11_send((int)a1, (const void *)(UINTN)a2, (int)a3);
    case 70: return (UINT64)(UINT64)(INT64)g_sys.x11_recv((int)a1, (void *)(UINTN)a2, (int)a3);
    case 71: return g_sys.uptime_ms();
    case 72: return (UINT64)g_sys.mem_free_kb();
    default: break;
    }
    return 0;
}

 
static int g_user_faults = 0;

 
 
static UINTN modrm_end(const UINT8 *p, UINTN i) {
    UINT8 m = p[i++];
    UINTN md = (UINTN)(m >> 6), rm = (UINTN)(m & 7);
    if (md == 3) return i;
    if (rm == 4) i++;                       /* SIB */
    if (md == 0) {
        if (rm == 5) i += 4;                /* RIP-relative disp32 */
    } else if (md == 1) {
        i += 1;
    } else {
        i += 4;
    }
    return i;
}

static UINTN insn_len(const UINT8 *p) {
    UINTN n = 0;

     
    while (p[n] >= 0x40 && p[n] <= 0x4F) n++;

    UINT8 op = p[n];

    if (op == 0x0F) {
         
        if (p[n + 1] == 0x0B) return n + 2;
        return 0;
    }

    switch (op) {
     
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54:
    case 0x55: case 0x56: case 0x57: case 0x58: case 0x59:
    case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
    case 0x90: case 0x91: case 0x92: case 0x93:
    case 0x94: case 0x95: case 0x96: case 0x97:
    case 0x98: case 0x99: case 0x9C: case 0x9D: case 0x9E: case 0x9F:
    case 0xC3: case 0xC9: case 0xCB:
    case 0xCC: case 0xF4: case 0xFA: case 0xFB:
        return n + 1;

    /* ret imm16 */
    case 0xC2: return n + 3;

     
    case 0x88: case 0x89: case 0x8A: case 0x8B:
    case 0x8D: case 0x8F:
        return modrm_end(p, n + 1);

     
    case 0xC6: return modrm_end(p, n + 1) + 1;
    case 0xC7: return modrm_end(p, n + 1) + 4;

    default:
        return 0;
    }
}

 
UINT64 self_kill_trace(UINT32 stage) {
    UINT64 base = g_self_user_rsp;
    char h[24];
    int i;

    fbcon_dbg("SK stage=");
    for (i = 0; i < 8; i++) h[i] = "0123456789abcdef"[(stage >> ((7 - i) * 4)) & 0xF];
    h[8] = 0; fbcon_dbg(h);
    fbcon_dbg(" frame=");
    for (i = 0; i < 16; i++) h[i] = "0123456789abcdef"[((base >> ((15 - i) * 4)) & 0xF)];
    h[16] = 0; fbcon_dbg(h);

    if (base) {
        fbcon_dbg(" [rip=");
        for (i = 0; i < 16; i++) h[i] = "0123456789abcdef"[((*(volatile UINT64 *)base) >> ((15 - i) * 4)) & 0xF];
        h[16] = 0; fbcon_dbg(h);
        fbcon_dbg(" cs=");
        { UINT64 v = *(volatile UINT64 *)(base + 8);
          for (i = 0; i < 4; i++) h[i] = "0123456789abcdef"[(v >> ((3 - i) * 4)) & 0xF];
          h[4] = 0; fbcon_dbg(h); }
        fbcon_dbg(" rsp=");
        { UINT64 v = *(volatile UINT64 *)(base + 24);
          for (i = 0; i < 16; i++) h[i] = "0123456789abcdef"[(v >> ((15 - i) * 4)) & 0xF];
          h[16] = 0; fbcon_dbg(h); }
        fbcon_dbg(" ss=");
        { UINT64 v = *(volatile UINT64 *)(base + 32);
          for (i = 0; i < 4; i++) h[i] = "0123456789abcdef"[(v >> ((3 - i) * 4)) & 0xF];
          h[4] = 0; fbcon_dbg(h); }
    } else {
        fbcon_dbg(" [no frame - g_self_user_rsp is 0]");
    }
    fbcon_dbg("\n");
    fbcon_flush();
    return base;
}

 
void self_tss_dump(void) {
    char h[24];
    int i;
    fbcon_dbg("TSS rsp0=");
    for (i = 0; i < 16; i++) h[i] = "0123456789abcdef"[(((UINT64)(UINTN)g_tss.rsp0) >> ((15 - i) * 4)) & 0xF];
    h[16] = 0; fbcon_dbg(h);
    fbcon_dbg(" ist1=");
    for (i = 0; i < 16; i++) h[i] = "0123456789abcdef"[(((UINT64)(UINTN)g_tss.ist1) >> ((15 - i) * 4)) & 0xF];
    h[16] = 0; fbcon_dbg(h);
    fbcon_dbg(" iomap=");
    { UINT64 v = (UINT64)g_tss.iomap_base;
      for (i = 0; i < 4; i++) h[i] = "0123456789abcdef"[(v >> ((3 - i) * 4)) & 0xF];
      h[4] = 0; fbcon_dbg(h); }
    fbcon_dbg("\n");
    fbcon_flush();
}

 
void self_frame_dump(UINT64 base) {
    static const char *names[5] = { "rip", "cs  ", "rflg", "rsp ", "ss  " };
    int k, i;
    fbcon_dbg("FRAME ");
    { char q[24];
      for (i = 0; i < 16; i++) q[i] = "0123456789abcdef"[(base >> ((15 - i) * 4)) & 0xF];
      q[16] = 0; fbcon_dbg(q); }
    fbcon_dbg("\n");
    for (k = 0; k < 5; k++) {
        UINT64 v = *(volatile UINT64 *)(UINTN)(base + (UINT64)k * 8);
        fbcon_dbg("  ");
        fbcon_dbg(names[k]);
        fbcon_dbg(" = 0x");
        { char q[24];
          for (i = 0; i < 16; i++) q[i] = "0123456789abcdef"[(v >> ((15 - i) * 4)) & 0xF];
          q[16] = 0; fbcon_dbg(q); }
        fbcon_dbg("\n");
    }
    fbcon_flush();
}

static int g_lemu_mode = 0;
void self_exc_dispatch(void *frame, UINT16 cs) {
    CpuRegs *r = (CpuRegs *)frame;

     
    UINT16 fault_cs = r->cs;
    (void)cs;

     
    fbcon_dbg("EXCDISPATCH reached\n");

    if ((fault_cs & 3) == 0) {
         
        isr_dispatch(r);
        return;
    }

    g_user_faults++;
    char h[19];
    fbcon_puts("self: user fault vec=");
    put_hex(h, r->vector, 2); fbcon_puts(h);
    fbcon_puts(" err=");
    put_hex(h, r->error_code, 16); fbcon_puts(h);
    fbcon_puts(" rip=");
    put_hex(h, r->rip, 16); fbcon_puts(h);
    fbcon_puts(" cs=");
    put_hex(h, fault_cs, 4); fbcon_puts(h);

     
    {
        static const char *names[] = { "rax","rbx","rcx","rdx","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15","rsp","rbp" };
        UINT64 vals[16];
        vals[0]=r->rax; vals[1]=r->rbx; vals[2]=r->rcx; vals[3]=r->rdx;
        vals[4]=r->rsi; vals[5]=r->rdi; vals[6]=r->r8;  vals[7]=r->r9;
        vals[8]=r->r10; vals[9]=r->r11; vals[10]=r->r12; vals[11]=r->r13;
        vals[12]=r->r14; vals[13]=r->r15; vals[14]=r->rsp; vals[15]=r->rbp;
        for (int i = 0; i < 16; i++) {
            fbcon_puts(" ");
            fbcon_puts(names[i]);
            fbcon_puts("=");
            put_hex(h, vals[i], 16);
            fbcon_puts(h);
        }
        fbcon_puts("\n");
    }

     
    if (g_lemu_mode) {
        /* damped: one-line CR2 + quick link_map probe, no backtrace/page-walk stall */
        if (r->vector == 0x0E) {
            UINT64 cr2 = 0;
            __asm__ __volatile__("movq %%cr2, %0" : "=r"(cr2));
            fbcon_puts(" cr2="); put_hex(h, cr2, 16); fbcon_puts(h); fbcon_puts("\n");
        }
        /* probe r13 as link_map (compact) */
        {
            UINT64 lm = r->r13;
            fbcon_puts(" lm@r13="); put_hex(h, lm, 16); fbcon_puts(h);
            if (lm > 0x1000 && lm < 0x50000000ULL) {
                UINT64 l_addr = *(volatile UINT64*)(UINTN)(lm + 0x0);
                UINT64 l_ld   = *(volatile UINT64*)(UINTN)(lm + 0x10);
                UINT64 li5    = *(volatile UINT64*)(UINTN)(lm + 0x40 + 5*8);
                fbcon_puts(" l_addr="); put_hex(h, l_addr, 16); fbcon_puts(h);
                fbcon_puts(" l_ld="); put_hex(h, l_ld, 16); fbcon_puts(h);
                fbcon_puts(" l_info[DT_STRTAB]="); put_hex(h, li5, 16); fbcon_puts(h);
            }
            fbcon_puts("\n");
        }
    } else {
        dbg_dump_regs("ring3 fault");
        dbg_backtrace(0, 16);
        if (r->vector == 0x0E) {
            UINT64 cr2 = 0;
            __asm__ __volatile__("movq %%cr2, %0" : "=r"(cr2));
            fbcon_puts(" cr2="); put_hex(h, cr2, 16); fbcon_puts(h); fbcon_puts("\n");
            extern void paging_dump_addr(UINT64 virt);
            paging_dump_addr(cr2);
        } else {
            fbcon_puts(" cr2=n/a (only #PF sets CR2)\n");
        }
    }

    /* LEmu bring-up: damp noisy fault handling (no 3s red screen stall),
     * but still kill the faulting thread so the OS keeps running. */
    if (g_lemu_mode) {
        fbcon_puts("lemu: fault damped, killing thread\n");
        fbcon_flush();
        self_user_kill();          /* does not return */
        return;
    }

    /* User-visible fault screen: pause, then kill program and resume OS. */
    {
        extern void gfx_fill_rect(int x,int y,int w,int h,unsigned int c);
        extern void gfx_draw_rect(int x,int y,int w,int h,unsigned int c);
        extern void gfx_draw_string(const char *s,int x,int y,unsigned int c);
        extern void gfx_draw_string_scaled(const char *s,int x,int y,int scale,unsigned int c);
        extern void gfx_present(void);
        extern int gfx_width(void);
        extern int gfx_height(void);
        extern void kernel_stall(UINT64 us);
        int gw = gfx_width(), gh = gfx_height();
        if (gw > 0 && gh > 0) {
            int bw = 520, bh = 120;
            int bx = (gw - bw) / 2, by = (gh - bh) / 2;
            gfx_fill_rect(bx, by, bw, bh, 0xFF1A1010u);
            gfx_draw_rect(bx, by, bw, bh, 0xFFCC3333u);
            gfx_draw_rect(bx+1, by+1, bw-2, bh-2, 0xFFCC3333u);
            gfx_draw_string_scaled("STOPPING...", bx + 24, by + 24, 2, 0xFFFF5555u);
            gfx_draw_string("Fault caught. Resuming in 3 seconds...", bx + 24, by + 64, 0xFFFFFFFFu);
            gfx_draw_string("Program will be stopped, OS will continue.", bx + 24, by + 84, 0xFFCCCCCCu);
            gfx_present();
        }
        fbcon_puts("\nSTOPPING... Resuming in 3 seconds\n");
        fbcon_flush();
        for (int i = 3; i > 0; i--) {
            char msg[32]; int m = 0;
            const char *pfx = "Resuming in "; while (*pfx) msg[m++]=*pfx++;
            msg[m++] = (char)('0'+i); msg[m++] = 's'; msg[m++] = 0;
            fbcon_dbg(msg); fbcon_dbg("\n");
            kernel_stall(1000000ULL);
        }
        self_user_kill();          /* does not return */
        return;
    }
}

 
static UINT64 g_img_base = 0, g_img_limit = 0;
static UINT64 g_stk_base = 0, g_stk_limit = 0;
static char   g_lemu_exe_path[128];
static char   g_lemu_cwd[128] = "/";
void self_lemu_set_exe(const char *p){ int i=0; if(!p)p=""; while(p[i]&&i<127){g_lemu_exe_path[i]=p[i];i++;} g_lemu_exe_path[i]=0; }

 
static int g_run_mode = SELF_MODE_RING3;

static int ptr_ok(const void *p) {
     
    if (g_run_mode == SELF_MODE_RING0) return 1;

    UINT64 a = (UINT64)(UINTN)p;
    if (a >= g_img_base && a < g_img_limit) return 1;
    if (a >= g_stk_base && a < g_stk_limit) return 1;

     
    { UINT64 dl = 0, dh = 0;
      dyn_range(&dl, &dh);
      if (dl && a >= dl && a < dh) return 1; }

     
    if (g_lemu_mode && a >= 0x1000ULL && a < 0x0000800000000000ULL) return 1;
    return vma_ok(a, 1);
}

 
void ptr_reject_dbg(const void *p, UINT64 n, const char *who) {
    char h[19];
    dbg_note("%s rejected %p (n=%d)", who ? who : "?", p, (int)n);
    fbcon_dbg("  REJECT ");
    fbcon_dbg(who ? who : "?");
    fbcon_dbg(" addr=");
    put_hex(h, (UINT64)(UINTN)p, 16); fbcon_dbg(h);
    fbcon_dbg(" n=");
    put_hex(h, n, 8); fbcon_dbg(h);
    fbcon_dbg(" prog_rsp=");
    put_hex(h, g_last_prog_rsp, 16); fbcon_dbg(h);
    fbcon_dbg(" stk=");
    put_hex(h, g_stk_base, 16); fbcon_dbg(h); fbcon_dbg("..");
    put_hex(h, g_stk_limit, 16); fbcon_dbg(h);
    fbcon_dbg("\n");
}

static void ptr_reject(const void *p, const char *who) {
    char h[19];
    dbg_note("%s rejected %p", who ? who : "?", p);

     
    fbcon_dbg("  REJECT ");
    fbcon_dbg(who ? who : "?");
    fbcon_dbg(" addr=");
    put_hex(h, (UINT64)(UINTN)p, 16); fbcon_dbg(h);
     
    {
        char sym[96];
        if (dbg_sym_ready() && dbg_sym((UINT64)(UINTN)p, sym, sizeof sym)[0] != '?') {
            fbcon_dbg(" ");
            fbcon_dbg(sym);
        }
    }
    fbcon_dbg(" prog_rsp=");
    put_hex(h, g_last_prog_rsp, 16); fbcon_dbg(h);
    fbcon_dbg("\n         img=");
    put_hex(h, g_img_base, 16); fbcon_dbg(h); fbcon_dbg("..");
    put_hex(h, g_img_limit, 16); fbcon_dbg(h);
    fbcon_dbg("\n         stk=");
    put_hex(h, g_stk_base, 16); fbcon_dbg(h); fbcon_dbg("..");
    put_hex(h, g_stk_limit, 16); fbcon_dbg(h);
    fbcon_dbg("\n");
}

 
static int ptr_ok_range(const void *p, UINT64 n) {
    UINT64 a = (UINT64)(UINTN)p;
    UINT64 lim;
    UINT64 dl = 0, dh = 0;
    dyn_range(&dl, &dh);
    if (a >= g_img_base && a < g_img_limit)      lim = g_img_limit;
    else if (a >= g_stk_base && a < g_stk_limit) lim = g_stk_limit;
    else if (dl && a >= dl && a < dh)            lim = dh;
    else if (g_lemu_mode && a >= 0x1000ULL && a < 0x0000800000000000ULL) {
        lim = 0x0000800000000000ULL;
    }
    else return vma_ok(a, n);
    return n <= lim - a;
}

 
static int copy_user_str(char *dst, int max, const char *src) {
    int i = 0;
    if (!ptr_ok(src)) return -1;
    while (i < max - 1 && src[i]) { dst[i] = src[i]; i++; }
    if (i >= max - 1 && src[i]) return -2;      /* not terminated in budget */
    dst[i] = 0;
    return i;
}

 
#define SELF_MAX_HANDLES 16
#define SELF_PATH_MAX    256
#define SELF_FS_SLOT     (64 * 1024) /* max size of one file */
#define SELF_FS_ARENA    (SELF_FS_SLOT * SELF_MAX_HANDLES)

#define SFK_FILE    0
#define SFK_DEVNULL 1
#define SFK_DEVZERO 2
#define SFK_DEVURND 3
#define SFK_PROC    4
#define SFK_DIR     5
#define SFK_PIPE    6

typedef struct {
    int      used;
    int      kind;
    int      flags;
    UINT32   dir;
    char     name[FAT32_NAME_MAX];
    UINT8   *buf;
    UINT32   clus;
    UINT32   size;
    UINT32   pos;                 /* next read/write offset */
    int      dirty;
    const char *vdata;
    UINT32   vlen;
    /* pipe */
    UINT8   *pbuf;
    UINT32   phead;
    UINT32   ptail;
    UINT32   pcap;
    int      pwrite_end;
} SelfFile;

static SelfFile g_file[SELF_MAX_HANDLES];
static UINT8    g_fs_arena[SELF_FS_ARENA];

 
typedef struct {
    UINT32 dir;
    char   leaf[FAT32_NAME_MAX];
} SelfPath;

 
static int name_icmp(const char *a, const char *b) {
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca -= 32;
        if (cb >= 'a' && cb <= 'z') cb -= 32;
        if (ca != cb) return 1;
        a++; b++;
    }
    return (*a || *b) ? 1 : 0;
}

 
static int dir_find(UINT32 dir, const char *name, Fat32Entry *out) {
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, dir, entries, FAT32_MAX_FILES);
    if (n < 0) return ST_EIO;
    for (int i = 0; i < n; i++)
        if (name_icmp(entries[i].name, name) == 0) { *out = entries[i]; return ST_OK; }
    return ST_ENOENT;
}

 
static int is_dot(const char *s, int n) {
    if (n == 1) return s[0] == '.';
    if (n == 2) return s[0] == '.' && s[1] == '.';
    return 0;
}

 
static int comp_ok(const char *s, int n) {
    if (n <= 0 || n >= FAT32_NAME_MAX) return 0;
    if (is_dot(s, n)) return 0;
    for (int i = 0; i < n; i++) {
        char c = s[i];
        if ((unsigned char)c < 0x20 || c == 0x7F) return 0;
        if (c == '\\' || c == ':') return 0;
    }
    return 1;
}

 
static int path_resolve(const char *path, SelfPath *out) {
    if (!g_root_fs) return ST_EIO;
    const char *p = path;
    while (*p == '/') p++;
    if (!*p) return ST_EINVAL;

    UINT32 dir = g_root_fs->root_cluster;
    char comp[FAT32_NAME_MAX];
    while (*p) {
        int n = 0;
        while (p[n] && p[n] != '/') {
            if (n >= FAT32_NAME_MAX - 1) return ST_EINVAL;
            comp[n] = p[n];
            n++;
        }
        comp[n] = 0;
        if (n == 0) { p++; continue; }
        if (is_dot(comp, n)) { p += n; while (*p == '/') p++; continue; }

        const char *rest = p + n;
        while (*rest == '/') rest++;
        if (*rest == 0) {
            if (!comp_ok(comp, n)) return ST_EINVAL;
            for (int i = 0; i < n; i++) out->leaf[i] = comp[i];
            out->leaf[n] = 0;
            out->dir = dir;
            return ST_OK;
        } else {
            if (!comp_ok(comp, n)) return ST_EINVAL;
            Fat32Entry e;
            int rc = dir_find(dir, comp, &e);
            if (rc != ST_OK) return rc;
            if (!(e.attr & 0x10)) return ST_ENOTDIR;
            dir = e.first_cluster;
            p = rest;
        }
    }
    return ST_EINVAL;
}

 
static void copy_to_user(void *dst, const UINT8 *src, UINT32 n) {
    UINT8 *d = dst;
    for (UINT32 i = 0; i < n; i++) d[i] = src[i];
}
static void copy_from_user(UINT8 *dst, const void *src, UINT32 n) {
    const UINT8 *s = src;
    for (UINT32 i = 0; i < n; i++) dst[i] = s[i];
}

 
static int file_flush(SelfFile *f) {
    if (!f->dirty) return ST_OK;
    if (!g_root_fs) return ST_EIO;
    if (fat32_write_file(g_root_fs, f->dir, f->name, f->buf, f->size) != 0)
        return ST_EIO;
    f->dirty = 0;
    return ST_OK;
}

 
static void handles_release(void) {
    for (int i = 0; i < SELF_MAX_HANDLES; i++) {
        g_file[i].used  = 0;
        g_file[i].kind  = SFK_FILE;
        g_file[i].flags = 0;
        g_file[i].buf   = 0;
        g_file[i].size  = 0;
        g_file[i].pos   = 0;
        g_file[i].dirty = 0;
        g_file[i].dir   = 0;
        g_file[i].name[0] = 0;
        g_file[i].vdata = 0;
        g_file[i].vlen  = 0;
    }
}

static SelfFile *handle(int h) {
    if (h < 0 || h >= SELF_MAX_HANDLES) return 0;   /* negative or out of range */
    if (!g_file[h].used) return 0;
    return &g_file[h];
}

 
static int lemu_starts_ci(const char *p, const char *pre) {
    while (*pre) { if (!*p) return 0; char a=*p++, b=*pre++; if(a>='a'&&a<='z') a-=32; if(b>='a'&&b<='z') b-=32; if(a!=b) return 0; }
    return 1;
}

/* Translate a Linux/LEmu path to a StrangeOS FAT path in-place.
 * FULL (default): Linux root "/" maps to /LAYERS/LEMU (layer root). /dev,/proc emulated elsewhere.
 * SANDBOX: confined to /LAYERS/LEMU.
 * OFF: / except protected. */
static int lemu_map_path(char *raw, int max) {
    if (!g_lemu_mode) return 1;
    if (!raw) return 0;
    /* normalize: ensure leading slash */
    char tmp[SELF_PATH_MAX];
    int ti = 0;
    const char *src = raw;
    while (*src == '/') src++;
    tmp[ti++] = '/';
    while (*src && ti < SELF_PATH_MAX-1) { tmp[ti++] = *src++; }
    tmp[ti] = 0;
    /* copy back normalized */
    for (int i=0;i<=ti && i<max;i++) raw[i]=tmp[i];

    int mode = 2; /* LEMU_MODE_FULL default */
    if (mode == 2) {
        /* Already inside layer root? keep it. */
        if (lemu_starts_ci(raw, "/LAYERS/LEMU/") || (lemu_starts_ci(raw, "/LAYERS/LEMU") && (raw[12]==0||raw[12]=='/'))) {
            return 1;
        }
        /* Map Linux absolute path into layer root */
        char out[SELF_PATH_MAX];
        const char *root = "/LAYERS/LEMU";
        int oi = 0;
        while (root[oi] && oi < SELF_PATH_MAX-1) { out[oi]=root[oi]; oi++; }
        /* raw starts with '/' */
        const char *rest = raw; /* includes leading / */
        if (rest[0]=='/' && rest[1]==0) { /* "/" -> layer root */ }
        else {
            while (*rest && oi < SELF_PATH_MAX-1) out[oi++] = *rest++;
        }
        out[oi] = 0;
        for (int i=0;i<=oi && i<max;i++) raw[i]=out[i];
        return 1;
    }
    if (mode == 1) {
        const char *p = raw; while (*p=='/') p++;
        if (lemu_starts_ci(p, "LAYERS/LEMU/") || (lemu_starts_ci(p,"LAYERS/LEMU") && (p[11]==0||p[11]=='/')))
            return 1;
        return 0;
    }
    /* OFF: block protected */
    const char *p = raw; while (*p=='/') p++;
    const char *prot[] = {"EFI","KERNEL","BOOT","SYSCONF.CFG",0};
    for (int i=0; prot[i]; i++) {
        if (lemu_starts_ci(p, prot[i])) {
            char c = p[0]; int plen=0; while(prot[i][plen]) plen++;
            c = p[plen];
            if (c==0||c=='/') return 0;
        }
    }
    return 1;
}

static int s_open_raw(const char *raw_in, int flags) {
    if (!g_root_fs) return ST_EIO;
    if (flags & ~(ST_READ | ST_WRITE | ST_APPEND)) return ST_EINVAL;
    if ((flags & (ST_READ | ST_WRITE)) == 0)        return ST_EINVAL;
    if (flags & ST_APPEND) if (!(flags & ST_WRITE)) return ST_EINVAL;

    char raw[SELF_PATH_MAX];
    int i=0; while(raw_in[i] && i<SELF_PATH_MAX-1){raw[i]=raw_in[i];i++;} raw[i]=0;
    if (!lemu_map_path(raw, sizeof(raw))) return ST_EACCES;

    SelfPath sp;
    int rc = path_resolve(raw, &sp);
    if (rc != ST_OK) return rc;

    Fat32Entry e;
    rc = dir_find(sp.dir, sp.leaf, &e);
    if (rc != ST_OK && rc != ST_ENOENT) return rc;
    int exists = (rc == ST_OK);
    if (exists && (e.attr & 0x10)) {
        /* Directory open (for getdents64) */
        if (flags & ST_WRITE) return ST_EINVAL;
        int slot = -1;
        for (int i = 3; i < SELF_MAX_HANDLES; i++) if (!g_file[i].used) { slot = i; break; }
        if (slot < 0) return ST_EMFILE;
        SelfFile *f = &g_file[slot];
        f->used=1; f->kind=SFK_DIR; f->flags=ST_READ; f->buf=0; f->dir=sp.dir;
        f->clus=e.first_cluster; f->size=0; f->pos=0; f->dirty=0; f->vdata=0; f->vlen=0;
        for(int i=0;i<FAT32_NAME_MAX;i++) f->name[i]=0;
        for(int i=0;i<FAT32_NAME_MAX-1 && sp.leaf[i];i++) f->name[i]=sp.leaf[i];
        return slot;
    }
    if (!exists && !(flags & ST_WRITE)) return ST_ENOENT;
    if (exists && e.size > SELF_FS_SLOT && (flags & ST_WRITE)) return ST_EFBIG;

    int slot = -1;
    for (int i = 3; i < SELF_MAX_HANDLES; i++)
        if (!g_file[i].used) { slot = i; break; }
    if (slot < 0) return ST_EMFILE;

    SelfFile *f = &g_file[slot];
    int stages = (flags & ST_WRITE) ? 1 : 0;
    f->buf = stages ? (g_fs_arena + (UINTN)slot * SELF_FS_SLOT) : 0;
    f->used  = 1;
    f->kind  = SFK_FILE;
    f->flags = flags;
    f->dir   = sp.dir;
    f->clus  = exists ? e.first_cluster : 0;
    f->size  = exists ? e.size : 0;
    f->pos   = (flags & ST_APPEND) ? f->size : 0;
    f->dirty = 0;
    f->vdata = 0;
    f->vlen  = 0;
    for (int i = 0; i < FAT32_NAME_MAX; i++) f->name[i] = 0;
    for (int i = 0; i < FAT32_NAME_MAX - 1 && sp.leaf[i]; i++) f->name[i] = sp.leaf[i];

    if (!stages) {
        return slot;
    }
    for (UINTN i = 0; i < SELF_FS_SLOT; i++) f->buf[i] = 0;
    if (exists) {
        UINTN got = 0;
        if (fat32_read_file(g_root_fs, e.first_cluster, e.size, f->buf,
                            SELF_FS_SLOT, &got) != 0 || got != e.size) {
            f->used = 0; f->buf = 0;
            return ST_EIO;
        }
    }
    return slot;
}

static int s_open(const char *path, int flags) {
    char raw[SELF_PATH_MAX];
    if (copy_user_str(raw, sizeof(raw), path) < 0) return ST_EINVAL;
    return s_open_raw(raw, flags);
}

static int s_read(int h, void *buf, UINT32 len) {
    SelfFile *f = handle(h);
    if (!f) return ST_EBADF;
    if (!(f->flags & ST_READ)) return ST_EACCES;
    if (!ptr_ok_range(buf, len)) return ST_EINVAL;
    if (len == 0) return 0;

    if (f->kind == SFK_DEVNULL) return 0;
    if (f->kind == SFK_DEVZERO) {
        for (UINT32 i = 0; i < len; i++) ((UINT8 *)buf)[i] = 0;
        return (int)len;
    }
    if (f->kind == SFK_DEVURND) {
        for (UINT32 i = 0; i < len; i++) ((UINT8 *)buf)[i] = (UINT8)(i * 131 + 7 + f->pos + i);
        f->pos += len;
        return (int)len;
    }
    if (f->kind == SFK_PROC) {
        UINT32 avail = (f->pos < f->vlen) ? (f->vlen - f->pos) : 0;
        if (len > avail) len = avail;
        for (UINT32 i = 0; i < len; i++) ((UINT8 *)buf)[i] = ((const UINT8 *)f->vdata)[f->pos + i];
        f->pos += len;
        return (int)len;
    }
    if (f->kind == SFK_PIPE) {
        UINT32 n = 0;
        while (n < len && f->phead != f->ptail) {
            ((UINT8*)buf)[n++] = f->pbuf[f->phead % f->pcap];
            f->phead++;
        }
        return (int)n;
    }

    UINT32 avail = f->size - f->pos;
    if (len > avail) len = avail;
    if (!f->buf) {
        static UINT8 bounce[32 * 1024];
        UINTN got = 0;
        UINTN want = len;
        if (want > sizeof(bounce)) want = sizeof(bounce);
        if (fat32_read_at(g_root_fs, f->clus, f->size, f->pos,
                          bounce, want, &got) != 0) {
            if(g_lemu_mode) { fbcon_dbg("lemu: read_at EIO name="); fbcon_dbg(f->name); fbcon_dbg("\n"); }
            return ST_EIO;
        }
        copy_to_user(buf, bounce, got);
        f->pos += (UINT32)got;
        return (int)got;
    }
    copy_to_user(buf, f->buf + f->pos, len);
    f->pos += len;
    return (int)len;
}

static int s_write(int h, const void *buf, UINT32 len) {
    SelfFile *f = handle(h);
    if (!f) return ST_EBADF;
    if (!(f->flags & ST_WRITE)) return ST_EACCES;
    if (!ptr_ok_range(buf, len)) return ST_EINVAL;
    if (len == 0) return 0;
    if (f->kind == SFK_DEVNULL || f->kind == SFK_DEVZERO || f->kind == SFK_DEVURND) return (int)len;
    if (f->kind == SFK_PROC) return ST_EACCES;
    if (f->kind == SFK_PIPE) {
        UINT32 n=0; while(n < len){ UINT32 next = f->ptail + 1; if ((next - f->phead) > f->pcap) break; f->pbuf[f->ptail % f->pcap] = ((const UINT8*)buf)[n++]; f->ptail = next; }
        return (int)n;
    }

    UINT32 pos = (f->flags & ST_APPEND) ? f->size : f->pos;
    if (len > (UINT32)SELF_FS_SLOT - pos) return ST_ENOSPC;
    copy_from_user(f->buf + pos, buf, len);
    if (pos + len > f->size) f->size = pos + len;
    f->pos    = pos + len;
    f->dirty  = 1;
    return (int)len;
}

static int s_close(int h) {
    SelfFile *f = handle(h);
    if (!f) return ST_EBADF;
    int rc = (f->kind == SFK_FILE) ? file_flush(f) : ST_OK;
    if (f->kind == SFK_PIPE && f->pbuf) { /* leak-safe simple: only free if this is the sole owner marker */ /* keep simple for now */ }
    f->used = 0; f->kind = SFK_FILE; f->buf = 0; f->vdata = 0; f->vlen = 0; f->pbuf=0; f->phead=f->ptail=f->pcap=0;
    return rc;
}

static int s_dup(int oldfd, int newfd_req){
    if(oldfd < 0 || oldfd >= SELF_MAX_HANDLES) return -1;
    SelfFile *src = &g_file[oldfd]; if(!src->used) return -1;
    int n = newfd_req;
    if(n < 0){
        for(n=0;n<SELF_MAX_HANDLES;n++) if(!g_file[n].used) break;
        if(n>=SELF_MAX_HANDLES) return -1;
    } else {
        if(n>=SELF_MAX_HANDLES) return -1;
        if(g_file[n].used && n!=oldfd) s_close(n);
    }
    g_file[n] = *src; g_file[n].used=1; return n;
}

static int s_pipe(int fds[2]){
    int a=-1,b=-1;
    for(int i=3;i<SELF_MAX_HANDLES;i++) if(!g_file[i].used){ if(a<0) a=i; else { b=i; break; } }
    if(a<0||b<0) return -1;
    UINT8 *buf = (UINT8*)kmalloc(4096); if(!buf) return -1;
    { UINT8 *pa=(UINT8*)&g_file[a], *pb=(UINT8*)&g_file[b]; for(UINT32 i=0;i<sizeof(g_file[a]);i++) pa[i]=0; for(UINT32 i=0;i<sizeof(g_file[b]);i++) pb[i]=0; }
    g_file[a].used=1; g_file[a].kind=SFK_PIPE; g_file[a].flags=ST_READ; g_file[a].pbuf=buf; g_file[a].pcap=4096; g_file[a].phead=0; g_file[a].ptail=0; g_file[a].pwrite_end=0;
    g_file[b].used=1; g_file[b].kind=SFK_PIPE; g_file[b].flags=ST_WRITE; g_file[b].pbuf=buf; g_file[b].pcap=4096; g_file[b].phead=0; g_file[b].ptail=0; g_file[b].pwrite_end=1;
    fds[0]=a; fds[1]=b; return 0;
}

static INT64 s_seek(int h, INT64 off) {
    SelfFile *f = handle(h);
    if (!f) return ST_EBADF;
    if (f->kind == SFK_DEVNULL || f->kind == SFK_DEVZERO || f->kind == SFK_DEVURND) return 0;
    if (off < 0) return ST_EINVAL;
    if (f->kind == SFK_PROC) { f->pos = (UINT32)off; if (f->pos > f->vlen) f->pos = f->vlen; return (INT64)f->pos; }
    if ((UINT64)off > (UINT64)SELF_FS_SLOT) return ST_EINVAL;
    f->pos = (UINT32)off;
    if (f->pos > f->size) f->size = f->pos;
    return off;
}

static int s_mkdir(const char *path) {
    if (!g_root_fs) return ST_EIO;
    char raw[SELF_PATH_MAX];
    if (copy_user_str(raw, sizeof(raw), path) < 0) return ST_EINVAL;
    if (!lemu_map_path(raw, sizeof(raw))) return ST_EACCES;
    SelfPath sp;
    int rc = path_resolve(raw, &sp);
    if (rc != ST_OK) return rc;
    if (fat32_mkdir(g_root_fs, sp.dir, sp.leaf) != 0) return ST_EIO;
    return ST_OK;
}

static int s_unlink(const char *path) {
    if (!g_root_fs) return ST_EIO;
    char raw[SELF_PATH_MAX];
    if (copy_user_str(raw, sizeof(raw), path) < 0) return ST_EINVAL;
    if (!lemu_map_path(raw, sizeof(raw))) return ST_EACCES;
    SelfPath sp;
    int rc = path_resolve(raw, &sp);
    if (rc != ST_OK) return rc;
    Fat32Entry e;
    rc = dir_find(sp.dir, sp.leaf, &e);
    if (rc != ST_OK) return rc;
    if (e.attr & 0x10) return ST_EINVAL;       /* not a file */
    return fat32_delete(g_root_fs, sp.dir, sp.leaf) == 0 ? ST_OK : ST_EIO;
}

static int linux_vopen(const char *path) {
    /* Virtual devices/proc for LEmu FULL. path is Linux-visible (untranslated). */
    int kind = -1; const char *vdata = 0; UINT32 vlen = 0;
    static const char proc_version[] = "Linux version 5.15.0-strangeos (strangeos) #1 SMP StrangeOS LEmu x86_64\n";
    static const char proc_cpuinfo[] = "processor\t: 0\nvendor_id\t: StrangeOS\nmodel name\t: LEmu Virtual CPU\nflags\t\t: fpu sse sse2 syscall nx\n\n";
    static const char proc_meminfo[] = "MemTotal:        4194304 kB\nMemFree:         2097152 kB\nMemAvailable:    2097152 kB\n";
    static const char proc_osrel[] = "NAME=StrangeOS\nID=strangeos\nPRETTY_NAME=\"StrangeOS 0.5 LEmu (TLwSE)\"\n";
    static const char proc_maps[] = "00400000-00410000 r-xp 00000000 00:00 0 /LAYERS/LEMU/app\n45000000-46000000 rw-p 00000000 00:00 0 [heap]\n46000000-4f000000 rw-p 00000000 00:00 0 [mmap]\n7ffffff00000-800000000000 rw-p 00000000 00:00 0 [stack]\n";
    static const char proc_mounts[] = "rootfs / rootfs rw 0 0\nfat /LAYERS/LEMU vfat rw 0 0\nproc /proc proc rw 0 0\ndevtmpfs /dev devtmpfs rw 0 0\n";
    static const char proc_stat[] = "cpu  0 0 0 0 0 0 0 0 0 0\ncpu0 0 0 0 0 0 0 0 0 0 0\nintr 0\nctxt 0\nbtime 0\nprocesses 1\nprocs_running 1\nprocs_blocked 0\n";
    static const char proc_uptime[] = "1.00 0.00\n";
    static const char proc_self_status[] = "Name:\tlemu\nUmask:\t0022\nState:\tR (running)\nTgid:\t1\nPid:\t1\nPPid:\t1\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\n";
    static const char proc_self_stat[] = "1 (lemu) R 1 1 1 0 -1 4194304 0 0 0 0 0 0 0 20 0 1 0 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    static const char etc_passwd[] = "root:x:0:0:root:/root:/bin/sh\n";
    static const char etc_group[] = "root:x:0:\n";
    static const char etc_hosts[] = "127.0.0.1 localhost\n::1 localhost\n";
    static const char etc_resolv[] = "nameserver 8.8.8.8\n";

    if (lemu_starts_ci(path, "/dev/null")) { kind = SFK_DEVNULL; }
    else if (lemu_starts_ci(path, "/dev/zero")) { kind = SFK_DEVZERO; }
    else if (lemu_starts_ci(path, "/dev/urandom") || lemu_starts_ci(path, "/dev/random")) { kind = SFK_DEVURND; }
    else if (lemu_starts_ci(path, "/dev/tty")) { kind = SFK_DEVNULL; }
    else if (lemu_starts_ci(path, "/proc/self/status") || lemu_starts_ci(path, "/proc/1/status")) { kind = SFK_PROC; vdata = proc_self_status; vlen = (UINT32)sizeof(proc_self_status)-1; }
    else if (lemu_starts_ci(path, "/proc/self/stat") || lemu_starts_ci(path, "/proc/1/stat")) { kind = SFK_PROC; vdata = proc_self_stat; vlen = (UINT32)sizeof(proc_self_stat)-1; }
    else if (lemu_starts_ci(path, "/proc/stat")) { kind = SFK_PROC; vdata = proc_stat; vlen = (UINT32)sizeof(proc_stat)-1; }
    else if (lemu_starts_ci(path, "/proc/uptime")) { kind = SFK_PROC; vdata = proc_uptime; vlen = (UINT32)sizeof(proc_uptime)-1; }
    else if (lemu_starts_ci(path, "/etc/hosts")) { kind = SFK_PROC; vdata = etc_hosts; vlen = (UINT32)sizeof(etc_hosts)-1; }
    else if (lemu_starts_ci(path, "/etc/resolv.conf")) { kind = SFK_PROC; vdata = etc_resolv; vlen = (UINT32)sizeof(etc_resolv)-1; }
    else if (lemu_starts_ci(path, "/proc/version")) { kind = SFK_PROC; vdata = proc_version; vlen = (UINT32)sizeof(proc_version)-1; }
    else if (lemu_starts_ci(path, "/proc/cpuinfo")) { kind = SFK_PROC; vdata = proc_cpuinfo; vlen = (UINT32)sizeof(proc_cpuinfo)-1; }
    else if (lemu_starts_ci(path, "/proc/meminfo")) { kind = SFK_PROC; vdata = proc_meminfo; vlen = (UINT32)sizeof(proc_meminfo)-1; }
    else if (lemu_starts_ci(path, "/proc/self/maps") || lemu_starts_ci(path, "/proc/1/maps")) { kind = SFK_PROC; vdata = proc_maps; vlen = (UINT32)sizeof(proc_maps)-1; }
    else if (lemu_starts_ci(path, "/proc/mounts") || lemu_starts_ci(path, "/proc/self/mounts")) { kind = SFK_PROC; vdata = proc_mounts; vlen = (UINT32)sizeof(proc_mounts)-1; }
    else if (lemu_starts_ci(path, "/proc/sys/kernel/osrelease") || lemu_starts_ci(path, "/etc/os-release")) { kind = SFK_PROC; vdata = proc_osrel; vlen = (UINT32)sizeof(proc_osrel)-1; }
    else if (lemu_starts_ci(path, "/etc/passwd")) { kind = SFK_PROC; vdata = etc_passwd; vlen = (UINT32)sizeof(etc_passwd)-1; }
    else if (lemu_starts_ci(path, "/etc/group")) { kind = SFK_PROC; vdata = etc_group; vlen = (UINT32)sizeof(etc_group)-1; }
    if (kind < 0) return -1;

    for (int i = 3; i < SELF_MAX_HANDLES; i++) {
        if (!g_file[i].used) {
            SelfFile *f = &g_file[i];
            f->used=1; f->kind=kind; f->flags=ST_READ|ST_WRITE; f->buf=0; f->dir=0; f->clus=0;
            f->size=0; f->pos=0; f->dirty=0; f->vdata=vdata; f->vlen=vlen; f->name[0]=0;
            return i;
        }
    }
    return -24; /* EMFILE */
}

static int linux_openat_path(const char *path, int lflags) {
    /* Check virtual first (Linux-visible path) */
    int v = linux_vopen(path);
    if (v >= -1 && v != -1) return v;
    if (v == -1) { /* not virtual, fall through to FAT */ }
    /* Map flags: Linux O_RDONLY=0,O_WRONLY=1,O_RDWR=2,O_CREAT=0100,O_APPEND=02000 */
    int flags = 0;
    int acc = lflags & 3;
    if (acc == 0) flags |= ST_READ;
    else if (acc == 1) flags |= ST_WRITE;
    else flags |= ST_READ | ST_WRITE;
    if (lflags & 02000) flags |= ST_APPEND;
    /* If O_CREAT and file missing, we need to handle - s_open creates when ST_WRITE */
    int fd = s_open_raw(path, flags);
    if (fd < 0 && g_lemu_mode) {
        /* fallback: try same basename under /LAYERS/LEMU/lib64 and /lib */
        const char *base = path;
        for (const char *q=path; q && *q; q++) if (*q=='/') base=q+1;
        if (base && *base) {
            char alt[SELF_PATH_MAX];
            const char *prefs[] = { "/LAYERS/LEMU/lib64/", "/LAYERS/LEMU/lib/", "/LAYERS/LEMU/usr/lib/", 0 };
            for (int pi=0; prefs[pi]; pi++) {
                int ai=0; const char *pr=prefs[pi]; while(pr[ai] && ai<SELF_PATH_MAX-1){alt[ai]=pr[ai]; ai++;}
                int bi=0; while(base[bi] && ai<SELF_PATH_MAX-1){alt[ai++]=base[bi++];} alt[ai]=0;
                fd = s_open_raw(alt, flags);
                if (fd >= 0) { fbcon_dbg("lemu: open fallback ok "); fbcon_dbg(alt); fbcon_dbg("\n"); return fd; }
                fbcon_dbg("lemu: open fallback fail "); fbcon_dbg(alt); fbcon_dbg(" rc="); { char b[12]; int n=0; int v=fd; if(v<0){fbcon_dbg("-"); v=-v;} if(v==0)b[n++]='0'; while(v){b[n++]=(char)('0'+v%10); v/=10;} while(n--){char c[2];c[0]=b[n];c[1]=0;fbcon_dbg(c);} } fbcon_dbg("\n");
            }
        }
        fbcon_dbg("lemu: open fail "); fbcon_dbg(path?path:"(null)"); fbcon_dbg("\n");
    }
    return fd;
}

UINT64 linux_syscall_dispatch(LinuxSyscallArgs *a) {
    UINT64 n = a->num;
    switch (n) {
    case 0: { /* read */
        int fd = (int)a->rdi; void *buf = (void *)(UINTN)a->rsi; UINT64 len = a->rdx;
        if (fd >= 128 && fd < 136) {
            x11_pump(); int rc=x11_client_poll(fd-128, buf, (int)(len>0x7fffffff?0x7fffffff:len));
            if(rc<=0){ for(int w=0; w<200 && rc<=0; w++){ extern void thread_yield(void); thread_yield(); x11_pump(); rc=x11_client_poll(fd-128, buf, (int)(len>0x7fffffff?0x7fffffff:len)); } }
            if(rc<=0) return (UINT64)-(INT64)11;
            return (UINT64)rc;
        }
        if (fd == 0) return 0; /* EOF */
        if (fd == 1 || fd == 2) return (UINT64)-(INT64)9;
        int rc = s_read(fd, buf, (UINT32)(len > 0x7fffffff ? 0x7fffffff : len));
        if (rc < 0) { /* map ST errors to -errno roughly */ return (UINT64)-(INT64)(rc == ST_EBADF ? 9 : 5); }
        return (UINT64)rc;
    }
    case 1: { /* write */
        int fd = (int)a->rdi;
        const char *buf = (const char *)(UINTN)a->rsi;
        UINT64 len = a->rdx;
        if (fd >= 128 && fd < 136) { x11_pump(); int rc=x11_client_feed(fd-128, buf, (int)(len>0x7fffffff?0x7fffffff:len)); if(rc<0) return (UINT64)-(INT64)5; return (UINT64)rc; }
        if (fd == 1 || fd == 2) {
            if (!buf || !ptr_ok_range(buf, len > 4096 ? 4096 : (UINT32)len)) return (UINT64)-(INT64)14;
            if (len > 4096) len = 4096;
            for (UINT64 i = 0; i < len; i++) { char c = buf[i]; fbcon_putc(c); }
            fbcon_flush();
            return len;
        }
        int rc = s_write(fd, buf, (UINT32)(len > 0x7fffffff ? 0x7fffffff : len));
        if (rc < 0) return (UINT64)-(INT64)(rc == ST_EBADF ? 9 : 5);
        return (UINT64)rc;
    }
    case 2: { /* open */
        const char *path = (const char *)(UINTN)a->rdi; int flags = (int)a->rsi;
        char tmp[SELF_PATH_MAX]; if (copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int fd = linux_openat_path(tmp, flags);
        if (fd < 0) return (UINT64)-(INT64)(fd == ST_ENOENT ? 2 : fd == ST_EACCES ? 13 : 2);
        return (UINT64)(UINT64)fd;
    }
    case 3: { /* close */
        int fd = (int)a->rdi; if (fd>=0 && fd<=2) return 0;
        if (fd >= 128 && fd < 136) return 0; /* x11 shim */
        int rc = s_close(fd); return rc < 0 ? (UINT64)-(INT64)9 : 0;
    }
    case 5: { /* fstat */
        int fd = (int)a->rdi; UINT8 *st = (UINT8 *)(UINTN)a->rsi;
        if (!st) return (UINT64)-(INT64)14;
        for (int i=0;i<144;i++) st[i]=0;
        /* st_dev 0, st_ino 8, st_nlink 16, st_mode 24, st_size 48 */
        UINT32 mode = 0100644; UINT64 size = 0; UINT64 ino = 0;
        if (fd==0||fd==1||fd==2) { mode = 0020660; ino = (UINT64)(fd + 3); }
        else { SelfFile *f = handle(fd); if (!f) return (UINT64)-(INT64)9; size = f->size; if (f->kind!=SFK_FILE) mode=0020666; ino = f->clus ? (UINT64)f->clus : ((UINT64)fd + 0x100); }
        *(UINT64*)(st+0)  = 1; /* st_dev */
        *(UINT64*)(st+8)  = ino;
        *(UINT32*)(st+24) = mode; *(UINT64*)(st+16) = 1; *(UINT64*)(st+48) = size;
        *(UINT64*)(st+56) = 512; /* st_blksize */
        *(UINT64*)(st+64) = (size + 511) / 512; /* st_blocks */
        return 0;
    }
    case 8: { /* lseek */
        int fd=(int)a->rdi; INT64 off=(INT64)a->rsi; int wh=(int)a->rdx;
        SelfFile *f = handle(fd); if (!f) return (UINT64)-(INT64)9;
        INT64 base = 0; if (wh==1) base=f->pos; else if (wh==2) base=(f->kind==SFK_PROC)?f->vlen:f->size;
        INT64 np = base + off; if (np<0) np=0; INT64 r = s_seek(fd,np); if (r<0) return (UINT64)-(INT64)22; return (UINT64)r;
    }
    case 16: { /* ioctl */
        int req = (int)a->rsi;
        if (req == 0x5413) { /* TIOCGWINSZ */
            UINT16 *ws = (UINT16*)(UINTN)a->rdx; if (ws){ ws[0]=25; ws[1]=80; ws[2]=0; ws[3]=0; } return 0;
        }
        if (req == 0x5411) return 0; /* TIOCGPGRP stub */
        if (req == 0x5410) return 0; /* TIOCSPGRP stub */
        if (req == 0x5401) return 0; /* TCGETS stub */
        if (req == 0x5402 || req == 0x5403 || req == 0x5404) return 0; /* TCSETS* stub */
        if (req == 0x5421) return 0; /* FIONBIO */
        if (req == 0x541B) return 0; /* FIONREAD stub */
        return (UINT64)-(INT64)25; /* ENOTTY */
    }
    case 79: { /* getcwd */
        char *buf=(char*)(UINTN)a->rdi; UINT64 len=a->rsi; const char *cwd = g_lemu_cwd[0]?g_lemu_cwd:"/";
        if (!buf||len<2) return (UINT64)-(INT64)34;
        int i=0; while(cwd[i] && (UINT64)i+1<len){buf[i]=cwd[i];i++;} buf[i]=0; return (UINT64)(UINTN)buf;
    }
    case 257: { /* openat */
        /* int dirfd, const char *path, int flags, mode */
        const char *path = (const char *)(UINTN)a->rsi; int flags = (int)a->rdx;
        char tmp[SELF_PATH_MAX]; if (copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int fd = linux_openat_path(tmp, flags);
        if (fd < 0) return (UINT64)-(INT64)(fd == ST_ENOENT ? 2 : fd == ST_EACCES ? 13 : 2);
        return (UINT64)(UINT64)fd;
    }
    case 4: /* stat */ case 6: /* lstat */ {
        const char *path = (const char *)(UINTN)a->rdi; UINT8 *st = (UINT8 *)(UINTN)a->rsi;
        if (!st) return (UINT64)-(INT64)14;
        for(int i=0;i<144;i++) st[i]=0;
        char tmp[SELF_PATH_MAX]; if (copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int v = linux_vopen(tmp);
        if (v >= 0) { SelfFile *f=handle(v); UINT64 sz=f?f->vlen:0; *(UINT64*)(st+0)=1; *(UINT64*)(st+8)=0x7000+(UINT64)v; *(UINT32*)(st+24)=0020666; *(UINT64*)(st+16)=1; *(UINT64*)(st+48)=sz; *(UINT64*)(st+56)=512; *(UINT64*)(st+64)=(sz+511)/512; s_close(v); return 0; }
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        SelfPath sp; if (path_resolve(raw,&sp)!=ST_OK) return (UINT64)-(INT64)2;
        Fat32Entry e; if (dir_find(sp.dir,sp.leaf,&e)!=ST_OK) return (UINT64)-(INT64)2;
        UINT64 sz=e.size; UINT64 ino = e.first_cluster ? (UINT64)e.first_cluster : ((UINT64)sp.dir ^ 0x5000);
        *(UINT64*)(st+0)=1; *(UINT64*)(st+8)=ino; *(UINT32*)(st+24) = (e.attr&0x10)?0040755:0100644; *(UINT64*)(st+16)=1; *(UINT64*)(st+48)=sz; *(UINT64*)(st+56)=512; *(UINT64*)(st+64)=(sz+511)/512;
        return 0;
    }
    case 21: /* access */ case 269: /* faccessat */ {
        const char *path = (const char *)(UINTN)((n==21)?a->rdi:a->rsi);
        char tmp[SELF_PATH_MAX]; if (copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int v = linux_vopen(tmp); if (v>=0){ s_close(v); return 0; }
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        SelfPath sp; if (path_resolve(raw,&sp)!=ST_OK) return (UINT64)-(INT64)2;
        Fat32Entry e; if (dir_find(sp.dir,sp.leaf,&e)!=ST_OK) return (UINT64)-(INT64)2;
        return 0;
    }
    case 89: /* readlink */ case 267: /* readlinkat */ {
        const char *path = (const char *)(UINTN)((n==89)?a->rdi:a->rsi);
        char tmp[SELF_PATH_MAX]; if (copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char *out = (char *)(UINTN)((n==89)?a->rsi:a->rdx);
        UINT64 bufsz = (UINT64)((n==89)?a->rdx:a->r10);
        const char *val = 0;
        if (lemu_starts_ci(tmp, "/proc/self/exe")) val = g_lemu_exe_path[0]?g_lemu_exe_path:"/LAYERS/LEMU/ELF";
        else if (lemu_starts_ci(tmp, "/proc/self/cwd")) val = g_lemu_cwd[0]?g_lemu_cwd:"/";
        else if (lemu_starts_ci(tmp, "/proc/self/root")) val = "/";
        else if (lemu_starts_ci(tmp, "/proc/self/fd/0") || lemu_starts_ci(tmp, "/proc/self/fd/1") || lemu_starts_ci(tmp, "/proc/self/fd/2")) val = "/dev/tty";
        else if (lemu_starts_ci(tmp, "/proc/")) return (UINT64)-(INT64)22;
        if (!val) return (UINT64)-(INT64)22; /* EINVAL (not a symlink) */
        UINT64 ncpy = 0; while(val[ncpy] && ncpy < bufsz) { out[ncpy]=val[ncpy]; ncpy++; }
        return ncpy;
    }
    case 262: { /* newfstatat */
        const char *path = (const char *)(UINTN)a->rsi; UINT8 *st = (UINT8 *)(UINTN)a->rdx;
        int flags = (int)a->r10;
        if (!st) return (UINT64)-(INT64)14;
        for (int i=0;i<144;i++) st[i]=0;
        char tmp[SELF_PATH_MAX]; tmp[0]=0; if (path && copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        /* AT_EMPTY_PATH */
        if ((flags & 0x1000) && (!tmp[0] || (tmp[0]=='.' && tmp[1]==0))) {
            int fd = (int)a->rdi;
            UINT32 mode = 0100644; UINT64 size = 0; UINT64 ino = 0;
            if (fd==0||fd==1||fd==2) { mode = 0020660; ino = (UINT64)(fd + 3); }
            else { SelfFile *f = handle(fd); if (!f) return (UINT64)-(INT64)9; size = f->size; if (f->kind!=SFK_FILE) mode=0020666; ino = f->clus ? (UINT64)f->clus : ((UINT64)fd + 0x100); }
            *(UINT64*)(st+0)=1; *(UINT64*)(st+8)=ino; *(UINT32*)(st+24)=mode; *(UINT64*)(st+16)=1; *(UINT64*)(st+48)=size; *(UINT64*)(st+56)=512; *(UINT64*)(st+64)=(size+511)/512;
            return 0;
        }
        int v = linux_vopen(tmp);
        if (v >= 0) { SelfFile *f=handle(v); UINT64 sz=f?f->vlen:0; *(UINT64*)(st+0)=1; *(UINT64*)(st+8)=0x7000+(UINT64)v; *(UINT32*)(st+24)=0020666; *(UINT64*)(st+16)=1; *(UINT64*)(st+48)=sz; *(UINT64*)(st+56)=512; *(UINT64*)(st+64)=(sz+511)/512; s_close(v); return 0; }
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        SelfPath sp; if (path_resolve(raw,&sp)!=ST_OK) return (UINT64)-(INT64)2;
        Fat32Entry e; if (dir_find(sp.dir,sp.leaf,&e)!=ST_OK) return (UINT64)-(INT64)2;
        UINT64 sz=e.size; UINT64 ino = e.first_cluster ? (UINT64)e.first_cluster : ((UINT64)sp.dir ^ 0x5000);
        *(UINT64*)(st+0)=1; *(UINT64*)(st+8)=ino; *(UINT32*)(st+24) = (e.attr&0x10)?0040755:0100644; *(UINT64*)(st+16)=1; *(UINT64*)(st+48)=sz; *(UINT64*)(st+56)=512; *(UINT64*)(st+64)=(sz+511)/512;
        return 0;
    }
    case 60: /* exit */
    case 231: /* exit_group */
        if (g_lemu_mode) { fbcon_dbg("linux: exit code="); char bb[16]; int nn=0; INT64 vv=(INT64)a->rdi; if(vv<0){fbcon_dbg("-"); vv=-vv;} if(vv==0)bb[nn++]='0'; while(vv){bb[nn++]=(char)('0'+vv%10); vv/=10;} while(nn--){char c[2];c[0]=bb[nn];c[1]=0;fbcon_dbg(c);} fbcon_dbg("\n"); }
        fbcon_puts("linux: exit\n");
        fbcon_flush();
        if (g_linux_syscall_frame) {
            g_self_user_rsp = g_linux_syscall_frame;
            self_user_kill(); /* does not return */
        }
        return 0;
    case 12: /* brk */
        return linux_sys_brk(a->rdi);
    case 158: { /* arch_prctl */
        if (a->rdi == 0x1002) { /* ARCH_SET_FS */
            UINT32 lo = (UINT32)a->rsi, hi = (UINT32)(a->rsi >> 32);
            __asm__ __volatile__("wrmsr" :: "c"(0xC0000100u), "a"(lo), "d"(hi));
            if (g_lemu_mode) { fbcon_dbg("lemu: ARCH_SET_FS ok\n"); }
            return 0;
        }
        if (a->rdi == 0x1003) { /* ARCH_GET_FS */
            UINT64 *p = (UINT64 *)(UINTN)a->rsi;
            UINT32 lo, hi;
            __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000100u));
            if (p) *p = ((UINT64)hi << 32) | lo;
            return 0;
        }
        return (UINT64)-(INT64)22; /* EINVAL */
    }
    case 218: /* set_tid_address */
        return 1;
    case 273: /* set_robust_list */
        return 0;
    case 334: /* rseq */
        return (UINT64)-(INT64)38; /* ENOSYS, musl handles */
    case 63: { /* uname */
        /* minimal struct utsname: 6 fields of 65 chars */
        char (*u)[65] = (char (*)[65])(UINTN)a->rdi;
        if (!u) return (UINT64)-(INT64)14;
        for (int f = 0; f < 6; f++) for (int i = 0; i < 65; i++) u[f][i] = 0;
        const char *vals[6] = {"StrangeOS","strangeos","0.5","StrangeOS 0.5 TLwSE","x86_64",""};
        for (int f = 0; f < 6; f++) {
            int i = 0; while (vals[f][i] && i < 64) { u[f][i] = vals[f][i]; i++; }
        }
        return 0;
    }
    case 39: /* getpid */
        return 1;
    case 102: /* getuid */
    case 104: /* getgid */
    case 107: /* geteuid */
    case 108: /* getegid */
        return 0;
    case 13: { /* rt_sigaction */
        void *oldact=(void*)(UINTN)a->rdx; UINT64 actsz=a->r10;
        if(oldact && actsz>=8){ UINT8 *p=(UINT8*)oldact; for(UINT64 i=0;i<actsz && i<32;i++) p[i]=0; }
        return 0;
    }
    case 14: { /* rt_sigprocmask */
        void *oldset=(void*)(UINTN)a->rdx; UINT64 sigsetsize=a->r10;
        if(oldset && sigsetsize>0){ UINT8 *p=(UINT8*)oldset; for(UINT64 i=0;i<sigsetsize && i<16;i++) p[i]=0; }
        return 0;
    }
    case 131: { /* sigaltstack */ void *old=(void*)(UINTN)a->rsi; if(old){ UINT8 *p=(UINT8*)old; for(int i=0;i<24;i++) p[i]=0; } return 0; }
    case 200: /* tkill */ return 0;
    case 228: /* clock_gettime */ {
        /* struct timespec { long tv_sec; long tv_nsec; } */
        UINT64 *ts = (UINT64 *)(UINTN)a->rsi;
        if (ts) { ts[0] = pit_uptime_ms() / 1000ULL; ts[1] = (pit_uptime_ms() % 1000ULL) * 1000000ULL; }
        return 0;
    }
    case 96: { /* gettimeofday */
        UINT64 *tv=(UINT64*)(UINTN)a->rdi;
        if(tv){ UINT64 ms=pit_uptime_ms(); tv[0]=ms/1000ULL; tv[1]=(ms%1000ULL)*1000ULL; }
        return 0;
    }
    case 230: { /* clock_nanosleep */
        UINT64 *ts=(UINT64*)(UINTN)a->rdx;
        if(ts){ extern void kernel_stall(UINT64 us); UINT64 ns=ts[0]*1000000000ULL+ts[1]; UINT64 us=ns/1000ULL; if(us>1000000ULL) us=1000000ULL; kernel_stall(us); }
        return 0;
    }
    case 35: /* nanosleep */ {
        extern void kernel_stall(UINT64 us);
        UINT64 *ts = (UINT64 *)(UINTN)a->rdi;
        if (ts) {
            UINT64 ns = ts[0] * 1000000000ULL + ts[1];
            UINT64 us = ns / 1000ULL;
            if (us > 1000000ULL) us = 1000000ULL;
            kernel_stall(us);
        }
        return 0;
    }
    case 9: { /* mmap(addr,len,prot,flags,fd,off) - minimal */
        UINT64 len = a->rsi;
        int flags = (int)a->r10;
        int fd = (int)a->r8;
        UINT64 off = a->r9;
        if (len == 0) return (UINT64)-(INT64)22;
        len = (len + 0xFFFULL) & ~0xFFFULL;
        static UINT64 mmap_next = 0x46000000ULL;
        UINT64 addr = mmap_next;
        if (flags & 0x10) { /* MAP_FIXED */ addr = a->rdi; }
        if (!(flags & 0x10)) {
            if (addr + len > 0x4F000000ULL) { if(g_lemu_mode) fbcon_dbg("mmap: ENOMEM\n"); return (UINT64)-(INT64)12; }
            mmap_next += len;
        } else {
            if (addr < 0x100000ULL || addr + len > 0x50000000ULL) return (UINT64)-(INT64)22;
        }
        paging_make_user(addr, (UINTN)len);
        paging_set_range_flags(addr, (UINTN)len, PTE_USER | PTE_WRITE);
        int fixed = (flags & 0x10) ? 1 : 0;
        int anon  = (flags & 0x20) ? 1 : 0;
        static UINT64 s_last_mmap_file_base = 0;
        static int s_last_mmap_fd = -1;
        /* MAP_FIXED file-backed: copy from the first whole-file mmap (fast; handles p_vaddr!=p_offset). */
        if (fixed && !anon && fd >= 0 && s_last_mmap_fd == fd && s_last_mmap_file_base) {
            /* Copy file bytes, then zero BSS tail (no pre-zero: dst may overlap src). */
            UINT64 want = 0;
            SelfFile *f = handle(fd);
            if (f && (UINT64)off < f->size) {
                want = len;
                UINT64 avail = (UINT64)f->size - (UINT64)off;
                if (want > avail) want = avail;
                UINT8 *src = (UINT8 *)(UINTN)(s_last_mmap_file_base + off);
                UINT8 *dst = (UINT8 *)(UINTN)addr;
                if (dst == src) {
                    /* nothing */
                } else if (dst < src || dst >= src + want) {
                    for (UINT64 _i=0; _i < want; _i++) dst[_i] = src[_i];
                } else {
                    /* overlap: copy backward */
                    for (UINT64 _i = want; _i > 0; _i--) dst[_i-1] = src[_i-1];
                }
            }
            /* BSS tail */
            for (UINT64 _i = want; _i < len; _i++) ((volatile UINT8*)(UINTN)addr)[_i] = 0;
        } else {
            /* anon or non-fixed: zero then (if file-backed non-fixed) load */
            if (!(fixed && fd >= 0)) {
                for(UINT64 _i=0;_i<len;_i++) ((volatile UINT8*)(UINTN)addr)[_i]=0;
            }
            if (!anon && fd >= 0 && !fixed) {
                SelfFile *f = handle(fd);
                if (f && f->kind == SFK_FILE && g_root_fs) {
                    UINT64 want = len;
                    if ((UINT64)off < f->size) {
                        UINT64 avail = (UINT64)f->size - (UINT64)off;
                        if (want > avail) want = avail;
                        UINTN got = 0;
                        fat32_read_at(g_root_fs, f->clus, f->size, (UINT32)off,
                                      (void *)(UINTN)addr, (UINTN)want, &got);
                    }
                    s_last_mmap_file_base = addr;
                    s_last_mmap_fd = fd;
                }
            }
        }
        return addr;
    }
    case 10: /* mprotect */ return 0;
    case 11: /* munmap */ return 0;
    case 28: /* madvise */ return 0;
    case 20: { /* writev */
        int fd = (int)a->rdi;
        const void *iov = (const void *)(UINTN)a->rsi;
        int cnt = (int)a->rdx;
        if (fd >= 128 && fd < 136) {
            x11_pump(); long total = 0;
            for (int i = 0; i < cnt && i < 16; i++) {
                const UINT64 *v = (const UINT64 *)((const char *)iov + i * 16);
                const char *buf = (const char *)(UINTN)v[0];
                UINT64 len = v[1];
                if (!buf || !len) continue;
                int rc = x11_client_feed(fd-128, buf, (int)len);
                if (rc < 0) return (UINT64)-(INT64)5;
                total += rc;
            }
            return (UINT64)total;
        }
        if (fd != 1 && fd != 2) return (UINT64)-(INT64)9;
        UINT64 total = 0;
        for (int i = 0; i < cnt && i < 16; i++) {
            const UINT64 *v = (const UINT64 *)((const char *)iov + i * 16);
            const char *buf = (const char *)(UINTN)v[0];
            UINT64 len = v[1];
            for (UINT64 j = 0; j < len && j < 4096; j++) fbcon_putc(buf[j]);
            total += len;
        }
        fbcon_flush();
        return total;
    }
    /* case 72 fcntl handled above */
    case 157: { /* prctl minimal */
        int op=(int)a->rdi;
        if(op==15){ /* PR_SET_NAME */ return 0; }
        if(op==16){ /* PR_GET_NAME */ char *n=(char*)(UINTN)a->rsi; if(n){ const char *sname="lemu"; int i=0; while(sname[i]&&i<15){n[i]=sname[i];i++;} n[i]=0; } return 0; }
        if(op==28) return 0; /* PR_CAPSET_READ (pretend) */
        if(op==25) return (UINT64)-(INT64)22; /* PR_CAPBSET_DROP */
        return 0;
    }
    case 302: { /* prlimit64 */
        UINT64 *rl = (UINT64*)(UINTN)a->rsi; /* old_limit */
        UINT64 *rl2 = (UINT64*)(UINTN)a->rdx; /* new_limit ignored */
        (void)rl2;
        if (rl) { rl[0] = 1024*1024; rl[1] = 1024*1024; }
        return 0;
    }
    case 318: /* getrandom */ {
        UINT8 *buf = (UINT8 *)(UINTN)a->rdi; UINT64 len = a->rsi;
        UINT64 x = g_sys.tsc ? g_sys.tsc() : 88172645463393265ULL;
        for (UINT64 i = 0; i < len; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; buf[i] = (UINT8)x; x += i*131 + 7; }
        return (UINT64)len;
    }
    case 217: { /* getdents64 */
        int fd = (int)a->rdi; UINT8 *dirp = (UINT8 *)(UINTN)a->rsi; UINT64 count = a->rdx;
        SelfFile *f = handle(fd);
        if (!f || f->kind != SFK_DIR) return (UINT64)-(INT64)9;
        if (!dirp || count < 32) return (UINT64)-(INT64)22;
        static Fat32Entry ents[64];
        int n = fat32_list(g_root_fs, f->clus, ents, 64);
        if (n < 0) return (UINT64)-(INT64)5;
        UINT64 off = 0;
        int idx = (int)f->pos; /* 0=. 1=.. 2+=entries */
        while (idx < n + 2) {
            const char *name;
            UINT8 dtype = 8;
            if (idx == 0) { name = "."; dtype = 4; }
            else if (idx == 1) { name = ".."; dtype = 4; }
            else { name = ents[idx-2].name; dtype = (ents[idx-2].attr & 0x10) ? 4 : 8; }
            int namelen = 0; while (name[namelen]) namelen++;
            int reclen = 19 + namelen + 1;
            reclen = (reclen + 7) & ~7;
            if (off + (UINT64)reclen > count) break;
            UINT8 *rec = dirp + off;
            for (int z=0; z<reclen; z++) rec[z]=0;
            *(UINT64*)(rec+0) = (UINT64)(idx+1);
            *(UINT64*)(rec+8) = (UINT64)(idx+1);
            *(UINT16*)(rec+16) = (UINT16)reclen;
            rec[18] = dtype;
            for (int z=0; z<=namelen; z++) rec[19+z] = (UINT8)name[z];
            off += (UINT64)reclen;
            idx++;
        }
        f->pos = (UINT32)idx;
        return off;
    }
    case 17: { /* pread64 */
        int fd=(int)a->rdi; void *buf=(void*)(UINTN)a->rsi; UINT32 len=(UINT32)a->rdx; /* off in r10 */
        SelfFile *f=handle(fd); if(!f) return (UINT64)-(INT64)9;
        UINT32 oldp=f->pos; f->pos=(UINT32)a->r10; int rc=s_read(fd,buf,len); f->pos=oldp; 
        if(rc<0) return (UINT64)-(INT64)5; return (UINT64)rc;
    }
    case 18: { /* pwrite64 */
        int fd=(int)a->rdi; const void *buf=(const void*)(UINTN)a->rsi; UINT32 len=(UINT32)a->rdx;
        SelfFile *f=handle(fd); if(!f) return (UINT64)-(INT64)9;
        UINT32 old=f->pos; f->pos=(UINT32)a->r10; int rc=s_write(fd,buf,len); f->pos=old;
        if(rc<0) return (UINT64)-(INT64)5; return (UINT64)rc;
    }
    case 19: { /* readv */
        int fd=(int)a->rdi; const void *iov=(const void*)(UINTN)a->rsi; int cnt=(int)a->rdx;
        if(fd>=128&&fd<136){
            x11_pump(); long total=0;
            for(int i=0;i<cnt && i<16;i++){ const UINT64 *v=(const UINT64*)((const char*)iov+i*16);
                int rc=x11_client_poll(fd-128,(void*)(UINTN)v[0],(int)v[1]); if(rc>0){ total+=rc; break; } }
            if(total<=0){ for(int w=0; w<200 && total<=0; w++){ extern void thread_yield(void); thread_yield(); x11_pump(); for(int i=0;i<cnt&&i<16;i++){ const UINT64 *v=(const UINT64*)((const char*)iov+i*16); int rc=x11_client_poll(fd-128,(void*)(UINTN)v[0],(int)v[1]); if(rc>0){ total+=rc; break; } } } }
            if(total<=0) return (UINT64)-(INT64)11;
            return (UINT64)total;
        }
        UINT64 total=0; for(int i=0;i<cnt && i<16;i++){ const UINT64 *v=(const UINT64*)((const char*)iov+i*16);
            int rc=s_read(fd,(void*)(UINTN)v[0],(UINT32)v[1]); if(rc<0) return total?total:(UINT64)-(INT64)5; total+= (UINT64)rc; if((UINT64)rc < v[1]) break; }
        return total;
    }
    case 24: /* sched_yield */ { extern void thread_yield(void); thread_yield(); return 0; }
    case 80: { /* chdir */
        const char *path=(const char*)(UINTN)a->rdi; char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int i=0; while(tmp[i] && i<127){ g_lemu_cwd[i]=tmp[i]; i++; } g_lemu_cwd[i]=0; return 0; }
    case 82: { /* rename (minimal copy+delete, same fs) */
        const char *oldp=(const char*)(UINTN)a->rdi; const char *newp=(const char*)(UINTN)a->rsi;
        char ot[SELF_PATH_MAX], nt[SELF_PATH_MAX]; if(copy_user_str(ot,sizeof(ot),oldp)<0||copy_user_str(nt,sizeof(nt),newp)<0) return (UINT64)-(INT64)14;
        char oraw[SELF_PATH_MAX], nraw[SELF_PATH_MAX]; int i=0; while(ot[i]&&i<SELF_PATH_MAX-1){oraw[i]=ot[i];i++;} oraw[i]=0; i=0; while(nt[i]&&i<SELF_PATH_MAX-1){nraw[i]=nt[i];i++;} nraw[i]=0;
        if(!lemu_map_path(oraw,sizeof(oraw))) return (UINT64)-(INT64)13;
        if(!lemu_map_path(nraw,sizeof(nraw))) return (UINT64)-(INT64)13;
        /* try simple case: open/read/write/delete */
        int in=s_open(oraw, 0); if(in<0) return (UINT64)-(INT64)2;
        /* get size by seeking */
        INT64 sz = s_seek(in, 0); /* returns 0? */
        /* seek not giving size; read in chunks */
        extern void *kmalloc(UINTN size); extern void kfree(void *p);
        UINT32 cap = 64*1024; UINT8 *buf=(UINT8*)kmalloc(cap); if(!buf){ s_close(in); return (UINT64)-(INT64)12; }
        UINT32 total=0;
        for(;;){
            if(total==cap){ UINT32 ncap=cap*2; UINT8 *nb=(UINT8*)kmalloc(ncap); if(!nb){ kfree(buf); s_close(in); return (UINT64)-(INT64)12; }
                for(UINT32 k=0;k<total;k++) nb[k]=buf[k]; kfree(buf); buf=nb; cap=ncap; }
            int r=s_read(in, buf+total, cap-total); if(r<=0) break; total += (UINT32)r; if((UINT32)r < cap-total) break; if(total>=8*1024*1024) break;
        }
        s_close(in);
        /* delete dest if exists then write */
        s_unlink(nraw);
        int out=s_open(nraw, 1|2); /* CREATE|WRITE */
        if(out<0){ kfree(buf); return (UINT64)-(INT64)2; }
        UINT32 off=0; while(off<total){ int w=s_write(out, buf+off, total-off); if(w<=0){ s_close(out); kfree(buf); return (UINT64)-(INT64)5; } off+=(UINT32)w; }
        s_close(out); kfree(buf);
        s_unlink(oraw);
        return 0;
    }
    case 83: { /* mkdir */
        const char *path=(const char*)(UINTN)a->rdi; char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        int rc=s_mkdir(raw); return rc<0?(UINT64)-(INT64)5:0;
    }
    case 84: /* rmdir */ case 87: { /* unlink/rmdir */
        const char *path=(const char*)(UINTN)a->rdi; char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        int rc=s_unlink(raw); return rc<0?(UINT64)-(INT64)2:0;
    }

    case 99: { /* sysinfo */
        UINT8 *p=(UINT8*)(UINTN)a->rdi; if(p){ for(int i=0;i<112;i++) p[i]=0;
          *(UINT64*)(p+0)= (g_sys.uptime_ms?g_sys.uptime_ms():0)/1000; /* uptime */
          *(UINT64*)(p+32)=256ULL*1024*1024; /* totalram */
          *(UINT64*)(p+40)=128ULL*1024*1024; /* freeram */
          *(UINT64*)(p+64)=0; /* totalswap */
          *(UINT64*)(p+72)=0; /* freeswap */
          *(UINT16*)(p+104)=1; /* procs */
          *(UINT32*)(p+108)=4096; /* mem_unit */
        } return 0; }
    case 110: /* getppid */ return 1;
    case 111: /* getpgrp */ return 1;
    case 124: /* getsid */ return 1;
    case 137: case 138: { /* statfs/fstatfs */
        UINT8 *p=(UINT8*)(UINTN)a->rsi;
        if(p){
            for(int i=0;i<120;i++) p[i]=0;
            /* f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree */
            *(UINT64*)(p+0) = 0x4d44; /* MSDOS_SUPER_MAGIC-ish */
            *(UINT64*)(p+8) = 512;
            *(UINT64*)(p+16)= 65536;
            *(UINT64*)(p+24)= 32768;
            *(UINT64*)(p+32)= 32768;
            *(UINT64*)(p+40)= 1024;
            *(UINT64*)(p+48)= 512;
            *(UINT64*)(p+56)= 255; /* f_namelen */
        }
        return 0; }
    case 202: { /* futex minimal */
        UINT32 *uaddr=(UINT32*)(UINTN)a->rdi; int op=(int)a->rsi; UINT32 val=(UINT32)a->rdx;
        int cmd = op & 127; /* mask PRIVATE/CLOCK_REALTIME */
        if(cmd==0){ /* FUTEX_WAIT */
            if(!uaddr) return (UINT64)-(INT64)14;
            if(*uaddr != val) return (UINT64)-(INT64)11; /* EAGAIN */
            /* no real wait; yield once and pretend woken */
            extern void thread_yield(void); thread_yield();
            return 0;
        }
        if(cmd==1) return 0; /* FUTEX_WAKE: 0 waiters */
        if(cmd==9) return 0; /* FUTEX_WAIT_BITSET */
        if(cmd==10) return 0; /* FUTEX_WAKE_BITSET */
        return 0; /* other futex ops: no-op */
    }
    case 263: { /* unlinkat */
        const char *path=(const char*)(UINTN)a->rsi; char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        int rc=s_unlink(raw); return rc<0?(UINT64)-(INT64)2:0;
    }
    case 293: { /* pipe2 */
        int *fds=(int*)(UINTN)a->rdi; int tmp[2]; if(s_pipe(tmp)<0) return (UINT64)-(INT64)24;
        fds[0]=tmp[0]; fds[1]=tmp[1]; return 0; }
    case 22: { /* pipe */
        int *fds=(int*)(UINTN)a->rdi; int tmp[2]; if(s_pipe(tmp)<0) return (UINT64)-(INT64)24;
        fds[0]=tmp[0]; fds[1]=tmp[1]; return 0; }
    case 23: /* select */ return 1;
    case 32: /* dup */ { int old=(int)a->rdi; if(old>=0&&old<=2) return (UINT64)old; int r=s_dup(old,-1); if(r<0) return (UINT64)-(INT64)9; return (UINT64)r; }
    case 33: /* dup2 */ { int oldfd=(int)a->rdi, newfd=(int)a->rsi; if(oldfd==newfd) return (UINT64)newfd; if(oldfd>=0&&oldfd<=2) return (UINT64)newfd; if(newfd>=0&&newfd<=2) return (UINT64)newfd; int r=s_dup(oldfd,newfd); if(r<0) return (UINT64)-(INT64)9; return (UINT64)newfd; }
    case 292: /* dup3 */ { int oldfd=(int)a->rdi, newfd=(int)a->rsi; if(oldfd==newfd) return (UINT64)-(INT64)22; if(oldfd>=0&&oldfd<=2) return (UINT64)newfd; if(newfd>=0&&newfd<=2) return (UINT64)-(INT64)22; int r=s_dup(oldfd,newfd); if(r<0) return (UINT64)-(INT64)9; return (UINT64)newfd; }
    case 72: { /* fcntl */
        int fd=(int)a->rdi; int cmd=(int)a->rsi; int arg=(int)a->rdx; (void)arg;
        if (cmd==0 || cmd==1030) { /* F_DUPFD / F_DUPFD_CLOEXEC */ int r=s_dup(fd,-1); if(r<0) return (UINT64)-(INT64)9; return (UINT64)r; }
        if (cmd==1 || cmd==2 || cmd==3 || cmd==4) return 0; /* GETFD/SETFD/GETFL/SETFL */
        return 0;
    }
    case 25: /* mremap */ return (UINT64)-(INT64)38;
    case 56: /* clone */ return (UINT64)-(INT64)38;
    case 61: { /* wait4 */ 
        int *status=(int*)(UINTN)a->rsi; int options=(int)a->rdx;
        /* no child processes in this minimal model; execve is synchronous */
        (void)options;
        if(status) *status=0;
        return (UINT64)-(INT64)10; /* ECHILD */
    }
    case 73: /* flock */ return 0;
    case 74: /* fsync */ return 0;
    case 75: /* fdatasync */ return 0;
    case 78: /* getdents */ return 0;
    case 86: /* link */ return (UINT64)-(INT64)38;
    case 90: /* chmod */ case 91: /* fchmod */ case 92: /* chown */ case 93: /* fchown */ case 94: /* lchown */ return 0;
    case 95: /* umask */ return 022;
    case 97: /* getrlimit */ { UINT64 *rl=(UINT64*)(UINTN)a->rsi; if(rl){ rl[0]=1024; rl[1]=1024; } return 0; }
    case 98: /* getrusage */ { UINT8 *p=(UINT8*)(UINTN)a->rsi; if(p) for(int i=0;i<144;i++) p[i]=0; return 0; }
    case 100: /* times */ { UINT8 *p=(UINT8*)(UINTN)a->rdi; if(p) for(int i=0;i<32;i++) p[i]=0; return 0; }
    case 186: /* gettid */ return 1;
    case 201: /* time */ { UINT64 *t=(UINT64*)(UINTN)a->rdi; if(t)*t=0; return 0; }
    case 203: /* sched_setaffinity */ return 0;
    case 204: /* sched_getaffinity */ { UINT8 *p=(UINT8*)(UINTN)a->rsi; UINT64 l=a->rdx; if(p){ for(UINT64 i=0;i<l;i++) p[i]=0; if(l>0) p[0]=1; } return 0; }
    case 234: /* tgkill */ return 0;
    case 258: { /* mkdirat */
        const char *path=(const char*)(UINTN)a->rsi; char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        int rc=s_mkdir(raw); return rc<0?(UINT64)-(INT64)5:0; }
    case 332: { /* statx */
        /* int dirfd, const char *path, flags, mask, struct statx *stx */
        const char *path = (const char *)(UINTN)a->rsi; UINT8 *stx = (UINT8 *)(UINTN)a->r10;
        int flags = (int)a->rdx;
        if (!stx) return (UINT64)-(INT64)14;
        for(int i=0;i<256;i++) stx[i]=0;
        char tmp[SELF_PATH_MAX]; tmp[0]=0;
        if (path && copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        /* AT_EMPTY_PATH = 0x1000 */
        if ((flags & 0x1000) && (!tmp[0])) {
            /* fstat-like on dirfd */
            int fd = (int)a->rdi;
            UINT32 mode = 0100644; UINT64 size = 0; UINT64 ino = 0;
            if (fd==0||fd==1||fd==2) { mode = 0020660; ino = (UINT64)(fd + 3); }
            else { SelfFile *f = handle(fd); if (!f) return (UINT64)-(INT64)9; size = f->size; if (f->kind!=SFK_FILE) mode=0020666; ino = f->clus ? (UINT64)f->clus : ((UINT64)fd + 0x100); }
            *(UINT32*)(stx+0) = 0x00000fff; /* stx_mask */
            *(UINT32*)(stx+4) = 512; /* blksize */
            *(UINT64*)(stx+32) = ino;
            *(UINT16*)(stx+28) = (UINT16)mode;
            *(UINT64*)(stx+40) = size;
            *(UINT64*)(stx+56) = (size + 511) / 512;
            return 0;
        }
        int v = linux_vopen(tmp);
        if (v >= 0) { SelfFile *f=handle(v); UINT64 sz=f?f->vlen:0; UINT64 ino = 0x7000+(UINT64)v; *(UINT32*)(stx+0)=0x00000fff; *(UINT32*)(stx+4)=512; *(UINT64*)(stx+32)=ino; *(UINT16*)(stx+28)=0020666; *(UINT64*)(stx+40)=sz; *(UINT64*)(stx+56)=(sz+511)/512; s_close(v); return 0; }
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        SelfPath sp; if (path_resolve(raw,&sp)!=ST_OK) return (UINT64)-(INT64)2;
        Fat32Entry e; if (dir_find(sp.dir,sp.leaf,&e)!=ST_OK) return (UINT64)-(INT64)2;
        UINT64 sz=e.size; UINT64 ino = e.first_cluster ? (UINT64)e.first_cluster : ((UINT64)sp.dir ^ 0x5000);
        UINT32 mode = (e.attr&0x10)?0040755:0100644;
        *(UINT32*)(stx+0)=0x00000fff; *(UINT32*)(stx+4)=512; *(UINT64*)(stx+32)=ino; *(UINT16*)(stx+28)=(UINT16)mode; *(UINT64*)(stx+40)=sz; *(UINT64*)(stx+56)=(sz+511)/512;
        return 0;
    }
    case 101: /* ptrace */ return (UINT64)-(INT64)38;
    case 109: /* setpgid */ return 0;
    case 112: /* setsid */ return 1;
    case 125: /* capget */ return (UINT64)-(INT64)38;
    case 126: /* capset */ return (UINT64)-(INT64)38;
    case 127: /* rt_sigpending */ return 0;
    case 128: /* rt_sigtimedwait */ return (UINT64)-(INT64)38;
    case 129: /* rt_sigqueueinfo */ return (UINT64)-(INT64)38;
    case 130: /* rt_sigsuspend */ return (UINT64)-(INT64)38;
    case 135: /* personality */ return 0;
    case 136: /* ustat */ return (UINT64)-(INT64)38;
    case 139: /* sysfs */ return (UINT64)-(INT64)38;
    case 142: /* sched_setparam */ return 0;
    case 143: /* sched_getparam */ { UINT8 *p=(UINT8*)(UINTN)a->rsi; if(p) for(int i=0;i<8;i++) p[i]=0; return 0; }
    case 144: /* sched_setscheduler */ return 0;
    case 145: /* sched_getscheduler */ return 0;
    case 146: /* sched_get_priority_max */ return 0;
    case 147: /* sched_get_priority_min */ return 0;
    case 148: /* sched_rr_get_interval */ { UINT64 *ts=(UINT64*)(UINTN)a->rsi; if(ts){ts[0]=0;ts[1]=10000000;} return 0; }
    case 149: /* mlock */ case 150: /* munlock */ case 151: /* mlockall */ case 152: /* munlockall */ return 0;
    case 153: /* vhangup */ return 0;
    case 154: /* modify_ldt */ return (UINT64)-(INT64)38;
    case 155: /* pivot_root */ return (UINT64)-(INT64)38;
    case 159: /* adjtimex */ return 0;
    case 162: /* sync */ return 0;
    case 163: /* acct */ return (UINT64)-(INT64)38;
    case 164: /* settimeofday */ return 0;
    case 167: /* swapon */ case 168: /* swapoff */ return (UINT64)-(INT64)38;
    case 169: /* reboot */ return (UINT64)-(INT64)38;
    case 170: /* sethostname */ case 171: /* setdomainname */ return 0;
    case 172: /* iopl */ case 173: /* ioperm */ return (UINT64)-(INT64)38;
    case 179: /* quotactl */ return (UINT64)-(INT64)38;
    case 187: /* readahead */ return 0;
    case 188: /* setxattr */ case 189: /* lsetxattr */ case 190: /* fsetxattr */ return (UINT64)-(INT64)38;
    case 191: /* getxattr */ case 192: /* lgetxattr */ case 193: /* fgetxattr */ return (UINT64)-(INT64)38;
    case 194: /* listxattr */ case 195: /* llistxattr */ case 196: /* flistxattr */ return 0;
    case 197: /* removexattr */ case 198: /* lremovexattr */ case 199: /* fremovexattr */ return (UINT64)-(INT64)38;
    case 208: /* io_setup */ return (UINT64)-(INT64)38;
    case 209: /* io_destroy */ return (UINT64)-(INT64)38;
    case 210: /* io_getevents */ return 0;
    case 211: /* io_submit */ return (UINT64)-(INT64)38;
    case 212: /* io_cancel */ return (UINT64)-(INT64)38;
    case 213: /* epoll_create */ return (UINT64)-(INT64)38;
    case 216: /* remap_file_pages */ return (UINT64)-(INT64)38;
    case 222: /* timer_create */ return (UINT64)-(INT64)38;
    case 223: /* timer_settime */ case 224: /* timer_gettime */ case 225: /* timer_getoverrun */ case 226: /* timer_delete */ return 0;
    case 227: /* clock_settime */ return (UINT64)-(INT64)38;
    case 232: /* epoll_wait */ return 0;
    case 233: /* epoll_ctl */ return 0;
    case 237: /* mbind */ case 238: /* set_mempolicy */ case 239: /* get_mempolicy */ return 0;
    case 248: /* add_key */ case 249: /* request_key */ case 250: /* keyctl */ return (UINT64)-(INT64)38;
    case 251: /* ioprio_set */ case 252: /* ioprio_get */ return 0;
    case 253: /* inotify_init */ return (UINT64)-(INT64)38;
    case 254: /* inotify_add_watch */ case 255: /* inotify_rm_watch */ return (UINT64)-(INT64)38;
    case 256: /* migrate_pages */ return 0;
    case 275: /* splice */ case 276: /* tee */ case 277: /* sync_file_range */ case 278: /* vmsplice */ case 279: /* move_pages */ return (UINT64)-(INT64)38;
    case 282: /* signalfd */ case 283: /* timerfd_create */ case 285: /* fallocate */ case 286: /* timerfd_settime */ case 287: /* timerfd_gettime */ return (UINT64)-(INT64)38;
    case 294: /* inotify_init1 */ return (UINT64)-(INT64)38;
    case 295: /* preadv */ case 296: /* pwritev */ return (UINT64)-(INT64)38;
    case 297: /* rt_tgsigqueueinfo */ return 0;
    case 298: /* perf_event_open */ return (UINT64)-(INT64)38;
    case 299: /* recvmmsg */ return (UINT64)-(INT64)38;
    case 300: /* fanotify_init */ case 301: /* fanotify_mark */ return (UINT64)-(INT64)38;
    case 305: /* clock_adjtime */ return 0;
    case 307: /* sendmmsg */ return (UINT64)-(INT64)38;
    case 175: /* init_module */ return (UINT64)-(INT64)38;
    case 176: /* delete_module */ return (UINT64)-(INT64)38;
    case 205: /* set_thread_area */ return (UINT64)-(INT64)38;
    case 220: /* semtimedop */ return (UINT64)-(INT64)38;
    case 240: /* mq_open */ return (UINT64)-(INT64)38;
    case 241: /* mq_unlink */ return (UINT64)-(INT64)38;
    case 242: /* mq_timedsend */ return (UINT64)-(INT64)38;
    case 243: /* mq_timedreceive */ return (UINT64)-(INT64)38;
    case 244: /* mq_notify */ return (UINT64)-(INT64)38;
    case 245: /* mq_getsetattr */ return (UINT64)-(INT64)38;
    case 246: /* kexec_load */ return (UINT64)-(INT64)38;
    case 247: { /* waitid */ int *infop=(int*)(UINTN)a->rdx; if(infop) infop[0]=0; return (UINT64)-(INT64)10; }
    case 259: /* mknodat */ return (UINT64)-(INT64)38;
    case 264: { /* renameat (minimal copy+delete) */
        const char *oldp=(const char*)(UINTN)a->rsi; const char *newp=(const char*)(UINTN)a->r10;
        char ot[SELF_PATH_MAX], nt[SELF_PATH_MAX]; if(copy_user_str(ot,sizeof(ot),oldp)<0||copy_user_str(nt,sizeof(nt),newp)<0) return (UINT64)-(INT64)14;
        char oraw[SELF_PATH_MAX], nraw[SELF_PATH_MAX]; int i=0; while(ot[i]&&i<SELF_PATH_MAX-1){oraw[i]=ot[i];i++;} oraw[i]=0; i=0; while(nt[i]&&i<SELF_PATH_MAX-1){nraw[i]=nt[i];i++;} nraw[i]=0;
        if(!lemu_map_path(oraw,sizeof(oraw))) return (UINT64)-(INT64)13;
        if(!lemu_map_path(nraw,sizeof(nraw))) return (UINT64)-(INT64)13;
        int in=s_open(oraw, 0); if(in<0) return (UINT64)-(INT64)2;
        extern void *kmalloc(UINTN size); extern void kfree(void *p);
        UINT32 cap = 64*1024; UINT8 *buf=(UINT8*)kmalloc(cap); if(!buf){ s_close(in); return (UINT64)-(INT64)12; }
        UINT32 total=0;
        for(;;){ if(total==cap){ UINT32 ncap=cap*2; UINT8 *nb=(UINT8*)kmalloc(ncap); if(!nb){ kfree(buf); s_close(in); return (UINT64)-(INT64)12; } for(UINT32 k=0;k<total;k++) nb[k]=buf[k]; kfree(buf); buf=nb; cap=ncap; }
            int r=s_read(in, buf+total, cap-total); if(r<=0) break; total += (UINT32)r; if((UINT32)r < cap-total) break; if(total>=8*1024*1024) break; }
        s_close(in); s_unlink(nraw);
        int out=s_open(nraw, 1|2); if(out<0){ kfree(buf); return (UINT64)-(INT64)2; }
        UINT32 off=0; while(off<total){ int w=s_write(out, buf+off, total-off); if(w<=0){ s_close(out); kfree(buf); return (UINT64)-(INT64)5; } off+=(UINT32)w; }
        s_close(out); kfree(buf); s_unlink(oraw); return 0;
    }
    case 265: /* linkat */ return (UINT64)-(INT64)38;
    case 266: /* symlinkat */ return (UINT64)-(INT64)38;
    case 272: /* unshare */ return (UINT64)-(INT64)38;
    case 289: /* signalfd4 */ return (UINT64)-(INT64)38;
    case 304: /* open_by_handle_at */ return (UINT64)-(INT64)38;
    case 306: /* syncfs */ return 0;
    case 308: /* setns */ return (UINT64)-(INT64)38;
    case 310: /* process_vm_readv */ return (UINT64)-(INT64)38;
    case 311: /* process_vm_writev */ return (UINT64)-(INT64)38;
    case 312: /* kcmp */ return (UINT64)-(INT64)38;
    case 313: /* finit_module */ return (UINT64)-(INT64)38;
    case 316: { /* renameat2 (minimal copy+delete) */
        const char *oldp=(const char*)(UINTN)a->rsi; const char *newp=(const char*)(UINTN)a->r10;
        char ot[SELF_PATH_MAX], nt[SELF_PATH_MAX]; if(copy_user_str(ot,sizeof(ot),oldp)<0||copy_user_str(nt,sizeof(nt),newp)<0) return (UINT64)-(INT64)14;
        char oraw[SELF_PATH_MAX], nraw[SELF_PATH_MAX]; int i=0; while(ot[i]&&i<SELF_PATH_MAX-1){oraw[i]=ot[i];i++;} oraw[i]=0; i=0; while(nt[i]&&i<SELF_PATH_MAX-1){nraw[i]=nt[i];i++;} nraw[i]=0;
        if(!lemu_map_path(oraw,sizeof(oraw))) return (UINT64)-(INT64)13;
        if(!lemu_map_path(nraw,sizeof(nraw))) return (UINT64)-(INT64)13;
        int in=s_open(oraw, 0); if(in<0) return (UINT64)-(INT64)2;
        extern void *kmalloc(UINTN size); extern void kfree(void *p);
        UINT32 cap = 64*1024; UINT8 *buf=(UINT8*)kmalloc(cap); if(!buf){ s_close(in); return (UINT64)-(INT64)12; }
        UINT32 total=0;
        for(;;){ if(total==cap){ UINT32 ncap=cap*2; UINT8 *nb=(UINT8*)kmalloc(ncap); if(!nb){ kfree(buf); s_close(in); return (UINT64)-(INT64)12; } for(UINT32 k=0;k<total;k++) nb[k]=buf[k]; kfree(buf); buf=nb; cap=ncap; }
            int r=s_read(in, buf+total, cap-total); if(r<=0) break; total += (UINT32)r; if((UINT32)r < cap-total) break; if(total>=8*1024*1024) break; }
        s_close(in); s_unlink(nraw);
        int out=s_open(nraw, 1|2); if(out<0){ kfree(buf); return (UINT64)-(INT64)2; }
        UINT32 off=0; while(off<total){ int w=s_write(out, buf+off, total-off); if(w<=0){ s_close(out); kfree(buf); return (UINT64)-(INT64)5; } off+=(UINT32)w; }
        s_close(out); kfree(buf); s_unlink(oraw); return 0;
    }
    case 317: /* seccomp */ return (UINT64)-(INT64)38;
    case 320: /* kexec_file_load */ return (UINT64)-(INT64)38;
    case 321: /* bpf */ return (UINT64)-(INT64)38;
    case 325: /* mlock2 */ return 0;
    case 449: /* futex_waitv */ return (UINT64)-(INT64)38;
    case 450: /* set_mempolicy_home_node */ return (UINT64)-(INT64)38;
    case 451: /* cachestat */ return (UINT64)-(INT64)38;
    case 452: /* fchmodat2 */ return 0;
    case 453: /* map_shadow_stack */ return (UINT64)-(INT64)38;
    case 454: /* futex_wake */ return (UINT64)-(INT64)38;
    case 455: /* futex_wait */ return (UINT64)-(INT64)38;
    case 456: /* futex_requeue */ return (UINT64)-(INT64)38;
    case 457: /* statmount */ return (UINT64)-(INT64)38;
    case 458: /* listmount */ return (UINT64)-(INT64)38;
    case 459: /* lsm_get_self_attr */ return (UINT64)-(INT64)38;
    case 460: /* lsm_set_self_attr */ return (UINT64)-(INT64)38;
    case 461: /* lsm_list_modules */ return (UINT64)-(INT64)38;
    case 462: /* mseal */ return (UINT64)-(INT64)38;
    case 463: /* uretprobe */ return (UINT64)-(INT64)38;
    case 464: /* riscv_hwprobe */ return (UINT64)-(INT64)38;
    case 465: /* lsm_get_self_attr2 */ return (UINT64)-(INT64)38;
    case 466: /* lsm_set_self_attr2 */ return (UINT64)-(INT64)38;
    case 467: /* open_tree_attr */ return (UINT64)-(INT64)38;
    case 468: /* file_getattr */ return (UINT64)-(INT64)38;
    case 469: /* file_setattr */ return (UINT64)-(INT64)38;
    case 470: /* listns */ return (UINT64)-(INT64)38;
    case 471: /* rseq_slice_yield */ return (UINT64)-(INT64)38;
    case 472: /* sched_freeze */ return (UINT64)-(INT64)38;
    case 473: /* sched_restore */ return (UINT64)-(INT64)38;
    case 474: /* uprobe */ return (UINT64)-(INT64)38;
    case 134: /* uselib */ return (UINT64)-(INT64)38;
    case 174: /* create_module */ return (UINT64)-(INT64)38;
    case 177: /* get_kernel_syms */ return (UINT64)-(INT64)38;
    case 178: /* query_module */ return (UINT64)-(INT64)38;
    case 180: /* nfsservctl */ return (UINT64)-(INT64)38;
    case 181: /* getpmsg */ return (UINT64)-(INT64)38;
    case 182: /* putpmsg */ return (UINT64)-(INT64)38;
    case 183: /* afs_syscall */ return (UINT64)-(INT64)38;
    case 184: /* tuxcall */ return (UINT64)-(INT64)38;
    case 185: /* security */ return (UINT64)-(INT64)38;
    case 303: /* name_to_handle_at */ return (UINT64)-(INT64)38;

    case 309: /* getcpu */ { UINT32 *c=(UINT32*)(UINTN)a->rdi; UINT32 *n=(UINT32*)(UINTN)a->rsi; if(c)*c=0; if(n)*n=0; return 0; }
    case 319: /* memfd_create */ return (UINT64)-(INT64)38;
    case 322: { /* execveat minimal, passes argv */
        extern int lemu_run(const char *path);
        extern int lemu_run_args(const char *path, int argc, const char **argv);
        const char *path=(const char*)(UINTN)a->rsi;
        UINT64 *argvp=(UINT64*)(UINTN)a->rdx;
        char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if(!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        const char *av[16]; char abuf[16][128]; int ac=0;
        if(argvp){ for(ac=0; ac<16; ac++){ UINT64 pv=argvp[ac]; if(!pv) break; if(copy_user_str(abuf[ac],sizeof(abuf[ac]),(const char*)(UINTN)pv)<0){ ac=0; break; } av[ac]=abuf[ac]; } }
        int rc = (ac>0) ? lemu_run_args(raw, ac, av) : lemu_run(raw);
        return (UINT64)-(INT64)(rc==0?0:2);
    }
    case 323: /* userfaultfd */ return (UINT64)-(INT64)38;
    case 324: /* membarrier */ return 0;
    case 329: /* pkey_mprotect */ return 0;
    case 330: /* pkey_alloc */ return (UINT64)-(INT64)38;
    case 331: /* pkey_free */ return 0;
    case 326: /* copy_file_range */ return (UINT64)-(INT64)38;
    case 327: /* preadv2 */ return (UINT64)-(INT64)38;
    case 333: /* io_pgetevents */ return (UINT64)-(INT64)38;
    case 424: /* pidfd_send_signal */ return (UINT64)-(INT64)38;
    case 425: /* io_uring_setup */ return (UINT64)-(INT64)38;
    case 426: /* io_uring_enter */ return (UINT64)-(INT64)38;
    case 427: /* io_uring_register */ return (UINT64)-(INT64)38;
    case 434: /* pidfd_open */ return (UINT64)-(INT64)38;
    case 436: /* close_range */ return 0;
    case 437: /* openat2 */ return (UINT64)-(INT64)38;
    case 438: /* pidfd_getfd */ return (UINT64)-(INT64)38;
    case 440: /* process_madvise */ return (UINT64)-(INT64)38;
    case 442: /* mount_setattr */ return (UINT64)-(INT64)38;
    case 443: /* quotactl_fd */ return (UINT64)-(INT64)38;
    case 444: /* landlock_create_ruleset */ return (UINT64)-(INT64)38;
    case 445: /* landlock_add_rule */ return (UINT64)-(INT64)38;
    case 446: /* landlock_restrict_self */ return 0;
    case 448: /* process_mrelease */ return (UINT64)-(INT64)38;
    case 435: /* clone3 */ return (UINT64)-(INT64)38;
    case 439: { /* faccessat2 */
        const char *path = (const char *)(UINTN)a->rsi;
        char tmp[SELF_PATH_MAX]; if (copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int v = linux_vopen(tmp); if (v>=0){ s_close(v); return 0; }
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if (!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        SelfPath sp; if (path_resolve(raw,&sp)!=ST_OK) return (UINT64)-(INT64)2;
        Fat32Entry e; if (dir_find(sp.dir,sp.leaf,&e)!=ST_OK) return (UINT64)-(INT64)2;
        return 0;
    }
    case 441: /* epoll_pwait2 */ return 0;

    case 7:
    case 271: { /* poll / ppoll */
        struct { int fd; short events; short revents; } *pf = (void*)(UINTN)a->rdi;
        UINT64 nf = a->rsi; int timeout = (int)a->rdx;
        int ready = 0;
        for(UINT64 i=0;i<nf;i++){
            pf[i].revents = 0;
            int fd = pf[i].fd;
            short want = pf[i].events;
            if(fd >= 128 && fd < 136){
                x11_pump();
                pf[i].revents = want ? want : (short)(1|4);
                ready++;
            } else {
                pf[i].revents = want ? want : 1;
                ready++;
            }
        }
        if(ready==0 && timeout!=0){ extern void thread_yield(void); thread_yield(); }
        return (UINT64)ready;
    }
    case 26: /* msync */ return 0;
    case 34: /* pause */ { extern void thread_yield(void); thread_yield(); return (UINT64)-(INT64)4; }
    case 37: /* alarm */ return 0;
    case 38: /* setitimer */ { UINT8 *o=(UINT8*)(UINTN)a->rdx; if(o) for(int i=0;i<32;i++) o[i]=0; return 0; }
    case 36: /* getitimer */ { UINT8 *p=(UINT8*)(UINTN)a->rsi; if(p) for(int i=0;i<32;i++) p[i]=0; return 0; }
    case 58: /* vfork */ return (UINT64)-(INT64)38;
    case 64: /* semget */ return (UINT64)-(INT64)38;
    case 65: /* semop */ return (UINT64)-(INT64)38;
    case 66: /* semctl */ return (UINT64)-(INT64)38;
    case 67: /* shmdt */ return (UINT64)-(INT64)38;
    case 68: /* msgget */ return (UINT64)-(INT64)38;
    case 69: /* msgsnd */ return (UINT64)-(INT64)38;
    case 70: /* msgrcv */ return (UINT64)-(INT64)38;
    case 71: /* msgctl */ return (UINT64)-(INT64)38;
    case 76: /* truncate */ return 0;
    case 27: /* mincore */ return 0;
    case 29: /* shmget */ return (UINT64)-(INT64)38;
    case 30: /* shmat */ return (UINT64)-(INT64)38;
    case 31: /* shmctl */ return (UINT64)-(INT64)38;
    case 41: { /* socket(domain,type,proto) - TLwSE X11 shim: AF_UNIX => x11 client fd */
        int domain=(int)a->rdi, type=(int)a->rsi; (void)type;
        if(domain==1){ /* AF_UNIX */
            int c = x11_client_connect();
            if(c < 0) return (UINT64)-(INT64)24;
            return (UINT64)(128 + c); /* fake fd */
        }
        return (UINT64)-(INT64)38;
    }
    case 42: { /* connect(fd,addr,len) */
        int fd=(int)a->rdi;
        if(fd >= 128 && fd < 136){ x11_pump(); return 0; }
        return (UINT64)-(INT64)38;
    }
    case 44: { /* sendto */
        int fd=(int)a->rdi; const void *buf=(const void*)(UINTN)a->rsi; int len=(int)a->rdx;
        if(fd>=128&&fd<136){ x11_pump(); int rc=x11_client_feed(fd-128,buf,len); if(rc<0) return (UINT64)-(INT64)5; return (UINT64)rc; }
        return (UINT64)-(INT64)38;
    }
    case 45: { /* recvfrom */
        int fd=(int)a->rdi; void *buf=(void*)(UINTN)a->rsi; int len=(int)a->rdx;
        if(fd>=128&&fd<136){
            x11_pump(); int rc=x11_client_poll(fd-128,buf,len);
            if(rc<=0){ for(int w=0; w<200 && rc<=0; w++){ extern void thread_yield(void); thread_yield(); x11_pump(); rc=x11_client_poll(fd-128,buf,len); } }
            if(rc<=0) return (UINT64)-(INT64)11;
            return (UINT64)rc;
        }
        return (UINT64)-(INT64)38;
    }
    case 46: { /* sendmsg */
        int fd=(int)a->rdi;
        if(fd>=128&&fd<136){
            struct { void *name; UINT32 namelen; UINT32 _pad; void *iov; UINT64 iovlen; void *control; UINT64 controllen; int flags; } *msg=(void*)(UINTN)a->rsi;
            if(!msg) return (UINT64)-(INT64)14;
            struct { const void *base; UINT64 len; } *iov=(void*)msg->iov;
            long total=0; for(UINT64 i=0;i<msg->iovlen && i<16;i++){ if(!iov[i].base||!iov[i].len) continue; int rc=x11_client_feed(fd-128,iov[i].base,(int)iov[i].len); if(rc<0) return (UINT64)-(INT64)5; total+=rc; }
            return (UINT64)total;
        }
        return (UINT64)-(INT64)38;
    }
    case 47: { /* recvmsg */
        int fd=(int)a->rdi;
        if(fd>=128&&fd<136){
            struct { void *name; UINT32 namelen; UINT32 _pad; void *iov; UINT64 iovlen; void *control; UINT64 controllen; int flags; } *msg=(void*)(UINTN)a->rsi;
            if(!msg) return (UINT64)-(INT64)14;
            struct { void *base; UINT64 len; } *iov=(void*)msg->iov;
            x11_pump(); long total=0;
            for(UINT64 i=0;i<msg->iovlen && i<16;i++){ if(!iov[i].base||!iov[i].len) continue; int rc=x11_client_poll(fd-128,iov[i].base,(int)iov[i].len); if(rc>0){ total+=rc; break; } }
            if(total<=0){ for(int w=0; w<200 && total<=0; w++){ extern void thread_yield(void); thread_yield(); x11_pump(); for(UINT64 i=0;i<msg->iovlen && i<16;i++){ if(!iov[i].base||!iov[i].len) continue; int rc=x11_client_poll(fd-128,iov[i].base,(int)iov[i].len); if(rc>0){ total+=rc; break; } } } }
            if(total<=0) return (UINT64)-(INT64)11;
            return (UINT64)total;
        }
        return (UINT64)-(INT64)38;
    }
    case 43: /* accept */ case 48: /* shutdown */
    case 49: /* bind */ case 50: /* listen */ case 53: /* socketpair */ return (UINT64)-(INT64)38;
    case 51: /* getsockname */ case 52: /* getpeername */ {
        int fd=(int)a->rdi; if(fd>=128&&fd<136){
            UINT8 *addr=(UINT8*)(UINTN)a->rsi; UINT32 *lenp=(UINT32*)(UINTN)a->rdx;
            if(addr && lenp && *lenp>=2){ addr[0]=1; addr[1]=0; if(*lenp>2) addr[2]=0; *lenp=2; }
            return 0;
        }
        return (UINT64)-(INT64)38;
    }
    case 54: /* setsockopt */ case 55: /* getsockopt */ return 0;
    case 59: { /* execve (minimal: run ELF in-place, passes argv) */
        extern int lemu_run(const char *path);
        extern int lemu_run_args(const char *path, int argc, const char **argv);
        const char *path=(const char*)(UINTN)a->rdi;
        UINT64 *argvp=(UINT64*)(UINTN)a->rsi;
        char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        char raw[SELF_PATH_MAX]; int i=0; while(tmp[i]&&i<SELF_PATH_MAX-1){raw[i]=tmp[i];i++;} raw[i]=0;
        if(!lemu_map_path(raw,sizeof(raw))) return (UINT64)-(INT64)13;
        /* collect argv */
        const char *av[16]; char abuf[16][128]; int ac=0;
        if(argvp){
            for(ac=0; ac<16; ac++){
                UINT64 p=argvp[ac]; if(!p) break;
                if(copy_user_str(abuf[ac],sizeof(abuf[ac]),(const char*)(UINTN)p)<0){ ac=0; break; }
                av[ac]=abuf[ac];
            }
        }
        int rc = (ac>0) ? lemu_run_args(raw, ac, av) : lemu_run(raw);
        return (UINT64)-(INT64)(rc==0?0:2);
    }
    case 62: /* kill */ return 0;
    case 77: /* ftruncate */ return 0;
    case 81: /* fchdir */ return 0;
    case 85: /* creat */ { /* like open with creat|trunc|wronly */
        const char *path=(const char*)(UINTN)a->rdi;
        char tmp[SELF_PATH_MAX]; if(copy_user_str(tmp,sizeof(tmp),path)<0) return (UINT64)-(INT64)14;
        int fd=linux_openat_path(tmp, 0101); if(fd<0) return (UINT64)-(INT64)2; return (UINT64)(UINT64)fd; }
    case 88: /* symlink */ return (UINT64)-(INT64)38;
    case 105: /* setuid */ case 106: /* setgid */ case 113: /* setreuid */ case 114: /* setregid */
    case 117: /* setresuid */ case 119: /* setresgid */ return 0;
    case 115: /* getgroups */ return 0;
    case 116: /* setgroups */ return 0;
    case 118: /* getresuid */ case 120: /* getresgid */ { UINT32 *p=(UINT32*)(UINTN)a->rdi; if(p){p[0]=0;p[1]=0;p[2]=0;} return 0; }
    case 121: /* getpgid */ case 122: /* setfsuid */ case 123: /* setfsgid */ return 0;
    case 132: /* utime */ return 0;
    case 133: /* mknod */ return (UINT64)-(INT64)38;
    case 140: /* getpriority */ return 0;
    case 141: /* setpriority */ return 0;
    case 156: /* _sysctl */ return (UINT64)-(INT64)38;
    case 160: /* setrlimit */ return 0;
    case 161: /* chroot */ return (UINT64)-(INT64)38;
    case 165: /* mount */ case 166: /* umount2 */ return (UINT64)-(INT64)38;
    case 221: /* fadvise64 */ return 0;
    case 229: /* clock_getres */ { UINT64 *ts=(UINT64*)(UINTN)a->rsi; if(ts){ts[0]=0;ts[1]=1000000;} return 0; }
    case 270: /* pselect6 */ return 0;
    case 274: /* get_robust_list */ return (UINT64)-(INT64)38;
    case 280: /* utimensat */ return 0;
    case 281: /* epoll_pwait */ case 284: /* eventfd */ case 288: /* accept4 */
    case 290: /* eventfd2 */ case 291: /* epoll_create1 */ return (UINT64)-(INT64)38;
    case 314: /* sched_setattr */ return 0;
    case 315: /* sched_getattr */ return (UINT64)-(INT64)38;
    case 328: /* pwritev2 */ return (UINT64)-(INT64)38;
    case 60+200: return (UINT64)-(INT64)38;
    default:
        fbcon_puts("linux: unhandled syscall ");
        { char b[20]; int i=0; UINT64 v=n; if(v==0)b[i++]='0'; else{char t[20];int j=0;while(v){t[j++]='0'+(v%10);v/=10;}while(j--)b[i++]=t[j];} b[i]=0; fbcon_puts(b); }
        fbcon_puts("\n");
        return (UINT64)-(INT64)38; /* ENOSYS */
    }
}

 


/* ============================================================
 * The syscall trace, OFF by default.
 *
 * This prints one COM1 line per puts() call, showing the address and up to 24
 * bytes of the string. The reason it is off by default is arithmetic: userland's
 * putc() calls SYS->puts() ONCE PER CHARACTER, and the trace emits at most a
 * couple of bytes per line, so a program that prints a few hundred characters
 * produces a few hundred lines that mostly read
 *
 *     puts 0x0000000040fffdd0 [6f ]
 *
 * A 3D program draws thousands of characters, so it produces thousands of
 * those. That is not a debug aid, it is a log that cannot be read: it buries
 * every other line in the boot, and it buries the program's own OUTPUT, which
 * is the thing you were trying to read in the first place.
 *
 * When you DO want it -- chasing a pointer rejection, or working out what bytes
 * a program actually handed the kernel -- there are two ways to turn it on and
 * neither needs an edit here:
 *
 *   1. Create the file  /TRACE.SELF  in the root of the data volume. The trace
 *      is then on for that run, with the kernel otherwise unmodified. Same
 *      mechanism as AUTORUN.SELF and AUTORUN.FULL, and named the same
 *      way -- TRACE.SELF fits 8.3, so it needs no long-name entry and cannot
 *      be found or missed because of one.
 *   2. Build with  make SELFTRACE=1 , which bakes it in permanently.
 * ============================================================ */
#ifndef SELF_TRACE
#define SELF_TRACE 0
#endif

 
static int g_self_trace = SELF_TRACE;

static void trace_str(const char *tag, const char *s) {
    /* NOT compiled out when SELF_TRACE is 0.
     *
     * The first version wrapped this body in `#if !SELF_TRACE` and made it a
     * no-op, on the reasoning that a branch in the hot path is not worth paying
     * for. That reasoning is fine for the BUILT-IN flag and fatal for the
     * runtime one: with the body compiled out, /TRACE.SELF turns the flag on,
     * the kernel dutifully prints "syscall trace ON", and then emits nothing at
     * all. A switch that announces itself and does nothing is worse than no
     * switch.
     *
     * So the code is always present and only the CALL is gated. The cost is a
     * few hundred bytes of .text and one predictable branch per puts(); the
     * benefit is that one build supports both the quiet default and an
     * on-demand trace without editing the driver. */
    static const char hx[] = "0123456789abcdef";
    char pfx[24];
    char b[4];
    UINT64 a = (UINT64)(UINTN)s;

    if (!g_self_trace) return;
    fbcon_dbg(tag);
    pfx[0] = '0'; pfx[1] = 'x';
    for (int i = 0; i < 16; i++) pfx[2 + i] = hx[(a >> ((15 - i) * 4)) & 0xF];
    pfx[18] = ' '; pfx[19] = '['; pfx[20] = 0;
    fbcon_dbg(pfx);
    for (int i = 0; i < 24 && s[i]; i++) {
        b[0] = hx[(UINT8)s[i] >> 4];
        b[1] = hx[(UINT8)s[i] & 15];
        b[2] = ' ';
        b[3] = 0;
        fbcon_dbg(b);
    }
    fbcon_dbg("]\n");
}

static void s_puts(const char *s) {
    if (!ptr_ok(s)) { ptr_reject(s, "puts"); return; }
    trace_str("puts ", s);
     
    for (;;) {
        char c = *s++;
        if (!c) { fbcon_flush(); return; }
        fbcon_putc(c);
        if (c == '\n') fbcon_flush();
    }
}
 
static void self_trace_init(void) {
     
    if (SELF_TRACE) { g_self_trace = 1; return; }

    if (!g_root_fs) return;
    Fat32Entry e;
    g_self_trace = (fsb_find(g_root_fs, g_root_fs->root_cluster,
                             "TRACE.SELF", &e) == 0);
    if (g_self_trace)
        fbcon_dbg("self: syscall trace ON (/TRACE.SELF present)\n");
}

 
static int s_drv_register(void *d) {
    return drv_register((StrangeDrv *)d);
}

static int s_drv_list(void *out, int max) {
    if (!out || max <= 0 || max > DRV_MAX) return -1;
    if (!ptr_ok_range(out, (UINTN)max * sizeof(DriverSlot))) return -1;

    int n = drv_count();
    int wrote = 0;
    for (int i = 0; i < n && wrote < max; i++) {
        DriverSlot snap;
        if (drv_snapshot((UINT32)i, &snap) != 0) break;
        snap.drv  = 0;           
        snap.priv = 0;
        ((DriverSlot *)out)[wrote++] = snap;
    }
    return wrote;
}

static int s_drv_probe(int idx) {
     
    if (g_run_mode != SELF_MODE_RING0) return -1;
    return drv_probe(idx);
}
static int s_drv_start(int idx) {
    if (g_run_mode != SELF_MODE_RING0) return -1;
    return drv_start(idx);
}
static int s_drv_stop(int idx) {
    if (g_run_mode != SELF_MODE_RING0) return -1;
    return drv_stop(idx);
}
static int s_drv_ioctl(int idx, UINT32 req, void *arg) {
    if (g_run_mode != SELF_MODE_RING0) return -1;
    return drv_ioctl(idx, req, arg);
}
static void s_drv_fill(void *d) {
    if (!d) return;
    drv_fill((StrangeDrv *)d);
}

 
static void s_delay(UINT32 ms) {
    if (ms > 5000) ms = 5000;
    extern void kernel_stall(UINT64 us);
    x11_pump();
    if (g_win.active) {
        /* cooperative: yield to desktop so keybinds stay alive.
         * Budget cap: at most ~200ms of busy work before a yield. */
        UINT32 left = ms;
        while (left > 0) {
            UINT32 chunk = left > 8 ? 8 : left;
            kernel_stall((UINT64)chunk * 1000ULL);
            left -= chunk;
            x11_pump();
            thread_yield();
            if (g_win.close_req) { self_user_kill(); }
        }
        return;
    }
    UINT32 left = ms;
    while (left > 0) {
        UINT32 chunk = left > 10 ? 10 : left;
        kernel_stall((UINT64)chunk * 1000ULL);
        left -= chunk;
        x11_pump();
    }
}

static int  s_gw(void)              { return g_win.active ? g_win.w : gfx_width(); }
static int  s_gh(void)              { return g_win.active ? g_win.h : gfx_height(); }
static void s_rect(int x, int y, int w, int h, UINT32 c) {
    if (g_win.active) { gfx_target_set(g_win.pix, g_win.w, g_win.h); gfx_fill_rect(x,y,w,h,c); gfx_target_clear(); }
    else gfx_fill_rect(x, y, w, h, c);
}
static void s_str(const char *s, int x, int y, UINT32 c) {
    static char b[512];
    if (copy_user_str(b, sizeof(b), s) < 0) return;
    if (g_win.active) { gfx_target_set(g_win.pix, g_win.w, g_win.h); gfx_draw_string(b, x, y, c); gfx_target_clear(); }
    else gfx_draw_string(b, x, y, c);
}
static void s_strs(const char *s, int x, int y, int sc, UINT32 c) {
    static char b[256];
    if (copy_user_str(b, sizeof(b), s) < 0) return;
    if (g_win.active) { gfx_target_set(g_win.pix, g_win.w, g_win.h); gfx_draw_string_scaled(b, x, y, sc, c); gfx_target_clear(); }
    else gfx_draw_string_scaled(b, x, y, sc, c);
}
static void s_present(void) {
    if (g_win.active) {
        if (g_win.close_req) { self_user_kill(); }
        thread_yield(); return;    /* window host blits the surface */
    }
    gfx_present();
}
static int  s_upload(void *src, int w, int h, int stride) {
    if (g_win.active) {
        if (!src || w<=0 || h<=0 || stride < w) return 0;
        gfx_target_set(g_win.pix, g_win.w, g_win.h);
        gfx_upload(src, w, h, stride);
        gfx_target_clear();
        return 1;
    }
    return gfx_upload(src, w, h, stride);
}
static UINT64 s_tsc(void)           { return net_tsc(); }
static UINT64 s_tsc_hz(void)        { return net_tsc_hz(); }
 
 
static int s_net_dns(const char *host, UINT32 *out_ip) {
    extern int net_dns(const char *h, UINT32 *o);
    if (!ptr_ok(host) || !ptr_ok_range(out_ip, sizeof(UINT32))) return -1;
    char h[256];
    if (copy_user_str(h, sizeof(h), host) < 0) return -2;
    return net_dns(h, out_ip);
}

static int s_tcp_connect(UINT32 ip, UINT16 port) {
    extern int net_tcp_connect(UINT32 i, UINT16 p);
    if (!net_ready()) return -1;
    return net_tcp_connect(ip, port);
}

static int s_tcp_send(int h, const void *data, int len) {
    extern int net_tcp_send(int s, const void *d, int l);
    if (len < 0) return -1;
    if (len > 0 && !ptr_ok_range(data, (UINT64)len)) return -2;
    return net_tcp_send(h, data, len);
}

static int s_tcp_recv(int h, void *buf, int max, int timeout_ms) {
    extern int net_tcp_recv(int s, void *b, int m, int t);
    if (max < 0) return -1;
    if (max > (1 << 20)) max = 1 << 20;      /* bounded receive */
    if (max > 0 && !ptr_ok_range(buf, (UINT64)max)) return -2;
    return net_tcp_recv(h, buf, max, timeout_ms);
}

static int s_tcp_close(int h) {
    extern void net_tcp_close(int s);
    net_tcp_close(h);
    return 0;
}

static int s_http_get(const char *url, void *buf, int buf_len, int *out_len) {
    extern int http_get(const char *u, char *out, int out_max, int *o);
    if (buf_len < 0) return -1;
    if (buf_len > (1 << 22)) buf_len = 1 << 22;          /* 4 MB ceiling */
    if (buf_len > 0 && !ptr_ok_range(buf, (UINT64)buf_len)) return -2;
    if (out_len && !ptr_ok_range(out_len, sizeof(int))) return -3;
    return http_get(url, (char *)buf, buf_len, out_len);
}

/* ---- mmap / munmap / mprotect ---------------------------------------
 *
 * The window a program may map: SELF_USER_BASE .. SELF_USER_LIMIT, minus the
 * two pages the kernel lives in inside it. A program that could remap the
 * trampoline page or the syscall table would be able to rewrite the code it
 * calls back into, which turns the ring 3 privilege boundary into a suggestion
 * -- so those two are refused by name rather than by accident of layout.
 */
#define MAP_RESERVED_LO SELF_TRAMP_ADDR                 /* 0x4FF00000, 64 KB */
#define MAP_RESERVED_HI SYS_TABLE_ADDR                  /* 0x50000000, 4 KB  */

static int map_range_sane(UINT64 addr, UINTN len) {
    if (len == 0) return 0;
    if (addr < SELF_USER_BASE || addr >= SELF_USER_LIMIT) return 0;
    if (len > SELF_USER_LIMIT - addr) return 0;
     
    if (addr < MAP_RESERVED_HI && addr + len > MAP_RESERVED_LO) return 0;
     
    { UINT64 dl = 0, dh = 0;
      dyn_range(&dl, &dh);
      if (dl && addr < dh && addr + len > dl) return 0; }
    return 1;
}

/* Where the next anonymous mapping goes. A bump pointer, not a search: the
 * program owns the window and munmap leaves holes it cannot reuse. That is a real
 * limitation and is stated here rather than papered over. */
static UINT64 g_mmap_next;
static char *g_argv[8];
static int g_argc;

 
#define SELF_VMA_MAX 64
typedef struct { UINT64 base, end; } SelfVma;
static SelfVma g_vma[SELF_VMA_MAX];
static int     g_vma_count;

static void vma_add(UINT64 base, UINT64 end) {
     
    for (int i = 0; i < g_vma_count; i++) {
        if (base == g_vma[i].end)      { g_vma[i].end = end; return; }
        if (end   == g_vma[i].base)    { g_vma[i].base = base; return; }
        if (base >= g_vma[i].base && end <= g_vma[i].end) return;  /* inside */
    }
    if (g_vma_count >= SELF_VMA_MAX) return;
    g_vma[g_vma_count].base = base;
    g_vma[g_vma_count].end  = end;
    g_vma_count++;
}

 
static void vma_del(UINT64 v, UINT64 end) {
    for (int i = 0; i < g_vma_count; i++) {
        if (v >= g_vma[i].base && end <= g_vma[i].end) {
            if (v == g_vma[i].base && end == g_vma[i].end) {
                g_vma[i] = g_vma[--g_vma_count];
            } else if (v == g_vma[i].base) {
                g_vma[i].base = end;
            } else if (end == g_vma[i].end) {
                g_vma[i].end = v;
            } else {
                 
                UINT64 tail = g_vma[i].end;
                g_vma[i].end = v;
                if (g_vma_count < SELF_VMA_MAX) {
                    g_vma[g_vma_count].base = end;
                    g_vma[g_vma_count].end  = tail;
                    g_vma_count++;
                }
            }
            return;
        }
    }
}

 
static int vma_ok(UINT64 a, UINT64 n) {
    if (n == 0) return 1;
    UINT64 end = a + n;
    if (end < a) return 0;                            /* wrapped */
    for (int i = 0; i < g_vma_count; i++)
        if (a >= g_vma[i].base && end <= g_vma[i].end) return 1;
    return 0;
}

static void s_mmap_init(void) {
     
    UINT64 base = SELF_USER_BASE + SELF_STACK_OFF;
    base = (base + 0x1FFFFFULL) & ~0x1FFFFFULL;
    g_mmap_next = base;
    g_vma_count = 0;
}

/* Anonymous memory only, and in whole 2 MB units.
 *
 * The 2 MB granularity is deliberate. Handing out 4 KB mappings needs a 4 KB page
 * table per 2 MB of address space, and while splitting now falls back to pmem
 * rather than failing, a loader that maps many small segments would still churn
 * through them. 2 MB is also all that fits the existing identity map without a
 * split, so this works on the first try. A 4 KB mmap is the obvious next step and
 * has the primitives in place for it.
 *
 * Returns (void *)-1 on failure, as Linux does, so callers can compare the whole
 * pointer rather than worrying about sign extension.
 */
 

 
static UINT64 s_dyn_bind(const char *user_name) {
    char name[96];
    UINT64 addr = 0;

     
    if (copy_user_str(name, (int)sizeof(name), user_name) < 0) {
        ptr_reject(user_name, "dyn_bind");
        return 0;
    }

     
    if (!dyn_resolve(name, 0, &addr)) {
        dbg_note("dyn_bind: no symbol \"%s\"", name);
        return 0;
    }
    return addr;
}

/* Anonymous memory only, page granular.
 *
 * Was whole-2-MB-units, which was a real limitation rather than a stylistic
 * choice: a shared object with four PT_LOAD segments a few KB apart consumed four
 * 2 MB mappings, and a loader mapping many small segments churned through page
 * tables to do it. The primitives were already here -- paging_make_user()'s slow
 * path splits a 2 MB PDE on demand through pte_for(), and paging.c falls back to
 * pmem once the two static split slots are spent -- so the 2 MB gate below was
 * refusing something the pager could do.
 *
 * That gate was doing double duty as a bug mask, incidentally. paging_set_page_flags()
 * acts on ONE 4 KB page, and the old code called it once for the whole mapping, so
 * only the first page of a multi-page range ever got its flags set. That was
 * invisible at 2 MB granularity -- every mapping had exactly one page in it.
 *
 * Length is rounded UP to a page, as Linux does: mmap(addr, 1) returns a whole
 * page, and a caller must not treat the other 4095 bytes as mapped. The window
 * check runs against the ROUNDED length, because a range that only fits the
 * window before rounding has to be refused rather than silently truncated.
 *
 * Returns (void *)-1 on failure, as Linux does, so callers can compare the whole
 * pointer rather than worrying about sign extension.
 */
 
void *s_mmap(void *addr, UINTN len, int prot, int flags) {
     
    if (!(flags & MAP_ANONYMOUS)) return (void *)-1;
    if (len == 0) return (void *)-1;

     
    UINTN plen = (len + 0xFFF) & ~(UINTN)0xFFF;
    if (plen < len) return (void *)-1;                 /* wrapped */

    UINT64 v;
    if (addr) {
         
        v = (UINT64)(UINTN)addr;
        if (v & 0xFFF) return (void *)-1;
        if (!map_range_sane(v, plen)) return (void *)-1;
    } else {
        v = g_mmap_next;
        if (v & 0xFFF) v = (v + 0xFFF) & ~0xFFFULL;
        UINT64 end = v + plen;
        if (end > SELF_USER_LIMIT || end < v) return (void *)-1;
        if (v < MAP_RESERVED_HI && end > MAP_RESERVED_LO) return (void *)-1;
        { UINT64 dl = 0, dh = 0;
          dyn_range(&dl, &dh);
          if (dl && v < dh && end > dl) return (void *)-1; }
        g_mmap_next = end;
    }

    if (paging_make_user(v, plen) != 0) return (void *)-1;

    UINT64 f = PTE_PRESENT | PTE_USER;
    if (prot & PROT_WRITE) f |= PTE_WRITE;
    if (!(prot & PROT_EXEC)) f |= PTE_NX;              /* NX until asked */

     
    if (paging_set_range_flags(v, plen, f) != 0) return (void *)-1;

     
    for (UINTN i = 0; i < plen; i += 4096) {
        UINT8 *p = (UINT8 *)(UINTN)(v + i);
        for (int k = 0; k < 4096; k++) p[k] = 0;
    }
     
    vma_add(v, v + plen);
    return (void *)(UINTN)v;
}

 
static int s_munmap(void *addr, UINTN len) {
    UINT64 v = (UINT64)(UINTN)addr;
    if (!map_range_sane(v, len)) return -1;
    if (v & 0xFFF) return -1;                          /* page aligned */

    for (UINTN i = 0; i < len; i += 4096)
        (void)paging_unmap_page(v + i);
    vma_del(v, v + ((len + 0xFFF) & ~(UINTN)0xFFF));
    return 0;
}

 
static void mmap_release_all(void) {
    for (int i = 0; i < g_vma_count; i++)
        for (UINT64 p = g_vma[i].base; p < g_vma[i].end; p += 4096)
            (void)paging_unmap_page((UINT64)(UINTN)p);
    g_vma_count = 0;
    s_mmap_init();
}

static int s_mprotect(void *addr, UINTN len, int prot) {
    UINT64 v = (UINT64)(UINTN)addr;
    if (!map_range_sane(v, len)) return -1;
    if (v & 0xFFF) return -1;

     
    UINT64 f = (prot == PROT_NONE)
             ? (PTE_PRESENT | PTE_USER | PTE_NX)
             : (PTE_PRESENT | PTE_USER
                | ((prot & PROT_WRITE) ? PTE_WRITE : 0)
                | ((prot & PROT_EXEC)    ? 0        : PTE_NX));

    return paging_set_range_flags(v, len, f) ? -2 : 0;
}

/* ---- argv ----
 * A .self has no argc/argv in its header, so the kernel passes them through a
 * global. set_argv is called by the shell before running a program, and
 * get_argv hands them back. Depth-limited to 8 args, which is enough for any
 * command this shell will ever run. */
static int s_get_argv(void *out) {
    if (!out || !ptr_ok_range(out, sizeof(char *) * 8)) return -1;
    char ***dst = (char ***)out;
    for (int i = 0; i < 8; i++) (*dst)[i] = g_argv[i];
    return g_argc;
}
 
void kernel_set_argv(char **in) {
    for (int i = 0; i < 8; i++) g_argv[i] = in[i];
}

static int s_set_argv(void *in) {
    if (!in || !ptr_ok_range(in, sizeof(char *) * 8)) return -1;
    char **src = (char **)in;
    for (int i = 0; i < 8; i++) g_argv[i] = src[i];
    int n = 0;
    while (n < 8 && g_argv[n]) n++;
    g_argc = n;
    return 0;
}

static int  s_readkey(EFI_INPUT_KEY *out) {
    fbcon_flush();
    if (!ptr_ok_range(out, sizeof(EFI_INPUT_KEY))) {
        extern void ptr_reject_dbg(const void *p, UINT64 n, const char *who);
        ptr_reject_dbg(out, sizeof(EFI_INPUT_KEY), "read_key");
        return -1;
    }
    if (g_win.active) {
        if (g_win.close_req) { self_user_kill(); }
        if (g_win.qh != g_win.qt) {
            *out = g_win.q[g_win.qh];
            g_win.qh = (g_win.qh + 1) % SELF_WIN_Q;
            return 0;
        }
        return -1; /* no key queued -> non-blocking miss, like kbd */
    }
    return kbd_read_key(out) ? 0 : -1;
}
static void *s_malloc(UINTN n)      { return kmalloc(n); }
static void  s_free(void *p)        { kfree(p); }

 
static int s_spawn_next(const char *user_path);

 
static int s_audio_ready(void) { return hda_ready(); }

 
 
static int s_input_inject(int scancode) {
    extern int ps2_kbd_inject(UINT8);
    if (scancode < 0 || scancode > 255) return ST_EINVAL;
    return ps2_kbd_inject((UINT8)scancode) == 0 ? ST_OK : ST_EIO;
}

static void s_prog_exit(void) {
    fbcon_dbg("self: prog_exit called\n");

     
    if (g_run_mode == SELF_MODE_RING0) {
        extern void self_returned_ring0(void);
        self_returned_ring0();     /* does not return */
    }
    self_user_kill();              /* does not return */
}

static int s_audio_tone(UINT32 hz, UINT32 ms, int shape) {
    if (hz > 20000 || ms > 10000) return ST_EINVAL;
    return hda_tone(hz, ms, shape) < 0 ? ST_EIO : ST_OK;
}

static int s_audio_play(const void *pcm, UINT32 bytes) {
     
    if (bytes == 0) return ST_OK;
    if (bytes & 3) return ST_EINVAL;
    if (!ptr_ok_range(pcm, bytes)) return ST_EINVAL;
    return hda_play((const UINT16 *)pcm, bytes / 4) < 0 ? ST_EIO : ST_OK;
}

static int s_audio_stop(void) { hda_stop(); return ST_OK; }

static int s_audio_volume(int pct) {
    if (pct < 0 || pct > 100) return ST_EINVAL;
    hda_volume(pct);
    return ST_OK;
}

#define SW_GFX(fn, ...) do { if (g_win.active) { gfx_target_set(g_win.pix,g_win.w,g_win.h); fn(__VA_ARGS__); gfx_target_clear(); } else fn(__VA_ARGS__); } while(0)
static void s_drect(int x, int y, int w, int h, UINT32 c) { SW_GFX(gfx_draw_rect, x,y,w,h,c); }
static void s_fcirc(int cx, int cy, int r, UINT32 c) { SW_GFX(gfx_fill_circle, cx,cy,r,c); }
static void s_dcirc(int cx, int cy, int r, UINT32 c) { SW_GFX(gfx_draw_circle, cx,cy,r,c); }
static void s_fell(int cx, int cy, int rx, int ry, UINT32 c) { SW_GFX(gfx_fill_ellipse, cx,cy,rx,ry,c); }
static void s_frr(int x, int y, int w, int h, int r, UINT32 c) { SW_GFX(gfx_fill_rounded_rect, x,y,w,h,r,c); }
#undef SW_GFX

 
static MouseState g_self_mouse;

static int s_mx(void) { mouse_poll(&g_self_mouse); return g_self_mouse.x; }
static int s_my(void) { mouse_poll(&g_self_mouse); return g_self_mouse.y; }
static UINT32 s_mbtn(void) {
    mouse_poll(&g_self_mouse);
    UINT32 b = 0;
    if (g_self_mouse.left_down)   b |= 1;
    if (g_self_mouse.right_down)  b |= 2;
    if (g_self_mouse.middle_down) b |= 4;
    return b;
}

/* ================================================================
 * The SysV-ABI syscall surface, for programs compiled INSIDE StrangeOS.
 *
 * The ordinary table is MS x64. The kernel is built
 * --target=x86_64-pc-windows-msvc, so its functions take the first four
 * arguments in RCX, RDX, R8, R9 and expect 32 bytes of shadow space at the
 * call site.
 *
 * A C compiler running inside the OS generates SysV code: the first argument
 * goes in RDI. chibicc -- the compiler this tree uses -- understands only
 * __attribute__((packed)) and ((aligned)), so it cannot be told to emit
 * MS-ABI calls, and teaching its code generator two ABIs is a far bigger job
 * than publishing the same operations a second time.
 *
 * So the kernel provides both. One set of implementations, two calling
 * conventions, and a compiled program calls the SysV one.
 *
 * The table lives on the SAME page as the ordinary syscall table, just above
 * it, because that page is already mapped read-only and user-readable for
 * ring 3. A second page would have to be carved out of the pmem pool
 * explicitly, and a page the pool thinks it owns is a page that gets handed
 * out from under the table.
 *
 * The layout below is mirrored in userland/cc/include/strange.h, which is
 * what a compiled program includes. Eight pointers at a fixed address, so the
 * two have to agree and there is nothing to compute.
 * ================================================================ */
#define CC_SYSV_ABI __attribute__((sysv_abi))

typedef struct {
    void (*puts)(const char *s);
    void (*exit_)(int code);
    int  (*open)(const char *path, int flags);
    int  (*read)(int h, void *buf, int len);
    int  (*write)(int h, const void *buf, int len);
    int  (*gfx_width)(void);
    int  (*gfx_height)(void);
    void (*gfx_present)(void);
} StrangeCc;

static StrangeCc g_cc;

 
static const int g_cc_slots[8] = {
    0,      /* puts        */
    33,      
    12,     /* open        */
    13,     /* read        */
    14,     /* write       */
    1,      /* gfx_width   */
    2,      /* gfx_height  */
    6,      /* gfx_present */
};

 
#define CC_STUB_BASE   512
#define CC_STUB_STRIDE 32

/* One stub: the four registers the two conventions disagree about, and a jump
 * to the ordinary trampoline for that slot.
 *
 *   49 89 D0   mov r8, rdx      arg3: SysV RDX -> MS R8
 *   49 89 C9   mov r9, rcx      arg4: SysV RCX -> MS R9
 *   48 89 F2   mov rdx, rsi     arg2: SysV RSI -> MS RDX
 *   48 89 F9   mov rcx, rdi     arg1: SysV RDI -> MS RCX
 *   E9 rel32   jmp <the slot's int 0xCD>
 *
 * Those bytes are the ones GNU as emits for exactly those instructions.
 * They were hand-written first and THREE of the four were wrong -- 89 is
 * "MOV r/m64, r64", so the register field is the SOURCE and the r/m field is
 * the DESTINATION, and the REX.R bit extends the source. A wrong encoding
 * here does not fault: it shuffles the wrong registers, and the symptom is a
 * program that calls a syscall with a garbage pointer.
 *
 * The order matters and is not cosmetic: R9 is read before RCX is
 * overwritten, and R8 before RDX is.
 *
 * It is a JMP and not a CALL. The handler identifies the slot from the return
 * address the CPU pushes for the INT, which is the address just after the
 * `int` INSIDE the ordinary trampoline. A CALL would push a return address
 * of its own, the handler would compute a slot number from that instead, and
 * the program would make a different syscall than it asked for. */
static void cc_stub_build(UINT8 *base, int entry, int slot) {
    UINT8 *s = base + CC_STUB_BASE + (UINTN)entry * CC_STUB_STRIDE;
     
    static const UINT8 tmpl[17] = {
        0x49, 0x89, 0xD0,        /* 0: mov r8, rdx  */
        0x49, 0x89, 0xC9,        /* 3: mov r9, rcx  */
        0x48, 0x89, 0xF2,        /* 6: mov rdx, rsi */
        0x48, 0x89, 0xF9,        /* 9: mov rcx, rdi */
        0xE9, 0x00, 0x00, 0x00, 0x00,   /* 12: jmp rel32 */
    };
    for (int i = 0; i < 17; i++) s[i] = tmpl[i];

    UINT64 target = (UINT64)(UINTN)(base + (UINTN)slot * SELF_TRAMP_STRIDE);
    UINT64 next   = (UINT64)(UINTN)(s + 17);
    INT64  rel    = (INT64)(target - next);
    for (int i = 0; i < 4; i++) s[13 + i] = (UINT8)((UINT64)rel >> (i * 8));
}

 
static void cc_table_build(UINT8 *base) {
    for (int i = 0; i < 8; i++)
        cc_stub_build(base, i, g_cc_slots[i]);

    void **slots = (void **)&g_cc;
    for (int i = 0; i < 8; i++)
        slots[i] = (void *)(UINTN)(base + CC_STUB_BASE + (UINTN)i * CC_STUB_STRIDE);
}

 

static int s_term_putchar(int c) {
    if (c == '\n') { fbcon_putc('\r'); fbcon_putc('\n'); }
    else fbcon_putc((char)c);
    return c;
}

 
static int g_term_have = 0;
static EFI_INPUT_KEY g_term_saved;

static int term_read_key(EFI_INPUT_KEY *out) {
    if (g_term_have) { *out = g_term_saved; g_term_have = 0; return 1; }
    return kbd_read_key(out);
}

static int term_peek_key(EFI_INPUT_KEY *out) {
    if (g_term_have) { *out = g_term_saved; return 1; }
    if (kbd_read_key(&g_term_saved)) { g_term_have = 1; *out = g_term_saved; return 1; }
    return 0;
}

static int s_term_kbhit_impl(void) {
    EFI_INPUT_KEY k;
    return term_peek_key(&k);
}

static int s_term_getchar(void) {
     
    extern void kernel_stall(UINTN ms);
    EFI_INPUT_KEY k;
    for (;;) {
        if (term_read_key(&k)) {
            if (k.UnicodeChar == 13) return '\n';
            if (k.UnicodeChar == 8)  return '\b';
            if (k.UnicodeChar == 9)  return '\t';
            if (k.UnicodeChar >= 32 && k.UnicodeChar < 127) return (int)(unsigned char)k.UnicodeChar;
            /* Map some scan codes */
            if (k.UnicodeChar == 0) {
                if (k.ScanCode == 0x17) return 27; /* ESC */
            }
             
            continue;
        }
        kernel_stall(1);
    }
}

static int s_term_readline(char *buf, int max) {
    if (!ptr_ok_range(buf, (UINTN)(max > 0 ? max : 1))) return -1;
    if (max <= 1) { if (max == 1) buf[0] = 0; return 0; }
    int n = 0;
    for (;;) {
        int c = s_term_getchar();
        if (c == '\n' || c == '\r') {
            fbcon_puts("\n");
            buf[n] = 0;
            return n;
        } else if (c == '\b') {
            if (n > 0) {
                n--;
                fbcon_puts("\b \b");
            }
        } else if (c == 27) {
            /* ESC: cancel/empty line */
            buf[0] = 0;
            fbcon_puts("\n");
            return 0;
        } else if (c >= 32 && c < 127) {
            if (n < max - 1) {
                buf[n++] = (char)c;
                fbcon_putc((char)c);
            }
        }
    }
}

 

#define SELF_WIN_MAX 4
#define SELF_WIN_EVQ 32

typedef struct {
    int type;    
    int scan;
    int unicode;
    int mx, my;
    int buttons;
    int param;
} SelfWinEvent;

typedef struct {
    int  used;
    char title[64];
    int  x, y, w, h;      
    SelfWinEvent evq[SELF_WIN_EVQ];
    int  ev_head, ev_tail, ev_count;
} SelfWin;

static SelfWin g_selfwins[SELF_WIN_MAX];
static int g_selfwin_active = -1;

static int win_ok(int h) { return h >= 0 && h < SELF_WIN_MAX && g_selfwins[h].used; }

static int win_push(int h, SelfWinEvent *e) {
    if (!win_ok(h)) return -1;
    SelfWin *w = &g_selfwins[h];
    if (w->ev_count >= SELF_WIN_EVQ) return -1;
    w->evq[w->ev_tail] = *e;
    w->ev_tail = (w->ev_tail + 1) % SELF_WIN_EVQ;
    w->ev_count++;
    return 0;
}

static void win_pump_input(int h) {
    if (!win_ok(h)) return;
    EFI_INPUT_KEY k;
    while (kbd_read_key(&k)) {
        SelfWinEvent e = {0};
        e.type = 1;
        e.scan = (int)k.ScanCode;
        e.unicode = (int)k.UnicodeChar;
         
        if (k.UnicodeChar == 0 && k.ScanCode == 0x17) { e.unicode = 27; }
        win_push(h, &e);
    }
     
    SelfWin *sw = &g_selfwins[h];
    int mx = s_mx(), my = s_my();
    int mb = s_mbtn();
     
    static int last_mx = -1, last_my = -1, last_mb = -1;
    if (mx != last_mx || my != last_my || mb != last_mb) {
        SelfWinEvent e = {0};
        e.type = 2;
        e.mx = mx - sw->x;
        e.my = my - sw->y;
        e.buttons = mb;
        win_push(h, &e);
        last_mx = mx; last_my = my; last_mb = mb;
    }
}

static int s_win_open(const char *title, int w, int h) {
    if (w <= 0 || h <= 0) return -1;
    int slot = -1;
    for (int i = 0; i < SELF_WIN_MAX; i++) if (!g_selfwins[i].used) { slot = i; break; }
    if (slot < 0) return -1;
    SelfWin *sw = &g_selfwins[slot];
    /* clear */
    for (int i = 0; i < (int)sizeof(*sw); i++) ((char*)sw)[i] = 0;
    sw->used = 1;
    sw->w = w; sw->h = h;
    /* center-ish default position */
    int scrw = gfx_width(), scrh = gfx_height();
    sw->x = (scrw > w) ? (scrw - w) / 2 : 0;
    sw->y = (scrh > h) ? (scrh - h) / 2 : 0;
    if (title && ptr_ok(title)) {
        int i = 0;
        for (; i < 63 && title[i]; i++) sw->title[i] = title[i];
        sw->title[i] = 0;
    } else {
        const char *d = "window";
        for (int i = 0; d[i] && i < 63; i++) sw->title[i] = d[i];
    }
    g_selfwin_active = slot;
     
    UINT32 bg = 0x20242E;
    UINT32 bar = 0x2C3144;
    UINT32 bd = 0x404860;
    /* simple chrome */
    gfx_fill_rect(sw->x - 1, sw->y - 25, sw->w + 2, sw->h + 26, bd);
    gfx_fill_rect(sw->x, sw->y - 24, sw->w, 24, bar);
    gfx_draw_string(sw->title, sw->x + 8, sw->y - 16, 0xE8EDF8);
    gfx_fill_rect(sw->x, sw->y, sw->w, sw->h, bg);
    gfx_present();
    /* push expose event */
    SelfWinEvent e = {0}; e.type = 4; win_push(slot, &e);
    return slot;
}

static int s_win_close(int h) {
    if (!win_ok(h)) return -1;
    g_selfwins[h].used = 0;
    if (g_selfwin_active == h) g_selfwin_active = -1;
    return 0;
}

static int s_win_poll_event(int h, void *ev) {
    if (!win_ok(h) || !ev) return 0;
    if (!ptr_ok_range(ev, 28)) return 0; /* 7 ints */
    win_pump_input(h);
    SelfWin *sw = &g_selfwins[h];
    int *out = (int *)ev;
    if (sw->ev_count == 0) {
        for (int i = 0; i < 7; i++) out[i] = 0;
        return 0;
    }
    SelfWinEvent e = sw->evq[sw->ev_head];
    sw->ev_head = (sw->ev_head + 1) % SELF_WIN_EVQ;
    sw->ev_count--;
    out[0] = e.type;
    out[1] = e.scan;
    out[2] = e.unicode;
    out[3] = e.mx;
    out[4] = e.my;
    out[5] = e.buttons;
    out[6] = e.param;
    return e.type;
}

static int s_win_get_size(int h, int *w, int *h_out) {
    if (!win_ok(h)) return -1;
    if (w && ptr_ok_range(w, 4)) *w = g_selfwins[h].w;
    if (h_out && ptr_ok_range(h_out, 4)) *h_out = g_selfwins[h].h;
    return 0;
}

static void s_win_fill_rect(int h, int x, int y, int w, int ht, UINT32 color) {
    if (!win_ok(h)) return;
    SelfWin *sw = &g_selfwins[h];
    /* clip to client area */
    int x0 = x, y0 = y, x1 = x + w, y1 = y + ht;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > sw->w) x1 = sw->w; if (y1 > sw->h) y1 = sw->h;
    if (x1 <= x0 || y1 <= y0) return;
    gfx_fill_rect(sw->x + x0, sw->y + y0, x1 - x0, y1 - y0, color);
}

static void s_win_draw_string(int h, int x, int y, const char *str, UINT32 color, int scale) {
    if (!win_ok(h) || !str) return;
    if (!ptr_ok(str)) return;
    SelfWin *sw = &g_selfwins[h];
     
    if (scale <= 0) scale = 1;
    if (scale == 1) gfx_draw_string(str, sw->x + x, sw->y + y, color);
    else gfx_draw_string_scaled(str, sw->x + x, sw->y + y, scale, color);
}

static void s_win_present(int h) {
    if (!win_ok(h)) return;
    gfx_present();
}

static int s_win_set_title(int h, const char *title) {
    if (!win_ok(h) || !title) return -1;
    if (!ptr_ok(title)) return -1;
    SelfWin *sw = &g_selfwins[h];
    int i = 0;
    for (; i < 63 && title[i]; i++) sw->title[i] = title[i];
    sw->title[i] = 0;
    /* redraw title bar */
    UINT32 bar = 0x2C3144;
    gfx_fill_rect(sw->x, sw->y - 24, sw->w, 24, bar);
    gfx_draw_string(sw->title, sw->x + 8, sw->y - 16, 0xE8EDF8);
    gfx_present();
    return 0;
}

static int s_x11_connect(void) { extern int lemu_is_running(void); if(!lemu_is_running()) x11_set_blocking(1); return x11_client_connect(); }
static int s_x11_send(int h, const void *buf, int len) {
    if (len < 0 || !buf) return -1;
    if (len > 0 && !ptr_ok_range(buf, (UINTN)len)) return -1;
    x11_pump();
    return x11_client_feed(h, buf, len);
}
static int s_x11_recv(int h, void *buf, int max) {
    if (max < 0 || !buf) return -1;
    if (max > 0 && !ptr_ok_range(buf, (UINTN)max)) return -1;
    x11_pump();
    return x11_client_poll(h, buf, max);
}

extern UINT64 pmem_free_count(void);
static UINT64 s_uptime_ms(void) { return pit_uptime_ms(); }
static UINT32 s_mem_free_kb(void) { return (UINT32)(pmem_free_count() * 4ULL); }

void self_init(void) {
     
    g_sys.version = 1;
    g_sys.puts = s_puts;
    g_sys.gfx_width = s_gw;
    g_sys.gfx_height = s_gh;
    g_sys.gfx_fill_rect = s_rect;
    g_sys.gfx_draw_string = s_str;
    g_sys.gfx_draw_string_scaled = s_strs;
    g_sys.gfx_present = s_present;
    g_sys.gfx_upload   = s_upload;
    g_sys.drv_register = s_drv_register;
    g_sys.drv_list     = s_drv_list;
    g_sys.drv_probe    = s_drv_probe;
    g_sys.drv_start    = s_drv_start;
    g_sys.drv_stop     = s_drv_stop;
    g_sys.drv_ioctl    = s_drv_ioctl;
    g_sys.drv_fill     = s_drv_fill;
    g_sys.delay        = s_delay;
    g_sys.get_argv    = s_get_argv;
    g_sys.set_argv    = s_set_argv;
    g_sys.tsc = s_tsc;
    g_sys.tsc_hz = s_tsc_hz;
    g_sys.read_key = s_readkey;
    g_sys.malloc = s_malloc;
    g_sys.free = s_free;
    g_sys.open   = s_open;
    g_sys.read   = s_read;
    g_sys.write  = s_write;
    g_sys.close  = s_close;
    g_sys.seek   = s_seek;
    g_sys.mkdir  = s_mkdir;
    g_sys.unlink = s_unlink;
    g_sys.gfx_draw_rect   = s_drect;
    g_sys.gfx_fill_circle = s_fcirc;
    g_sys.mouse_x         = s_mx;
    g_sys.mouse_y         = s_my;
    g_sys.mouse_buttons   = s_mbtn;
    g_sys.gfx_draw_circle       = s_dcirc;
    g_sys.gfx_fill_ellipse      = s_fell;
    g_sys.gfx_fill_rounded_rect = s_frr;
    g_sys.spawn_next      = s_spawn_next;
    g_sys.net_dns         = s_net_dns;
    g_sys.tcp_connect     = s_tcp_connect;
    g_sys.tcp_send        = s_tcp_send;
    g_sys.tcp_recv        = s_tcp_recv;
    g_sys.tcp_close       = s_tcp_close;
    g_sys.http_get        = s_http_get;
    s_mmap_init();
    g_sys.mmap            = s_mmap;
    g_sys.munmap          = s_munmap;
    g_sys.mprotect        = s_mprotect;
    g_sys.dyn_bind        = s_dyn_bind;
    g_sys.audio_ready     = s_audio_ready;
    g_sys.audio_tone      = s_audio_tone;
    g_sys.audio_play      = s_audio_play;
    g_sys.audio_stop      = s_audio_stop;
    g_sys.audio_volume    = s_audio_volume;
    g_sys.prog_exit       = s_prog_exit;
    g_sys.input_inject    = s_input_inject;
    g_sys.term_putchar    = s_term_putchar;
    g_sys.term_getchar    = s_term_getchar;
    g_sys.term_readline   = s_term_readline;
    g_sys.term_kbhit      = s_term_kbhit_impl;
    g_sys.win_open        = s_win_open;
    g_sys.win_close       = s_win_close;
    g_sys.win_poll_event  = s_win_poll_event;
    g_sys.win_get_size    = s_win_get_size;
    g_sys.win_fill_rect   = s_win_fill_rect;
    g_sys.win_draw_string = s_win_draw_string;
    g_sys.win_present     = s_win_present;
    g_sys.win_set_title   = s_win_set_title;
    g_sys.x11_connect     = s_x11_connect;
    g_sys.x11_send        = s_x11_send;
    g_sys.x11_recv        = s_x11_recv;
    g_sys.uptime_ms       = s_uptime_ms;
    g_sys.mem_free_kb     = s_mem_free_kb;

    handles_release();

     
    g_ring3_ready = 0;
    self_tramps_build();

     
    cc_table_build((UINT8 *)(UINTN)SELF_TRAMP_ADDR);

    self_pub_fill();

    UINT8 *dst = (UINT8 *)(UINTN)SYS_TABLE_ADDR;
    UINT8 *src = (UINT8 *)&g_pub;
    for (UINTN i = 0; i < sizeof(g_pub); i++) dst[i] = src[i];

     
    UINT8 *ccdst = (UINT8 *)(UINTN)(SYS_TABLE_ADDR + 0x200);
    UINT8 *ccsrc = (UINT8 *)&g_cc;
    for (UINTN i = 0; i < sizeof(g_cc); i++) ccdst[i] = ccsrc[i];

     
    {
        char h[19];
        fbcon_puts("self: cc[0]=");
        put_hex(h, *(UINT64 *)(UINTN)(SYS_TABLE_ADDR + 0x200), 16);
        fbcon_puts(h);
        fbcon_puts(" stub=");
        for (int i = 0; i < 8; i++) {
            put_hex(h, *(UINT8 *)(UINTN)(SELF_TRAMP_ADDR + CC_STUB_BASE + i), 2);
            fbcon_puts(h);
        }
        fbcon_puts("\n");
    }

     
    if (paging_protect_ro(SYS_TABLE_ADDR, 4096) == 0)
        fbcon_puts("self: syscall table read-only\n");
    else
        fbcon_puts("self: WARN syscall table still writable\n");

     
    if (paging_protect_ro_user(SYS_TABLE_ADDR, 4096) == 0)
        fbcon_puts("self: syscall table user-readable\n");
    else
        fbcon_puts("self: WARN syscall table not readable from ring 3\n");

     
    if (paging_protect_ro_user(SELF_TRAMP_ADDR, SELF_TRAMP_PAGES * 4096) == 0)
        fbcon_puts("self: syscall trampolines user-readable\n");
    else
        fbcon_puts("self: WARN trampolines not readable from ring 3\n");

     
    UINT64 win = SELF_USER_BASE + SELF_STACK_OFF;
    if (paging_make_user(SELF_USER_BASE, SELF_STACK_OFF) == 0) {
        fbcon_puts("self: user window 0x40000000..");
        char h[19];
        put_hex(h, win, 8); fbcon_puts(h);
        fbcon_puts(" is ring 3\n");
    } else {
        fbcon_puts("self: WARN user window NOT mapped for ring 3\n");
    }

     
    {
        UINT64 img = paging_image_base();
        UINT64 near = (img < win) ? (win - img) : (img - win);
        if (near < 0x2000000ULL) {
            fbcon_puts("self: WARN user window is close to the kernel image\n");
        }
    }

    fbcon_puts("self: syscall table wired\n");
}

 
void self_gates_install(void) {
    if (self_tss_init() != 0) {
        fbcon_puts("self: WARN TSS/GDT install failed\n");
        return;
    }
    fbcon_puts("self: TSS loaded (RSP0+IST1)\n");

    IdtPtr idtr;
    __asm__ __volatile__("sidt %0" : "=m"(idtr));
    SelfIdtEntry *idt = (SelfIdtEntry *)(UINTN)idtr.base;
    UINT16 kcs;
    __asm__ __volatile__("mov %%cs, %0" : "=r"(kcs));

     
    idt_put(&idt[SELF_VEC], (UINT64)(UINTN)self_syscall_entry, kcs,
            SELF_IST, SELF_VEC_OFF);

     
     
    for (int v = 0; v < 32; v++)
        idt_put(&idt[v], (UINT64)(UINTN)self_isr_table[v], kcs, SELF_IST, 0x8E);

    __asm__ __volatile__("" ::: "memory");

    char h[19];
     
    g_ring3_ready = 1;

     
    if (paging_protect_rw(SYS_TABLE_ADDR, 4096) != 0) {
        fbcon_puts("self: WARN re-publish failed (unprotect), ring 3 unusable\n");
    } else {
        self_pub_fill();           
        UINT8 *dst = (UINT8 *)(UINTN)SYS_TABLE_ADDR;
        UINT8 *src = (UINT8 *)&g_pub;
        for (UINTN i = 0; i < sizeof(g_pub); i++) dst[i] = src[i];

        if (paging_protect_ro(SYS_TABLE_ADDR, 4096) != 0)
            fbcon_puts("self: WARN syscall table still writable after re-publish\n");
        if (paging_protect_ro_user(SYS_TABLE_ADDR, 4096) != 0)
            fbcon_puts("self: WARN syscall table not user-readable after re-publish\n");

         
        UINT64 slot0 = *(const UINT64 *)(UINTN)(SYS_TABLE_ADDR + SELF_SLOT0);
        if (slot0 == (UINT64)(UINTN)SELF_TRAMP_ADDR)
            fbcon_puts("self: table re-published at trampolines\n");
        else {
            fbcon_puts("self: slot0 mismatch, got ");
            { char b[24]; put_hex(b, slot0, 16); fbcon_puts(b); }
            fbcon_puts(" want ");
            { char b[24]; put_hex(b, (UINT64)(UINTN)SELF_TRAMP_ADDR, 16); fbcon_puts(b); }
            fbcon_puts("\n");
        }
    }

    fbcon_puts("self: gates installed, vector ");
    put_hex(h, SELF_VEC, 2); fbcon_puts(h);
    fbcon_puts(" DPL 3 IST ");
    put_hex(h, SELF_IST, 2); fbcon_puts(h);
    fbcon_puts(", user CS=");
    put_hex(h, g_self_cs, 4); fbcon_puts(h);
    fbcon_puts(" SS=");
    put_hex(h, g_self_ss, 4); fbcon_puts(h);
    fbcon_puts("\n");
}

 
static int find_file(const char *path, UINT32 *first, UINT32 *size) {
    if (!g_root_fs) return -1;
    SelfPath sp;
    if (path_resolve(path, &sp) != ST_OK) return -2;
    Fat32Entry e;
    if (dir_find(sp.dir, sp.leaf, &e) != ST_OK) return -2;
    if (e.attr & 0x10) return -2;                    /* a directory */
    *first = e.first_cluster;
    *size  = e.size;
    return 0;
}

 
#define SELF_HANDOFF_MAX 4
static char g_handoff_path[64];
static int  g_handoff_set;
static int  g_handoff_depth;

static int s_spawn_next(const char *user_path) {
    if (!ptr_ok(user_path)) return ST_EINVAL;
    if (copy_user_str(g_handoff_path, (int)sizeof g_handoff_path, user_path) < 0)
        return ST_EINVAL;
    g_handoff_path[sizeof g_handoff_path - 1] = 0;
    if (!g_handoff_path[0]) return ST_EINVAL;
    g_handoff_set = 1;
    return ST_OK;
}

 
static void publish_for_mode(int mode) {
    int saved = g_ring3_ready;
    g_ring3_ready = (mode == SELF_MODE_RING3);
    self_pub_fill();
    UINT8 *dst = (UINT8 *)(UINTN)SYS_TABLE_ADDR;
    UINT8 *src = (UINT8 *)&g_pub;
    if (paging_protect_rw(SYS_TABLE_ADDR, 4096) == 0) {
        for (UINTN i = 0; i < sizeof(g_pub); i++) dst[i] = src[i];
        paging_protect_ro(SYS_TABLE_ADDR, 4096);
        paging_protect_ro_user(SYS_TABLE_ADDR, 4096);
    }
    g_ring3_ready = saved;
}

static int self_run_mode_inner(const char *path, int mode) {
    fbcon_dbg("self: run ["); fbcon_dbg(path); fbcon_dbg("] "); fbcon_dbg(mode ? "ring0" : "ring3"); fbcon_dbg("\n");

    if (mode == SELF_MODE_RING0 && !g_ring3_ready) {
         
        fbcon_puts("self: ring 0 mode (no privilege checks)\n");
    }

     
     
    publish_for_mode(mode);
    g_lemu_mode = 0;
    x11_set_blocking(0);

     
    handles_release();

    UINT32 first = 0, fsize = 0;
    int rc = find_file(path, &first, &fsize);
    if (rc != 0) { fbcon_puts("self: not found\n"); return rc; }
    if (fsize < SELF_HDR_SIZE) { fbcon_puts("self: too small\n"); return -3; }

    static UINT8 file_buf[8 * 1024 * 1024];
    if (fsize > sizeof(file_buf)) { fbcon_puts("self: file too big\n"); return -4; }

    UINTN got = 0;
    if (fat32_read_file(g_root_fs, first, fsize, file_buf, sizeof(file_buf), &got) != 0) {
        fbcon_puts("self: read failed\n"); return -5;
    }

    SelfHeader *h = (SelfHeader *)file_buf;

    if (h->magic[0] != 'S' || h->magic[1] != 'E' ||
        h->magic[2] != 'L' || h->magic[3] != 'F') {
        fbcon_puts("self: bad magic\n");
        return -6;
    }
     
    if (h->version != SELF_V1 && h->version != SELF_V2) {
        fbcon_puts("self: bad version\n"); return -7;
    }
    if (h->text_size == 0 || h->text_size > SELF_MAX_IMAGE) {
        fbcon_puts("self: bad text size\n"); return -8;
    }
     
    if (h->text_off > fsize || h->text_size > fsize - h->text_off) {
        fbcon_puts("self: text out of range\n"); return -9;
    }
    if (h->entry_off >= h->text_size) {
        fbcon_puts("self: entry out of range\n"); return -10;
    }

     
    if (h->load_base < SELF_USER_BASE ||
        h->load_base > SELF_USER_LIMIT - SELF_STACK_OFF) {
        fbcon_puts("self: load base out of range\n"); return -11;
    }

     
    UINT64 img_limit = h->load_base + h->text_size;
    if (h->bss_size) {
        UINT64 bss_v;
        if (h->bss_size > SELF_MAX_IMAGE) {
            fbcon_puts("self: bad bss size\n"); return -12;
        }
        if (h->bss_off > SELF_USER_LIMIT - h->load_base) {
            fbcon_puts("self: bss out of range\n"); return -13;
        }
        bss_v = h->load_base + h->bss_off;
        if (h->bss_size > SELF_USER_LIMIT - bss_v) {
            fbcon_puts("self: bss out of range\n"); return -13;
        }
        if (bss_v < img_limit) {                 /* would clobber .text */
            fbcon_puts("self: bss overlaps text\n"); return -14;
        }
        img_limit = bss_v + h->bss_size;
    }

     
    g_stk_limit = h->load_base + SELF_STACK_OFF;
    g_stk_base  = g_stk_limit - SELF_STACK_SPAN;

    if (img_limit > g_stk_base) {                /* keep image and stack apart */
        fbcon_puts("self: image too large\n"); return -16;
    }

    g_img_base  = h->load_base;
    g_img_limit = img_limit;

     
    UINT8 *dst = (UINT8 *)(UINTN)h->load_base;
    for (UINT64 i = 0; i < h->text_size; i++)
        dst[i] = file_buf[h->text_off + i];

    /* Zero bss */
    if (h->bss_size) {
        UINT8 *b = (UINT8 *)(UINTN)(h->load_base + h->bss_off);
        for (UINT64 i = 0; i < h->bss_size; i++) b[i] = 0;
    }

     
    dyn_forget_all();

     
    s_mmap_init();

     
    self_trace_init();

     
    if (h->version >= SELF_V2) {
        SelfHeaderV2 h2;
        for (UINTN i = 0; i < sizeof(h2); i++) ((UINT8 *)&h2)[i] = ((UINT8 *)h)[i];
        if (h2.dyn_off && h2.dyn_size) {
            extern int dyn_load_all(const void *, UINT64);
            int drc = dyn_load_all(file_buf, fsize);
            if (drc != 0) {
                extern const char *dyn_error(void);
                fbcon_puts("self: dynlib load FAILED: ");
                fbcon_puts(dyn_error());
                fbcon_puts(" rc=");
                { char b[8]; int v = drc < 0 ? -drc : drc;
                  b[0] = (char)('0' + v); b[1] = 0; fbcon_puts(b); }
                fbcon_puts("\n");
                return -20;
            }
            fbcon_puts("self: dynlib loaded\n");
        }
    }

    void *entry = (void *)(UINTN)(h->load_base + h->entry_off);
    void *stack = (void *)(UINTN)g_stk_limit;

    fbcon_puts("self: loaded, running\n");
    g_user_faults = 0;
     
    if (mode == SELF_MODE_RING0 && g_ring3_ready) {
        self_call_ring0(entry, stack);
    } else if (g_ring3_ready) {
        self_call(entry, stack);
    } else {
        if (mode == SELF_MODE_RING0)
            fbcon_puts("self: ring 3 unavailable, running ring 0 request as ring 0 path\n");
        self_call_ring0(entry, stack);
    }
    fbcon_puts("self: returned\n");
     
    fbcon_puts(mode == SELF_MODE_RING0
             ? "self: round trip via ring 0 ok\n"
             : "self: round trip via ring 3 ok\n");
    if (g_user_faults) {
        char h[19];
        fbcon_puts(" after ");
        put_hex(h, (UINT64)g_user_faults, 2);
        fbcon_puts(h);
        fbcon_puts(" ring 3 fault(s)");
    }
    fbcon_puts("\n");

     
    mmap_release_all();
    g_img_base = g_img_limit = g_stk_base = g_stk_limit = 0;
    handles_release();
    x11_set_blocking(0);

    /* Hand-off: if this program asked for a successor, run it now instead of
     * returning to whoever started us.
     *
     * This deliberately does NOT spawn a nested child. Every .self loads at the
     * same load_base and uses the same stack window, so running a child inline
     * would map its text and bss straight over the caller's and destroy the
     * caller's stack the moment it started. Handing the name back to the kernel
     * and letting it run the next one after we return costs one loop
     * iteration and keeps a single program resident at a time.
     *
     * Depth-limited: a program naming itself forever would otherwise spin
     * here until the machine looked wedged. */
    if (g_handoff_set) {
        g_handoff_set = 0;
        if (g_handoff_depth >= SELF_HANDOFF_MAX) {
            fbcon_puts("self: handoff too deep, ignoring\n");
        } else {
             
            char next[sizeof g_handoff_path];
            for (UINTN i = 0; i < sizeof next; i++) next[i] = g_handoff_path[i];

            fbcon_puts("self: handoff -> ");
            fbcon_puts(next);
            fbcon_puts("\n");

             
            mmap_release_all();

            g_handoff_depth++;
            return self_run(next);       
        }
    }
    if (g_handoff_depth) g_handoff_depth--;
    return 0;
}

int self_exec_loaded(UINT64 entry, UINT64 img_base, UINT64 img_limit,
                     UINT64 stk_base, UINT64 stk_limit, int mode) {
    int saved = g_run_mode;
    g_run_mode = mode;
    g_lemu_mode = 1;
    publish_for_mode(mode);
    handles_release();
    dyn_forget_all();
    s_mmap_init();
    self_trace_init();

    g_img_base  = img_base;
    g_img_limit = img_limit;
    g_stk_base  = stk_base;
    g_stk_limit = stk_limit;
    if (g_img_limit > g_stk_base) {
        fbcon_puts("self: lemu image too large\n");
        x11_set_blocking(0);
        g_run_mode = saved; publish_for_mode(saved);
        return -16;
    }

    void *e = (void *)(UINTN)entry;
    void *stack = (void *)(UINTN)g_stk_limit;
    fbcon_puts("lemu: loaded, running\n");
    g_user_faults = 0;
    if (mode == SELF_MODE_RING0 && g_ring3_ready) self_call_ring0(e, stack);
    else if (g_ring3_ready) self_call(e, stack);
    else self_call_ring0(e, stack);

    fbcon_puts("lemu: returned\n");
    mmap_release_all();
    g_img_base = g_img_limit = g_stk_base = g_stk_limit = 0;
    handles_release();
    x11_set_blocking(0);
    g_lemu_mode = 0;
    g_run_mode = saved;
    publish_for_mode(saved);
    return 0;
}

static int self_run_mode_inner(const char *path, int mode);

 
/* Run a .self inside a windowed host surface on a cooperative thread. */
typedef struct { char path[128]; int w, h; } SelfWinLaunch;
static void selfwin_thread(void *arg) {
    SelfWinLaunch *l = (SelfWinLaunch *)arg;
    char path[128];
    for (int i=0;i<127 && l->path[i];i++) path[i]=l->path[i];
    path[127] = 0;
    /* set up surface (one windowed program at a time) */
    g_win.w = l->w; g_win.h = l->h;
    g_win.pix = (UINT32*)kmalloc((UINTN)g_win.w * (UINTN)g_win.h * 4);
    if (g_win.pix) {
        for (UINTN i=0;i<(UINTN)g_win.w*(UINTN)g_win.h;i++) g_win.pix[i]=0x0B0E14;
        g_win.qh = g_win.qt = 0;
        g_win.close_req = 0;
        g_win.active = 1;
        self_run(path);
        g_win.active = 0;
    }
    g_win.done = 1;
    thread_exit();
}
static SelfWinLaunch g_win_launch;
int self_win_launch(const char *path, int w, int h) {
    if (g_win.active) return -1;          /* one windowed program at a time */
    if (!path || !path[0]) return -1;
    if (w < 160) w = 640;
    if (h < 120) h = 400;
    if (w > 1280) w = 1280;
    if (h > 900) h = 900;
    for (int i=0;i<127 && path[i];i++) g_win_launch.path[i]=path[i];
    g_win_launch.path[127]=0;
    g_win_launch.w=w; g_win_launch.h=h;
    g_win.done = 0;
    if (!thread_create("StrangeELF", selfwin_thread, &g_win_launch)) return -2;
    return 0;
}

int self_run_mode(const char *path, int mode) {
    int saved = g_run_mode;

     
    g_run_mode = mode;
    int rc = self_run_mode_inner(path, mode);
    g_run_mode = saved;
    publish_for_mode(saved);

    if (rc != 0 && mode == SELF_MODE_RING0)
        fbcon_puts("self: ring 0 run failed, privilege dropped\n");
    return rc;
}

 
int self_run(const char *path) {
    return self_run_mode(path, SELF_MODE_RING3);
}

 
static int ask_yes_no(const char *question) {
    extern void kernel_stall(UINTN ms);
    fbcon_puts(question);
    fbcon_puts(" [y/n] ");

    EFI_INPUT_KEY k;
    for (int tick = 0; tick < 1500; tick++) {     /* ~45 s at ~30 ms a tick */
        if (kbd_read_key(&k)) {
            int c = (int)k.UnicodeChar;
            if (c == 'y' || c == 'Y') { fbcon_puts("yes\n"); return 1; }
            if (c == 'n' || c == 'N' || k.ScanCode == 0x17) {
                fbcon_puts("no\n"); return 0;
            }
        }
        kernel_stall(30);
    }
    fbcon_puts("no (timed out)\n");
    return 0;
}

 
int self_run_privileged(const char *path) {
    const char *name = (path && path[0]) ? path : "(unnamed)";

    fbcon_puts("\n========================================================\n");
    fbcon_puts(" FULL SYSTEM ACCESS REQUESTED\n");
    fbcon_puts("========================================================\n");
    fbcon_puts("Program: ");
    fbcon_puts(name);
    fbcon_puts("\n\n");
    fbcon_puts("Ring 0 gives this program the ability to:\n");
    fbcon_puts("  - pass ANY pointer to the kernel, including kernel addresses\n");
    fbcon_puts("  - allocate and free real frames from physical memory\n");
    fbcon_puts("  - read and write device memory directly\n");
    fbcon_puts("  - corrupt anything, with no check to catch it\n\n");
    fbcon_puts("A bad pointer stops being a rejected syscall and becomes\n");
    fbcon_puts("silent corruption of the kernel or the framebuffer.\n\n");

    for (int i = 1; i <= 3; i++) {
        fbcon_puts("Confirmation ");
        { char b[8]; b[0] = (char)('0' + i); b[1] = '/'; b[2] = '3';
          b[3] = ':'; b[4] = 0; fbcon_puts(b); }
        fbcon_puts(" run ");
        fbcon_puts(name);
        fbcon_puts(" with full system access?");
        if (!ask_yes_no("")) {
            fbcon_puts("\nself: refused, running sandboxed instead\n");
            return self_run_mode(path, SELF_MODE_RING3);
        }
        fbcon_puts("\n");
    }

    fbcon_puts("self: FULL ACCESS GRANTED -> ");
    fbcon_puts(name);
    fbcon_puts("\n");
    return self_run_mode(path, SELF_MODE_RING0);
}
