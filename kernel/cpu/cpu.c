#include "cpu.h"
#include "../kernel.h"

 
extern void fbcon_puts(const char *s);

static const char *g_exc_names[32] = {
    "Divide Error", "Debug", "NMI", "Breakpoint",
    "Overflow", "BOUND Range", "Invalid Opcode", "Device Not Available",
    "Double Fault", "Coprocessor Segment Overrun", "Invalid TSS",
    "Segment Not Present", "Stack Fault", "General Protection",
    "Page Fault", "Reserved", "x87 FP", "Alignment Check",
    "Machine Check", "SIMD FP", "Virtualization", "Control Protection",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "VMM Communication", "Security", "Reserved"
};

static void print_hex64(UINT64 v) {
    CHAR16 buf[20]; int i = 0;
    buf[i++] = L'0'; buf[i++] = L'x';
    for (int shift = 60; shift >= 0; shift -= 4) {
        UINT8 nib = (UINT8)((v >> shift) & 0xF);
        buf[i++] = (CHAR16)(nib < 10 ? L'0' + nib : L'A' + (nib - 10));
    }
    buf[i] = 0;
    kernel_print(buf);
}
static void print_u64_dec(UINT64 v) {
    CHAR16 b[24]; int i = 0;
    if (v == 0) b[i++] = L'0';
    while (v) { b[i++] = (CHAR16)(L'0' + (v % 10)); v /= 10; }
    for (int j = 0; j < i/2; j++) { CHAR16 t = b[j]; b[j] = b[i-1-j]; b[i-1-j] = t; }
    b[i] = 0;
    kernel_print(b);
}
static void print_ascii(const char *s) {
    CHAR16 buf[64]; int i = 0;
    while (s[i] && i < 63) { buf[i] = (CHAR16)s[i]; i++; }
    buf[i] = 0;
    kernel_print(buf);
}

void isr_dispatch(CpuRegs *r) {
     
    if (r->vector == 32) {
        extern void thread_tick(void);
        thread_tick();
        __asm__ __volatile__("outb %%al, $0x20" :: "a"((UINT8)0x20));
        return;
    }

     
    if (r->vector == 33) {
        extern void ps2_kbd_irq(void);
        ps2_kbd_irq();
        __asm__ __volatile__("outb %%al, $0x20" :: "a"((UINT8)0x20));
        return;
    }

     
    if (r->vector >= 32) {
        __asm__ __volatile__("outb %%al, $0x20" :: "a"((UINT8)0x20));
        __asm__ __volatile__("outb %%al, $0xA0" :: "a"((UINT8)0x20));
        return;
    }

    int fatal = 1;
    if (r->vector == 1 || r->vector == 3) fatal = 0;
    /* Prevent #DB trap-flag storms from locking the machine. */
    if (r->vector == 1) r->rflags &= ~(UINT64)0x100;

     
    extern void fbcon_puts(const char *s);
    static volatile int g_in_exc = 0;
    if (!g_in_exc) {
        g_in_exc = 1;
        {
            char b[64];
            int i = 0;
            b[i++] = '!'; b[i++] = '!'; b[i++] = ' ';
            /* "EXC vec " */
            const char *p = "EXC vec ";
            while (*p) b[i++] = *p++;
            /* vector, decimal */
            UINT64 v = r->vector;
            char d[24]; int n = 0;
            if (!v) d[n++] = '0';
            else { while (v) { d[n++] = (char)('0' + v % 10); v /= 10; } }
            while (n) b[i++] = d[--n];
            /* " err " */
            p = " err ";
            while (*p) b[i++] = *p++;
            v = r->error_code;
            n = 0;
            if (!v) d[n++] = '0';
            else { while (v) { d[n++] = (char)('0' + v % 10); v /= 10; } }
            while (n) b[i++] = d[--n];
            b[i++] = '\n'; b[i] = 0;
            fbcon_puts(b);
        }
    }

    kernel_print((const CHAR16 *)L"\r\n");
    kernel_print((const CHAR16 *)L"=== EXCEPTION ===\r\n");
    kernel_print((const CHAR16 *)L"  vec: ");
    print_u64_dec(r->vector);
    if (r->vector < 32) {
        kernel_print((const CHAR16 *)L" (");
        print_ascii(g_exc_names[r->vector]);
        kernel_print((const CHAR16 *)L")");
    }
    kernel_print((const CHAR16 *)L"\r\n");

    kernel_print((const CHAR16 *)L"  err: "); print_hex64(r->error_code); kernel_print((const CHAR16 *)L"\r\n");
    kernel_print((const CHAR16 *)L"  rip: "); print_hex64(r->rip);        kernel_print((const CHAR16 *)L"\r\n");
    kernel_print((const CHAR16 *)L"  cs:  "); print_hex64(r->cs);         kernel_print((const CHAR16 *)L"\r\n");
    kernel_print((const CHAR16 *)L"  rsp: "); print_hex64(r->rsp);        kernel_print((const CHAR16 *)L"\r\n");

    if (fatal) {
        extern volatile UINT64 g_self_user_rsp;
        extern void self_user_kill(void);
        extern void fbcon_puts(const char *s);
        extern void kernel_stall(UINT64 us);
        if (g_self_user_rsp != 0) {
            extern void gfx_fill_rect(int x,int y,int w,int h,unsigned int c);
            extern void gfx_draw_rect(int x,int y,int w,int h,unsigned int c);
            extern void gfx_draw_string(const char *s,int x,int y,unsigned int c);
            extern void gfx_draw_string_scaled(const char *s,int x,int y,int scale,unsigned int c);
            extern void gfx_present(void);
            extern int gfx_width(void);
            extern int gfx_height(void);
            int gw = gfx_width(), gh = gfx_height();
            if (gw > 0 && gh > 0) {
                int bw = 560, bh = 140;
                int bx = (gw-bw)/2, by = (gh-bh)/2;
                gfx_fill_rect(bx,by,bw,bh,0xFF1A1010u);
                gfx_draw_rect(bx,by,bw,bh,0xFFCC3333u);
                gfx_draw_rect(bx+1,by+1,bw-2,bh-2,0xFFCC3333u);
                gfx_draw_string_scaled("STOPPING...", bx+24, by+20, 2, 0xFFFF5555u);
                gfx_draw_string("Kernel fault caught. Resuming in 3 seconds...", bx+24, by+62, 0xFFFFFFFFu);
                gfx_draw_string("Faulted program will be stopped, OS will continue.", bx+24, by+82, 0xFFCCCCCCu);
                gfx_draw_string("You do not need to reboot.", bx+24, by+102, 0xFFAAAAAAu);
                gfx_present();
            }
            fbcon_puts("\nSTOPPING... Kernel fault caught. Resuming in 3 seconds\n");
            for (int i = 3; i > 0; i--) kernel_stall(1000000ULL);
            self_user_kill(); /* does not return */
        }
        kernel_print((const CHAR16 *)L"HALTED\r\n");
        for (;;) __asm__ __volatile__("cli; hlt");
    }
}

void cpu_test_breakpoint(void)  { __asm__ __volatile__("int $3"); }
void cpu_test_undefined(void)   { __asm__ __volatile__("ud2"); }
void cpu_test_page_fault(void)  {
    volatile UINT64 *p = (volatile UINT64 *)0xDEADBEEFULL;
    *p = 0x1234;
}

 
static inline void wrmsr(UINT32 msr, UINT64 val) {
    UINT32 lo = (UINT32)val, hi = (UINT32)(val >> 32);
    __asm__ __volatile__("wrmsr" :: "c"(msr), "a"(lo), "d"(hi));
}
static inline UINT64 rdmsr64(UINT32 msr) {
    UINT32 lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((UINT64)hi << 32) | lo;
}

extern void linux_syscall_entry(void);

void cpu_syscall_init(void) {
    /* Enable SYSCALL/SYSRET. LSTAR points at our linux_syscall_entry.
     * STAR: [47:32]=kernel CS (0x08), [63:48]=user base (0x13) -- SYSRET not used. */
    UINT64 efer = rdmsr64(0xC0000080);
    efer |= 1; /* SCE */
    wrmsr(0xC0000080, efer);
    UINT64 star = ((UINT64)0x0013ULL << 48) | ((UINT64)0x0008ULL << 32);
    wrmsr(0xC0000081, star);
    wrmsr(0xC0000082, (UINT64)(UINTN)linux_syscall_entry);
    wrmsr(0xC0000084, 0x300); /* SFMASK: clear TF,IF on syscall */
    fbcon_puts("cpu: syscall/sysret enabled (LSTAR set)\n");
}

void cpu_fpu_init(void) {
    UINT64 cr0, cr4;

    __asm__ __volatile__("movq %%cr0, %0" : "=r"(cr0));
    cr0 |=  (1ULL << 1);     
    cr0 &= ~(1ULL << 2);    /* EM: the FPU is PRESENT */
    cr0 |=  (1ULL << 5);     
    __asm__ __volatile__("movq %0, %%cr0" :: "r"(cr0) : "memory");

    __asm__ __volatile__("movq %%cr4, %0" : "=r"(cr4));
    cr4 |=  (1ULL << 9);     
    __asm__ __volatile__("movq %0, %%cr4" :: "r"(cr4) : "memory");

    fbcon_puts("cpu: fpu/sse enabled (CR0.MP|NE, CR4.OSFXSR)\n");
}
