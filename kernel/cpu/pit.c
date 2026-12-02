#include "pit.h"

#define PIT_CH0   0x40
#define PIT_CMD   0x43
#define PIT_BASE  1193182

static volatile UINT64 g_ticks = 0;

static inline void outb(UINT16 port, UINT8 val) {
    __asm__ __volatile__("outb %0, %1" :: "a"(val), "Nd"(port));
}

void pit_init(void) {
     
    UINT32 divisor = PIT_BASE / PIT_HZ;
    if (divisor > 0xFFFF) divisor = 0xFFFF;
    if (divisor == 0)     divisor = 1;

    outb(PIT_CMD, 0x36);
    outb(PIT_CH0, (UINT8)(divisor & 0xFF));
    outb(PIT_CH0, (UINT8)((divisor >> 8) & 0xFF));
}

void pit_tick(void) { g_ticks++; }

UINT64 pit_ticks(void)     { return g_ticks; }
UINT64 pit_uptime_ms(void) { return (g_ticks * 1000) / PIT_HZ; }

 
void sleep_ms(UINTN ms) {
    extern void thread_sleep_ms(UINTN);
    thread_sleep_ms(ms);
}

void sleep_us(UINTN us) {
     
    UINT64 loops = (UINT64)us * 1000ULL;
    while (loops--) __asm__ __volatile__("pause");
}
