#include "apic.h"
#include "../kernel.h"

#define MSR_APIC_BASE 0x1B

#define LAPIC_ID          0x020
#define LAPIC_VER         0x030
#define LAPIC_TPR         0x080
#define LAPIC_EOI         0x0B0
#define LAPIC_SVR         0x0F0
#define LAPIC_LVT_TIMER   0x320
#define LAPIC_TIMER_INIT  0x380
#define LAPIC_TIMER_CUR   0x390
#define LAPIC_TIMER_DIV   0x3E0

static volatile UINT32 *g_lapic = 0;
static UINT64 g_ticks = 0;
static UINT32 g_timer_initial = 0;

static inline UINT64 rdmsr(UINT32 msr) {
    UINT32 lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((UINT64)hi << 32) | lo;
}
static inline UINT32 lapic_rd(UINT32 reg)          { return g_lapic[reg / 4]; }
static inline void   lapic_wr(UINT32 reg, UINT32 v) { g_lapic[reg / 4] = v; }

static void print_hex(UINT64 v) {
    CHAR16 buf[20]; int i = 0;
    buf[i++] = L'0'; buf[i++] = L'x';
    for (int shift = 60; shift >= 0; shift -= 4) {
        UINT8 nib = (UINT8)((v >> shift) & 0xF);
        buf[i++] = (CHAR16)(nib < 10 ? L'0' + nib : L'A' + (nib - 10));
    }
    buf[i] = 0;
    kernel_print(buf);
}

int lapic_init(void) {
    UINT64 msr = rdmsr(MSR_APIC_BASE);
    g_lapic = (volatile UINT32 *)(UINTN)(msr & 0xFFFFF000ULL);

    kernel_print((const CHAR16 *)L"apic: MSR_APIC_BASE=");
    print_hex(msr);
    kernel_print((const CHAR16 *)L"\r\n");

    if (!g_lapic) return -1;
    if (!(msr & (1ULL << 11))) {
        kernel_print((const CHAR16 *)L"apic: global enable NOT set\r\n");
        return -2;
    }

    UINT32 svr = lapic_rd(LAPIC_SVR);
    kernel_print((const CHAR16 *)L"apic: SVR=");
    print_hex(svr);
    kernel_print((const CHAR16 *)L"  (bit8=soft-enable)\r\n");

     
    return 0;
}

void lapic_eoi(void) { if (g_lapic) lapic_wr(LAPIC_EOI, 0); }

UINT32 lapic_id(void) { return g_lapic ? (lapic_rd(LAPIC_ID) >> 24) : 0; }

void lapic_timer_calibrate(void) {
    if (!g_lapic) return;

    lapic_wr(LAPIC_TIMER_DIV, 0x3);
    lapic_wr(LAPIC_LVT_TIMER, 0x10000);   /* one-shot, masked */
    lapic_wr(LAPIC_TIMER_INIT, 0xFFFFFFFF);

    kernel_stall(500000);

    UINT32 remaining = lapic_rd(LAPIC_TIMER_CUR);
    UINT32 used      = 0xFFFFFFFFu - remaining;
    kernel_print((const CHAR16 *)L"apic: used=");
    print_hex(used);
    kernel_print((const CHAR16 *)L"\r\n");

    g_timer_initial = used / 50;
    if (g_timer_initial == 0) g_timer_initial = 1;
}

void lapic_timer_start(void) {
    if (!g_lapic) return;
    lapic_wr(LAPIC_LVT_TIMER, 0x00020000 | LAPIC_TIMER_VEC);
    lapic_wr(LAPIC_TIMER_DIV, 0x3);
    lapic_wr(LAPIC_TIMER_INIT, g_timer_initial);
}

UINT64 lapic_timer_ticks(void) { return g_ticks; }
void lapic_timer_tick(void)    { g_ticks++; }
