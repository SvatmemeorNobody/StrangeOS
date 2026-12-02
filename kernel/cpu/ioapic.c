#include "ioapic.h"
#include "../hw/port.h"

#define IOAPIC_BASE_DEFAULT 0xFEC00000
#define IOAPIC_REG_SEL      0x00
#define IOAPIC_REG_WIN      0x10
#define IOAPIC_REG_VER      0x01
#define IOAPIC_REG_REDTBL   0x10

static volatile UINT32 *g_ioapic = 0;

void ioapic_init(UINT32 base) {
    g_ioapic = (volatile UINT32 *)(UINTN)base;
    if (!g_ioapic) g_ioapic = (volatile UINT32 *)(UINTN)IOAPIC_BASE_DEFAULT;
}

static UINT32 ioapic_read(UINT32 reg) {
    g_ioapic[IOAPIC_REG_SEL / 4] = reg;
    return g_ioapic[IOAPIC_REG_WIN / 4];
}

static void ioapic_write(UINT32 reg, UINT32 val) {
    g_ioapic[IOAPIC_REG_SEL / 4] = reg;
    g_ioapic[IOAPIC_REG_WIN / 4] = val;
}

void ioapic_mask_all(void) {
    if (!g_ioapic) return;
    UINT32 ver = ioapic_read(IOAPIC_REG_VER);
    int max_entries = ((ver >> 16) & 0xFF) + 1;

    for (int i = 0; i < max_entries; i++) {
        UINT32 low_reg  = IOAPIC_REG_REDTBL + i * 2;
        UINT32 high_reg = low_reg + 1;

        UINT32 high = ioapic_read(high_reg);
        high |= (1u << 16);          /* mask bit lives in high dword */
        ioapic_write(high_reg, high);

         
        UINT32 low = ioapic_read(low_reg);
        low &= ~(1u << 16);          /* mask bit also mirrors in low */
        ioapic_write(low_reg, low);
    }
}
