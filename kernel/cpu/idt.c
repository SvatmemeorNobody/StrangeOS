#include "cpu.h"
#include "../kernel.h"

typedef struct {
    UINT16 offset_low;
    UINT16 selector;
    UINT8  ist;
    UINT8  type_attr;
    UINT16 offset_mid;
    UINT32 offset_high;
    UINT32 reserved;
} __attribute__((packed)) IdtEntry;

typedef struct {
    UINT16 limit;
    UINT64 base;
} __attribute__((packed)) IdtPtr;

static IdtEntry g_idt[256];
static IdtPtr   g_idtr;

extern void *isr_table[256];

static UINT16 read_cs(void) {
    UINT16 s;
    __asm__ __volatile__ ("mov %%cs, %0" : "=r"(s));
    return s;
}

static void set_entry(int vec, UINT64 handler, UINT16 selector, UINT8 type_attr) {
    g_idt[vec].offset_low  = (UINT16)(handler & 0xFFFF);
    g_idt[vec].selector    = selector;
    g_idt[vec].ist         = 0;
    g_idt[vec].type_attr   = type_attr;
    g_idt[vec].offset_mid  = (UINT16)((handler >> 16) & 0xFFFF);
    g_idt[vec].offset_high = (UINT32)((handler >> 32) & 0xFFFFFFFF);
    g_idt[vec].reserved    = 0;
}

void cpu_init(void) {
    IdtPtr fw_idtr;
    __asm__ __volatile__ ("sidt %0" : "=m"(fw_idtr));
    IdtEntry *fw_idt = (IdtEntry *)(UINTN)fw_idtr.base;

    for (int i = 0; i < 256; i++) g_idt[i] = fw_idt[i];

    UINT16 cs = read_cs();
    for (int i = 0; i < 32; i++) {
        set_entry(i, (UINT64)isr_table[i], cs, 0x8E);
    }
     

    g_idtr.limit = sizeof(g_idt) - 1;
    g_idtr.base  = (UINT64)&g_idt;

    __asm__ __volatile__ ("lidt %0" :: "m"(g_idtr));

    kernel_print((const CHAR16 *)L"cpu: IDT loaded (exceptions only)\r\n");
}

 
void cpu_enable_irq0(void) {
    UINT16 cs = read_cs();
    for (int i = 32; i < 256; i++) {
        set_entry(i, (UINT64)isr_table[i], cs, 0x8E);
    }
    kernel_print((const CHAR16 *)L"cpu: all IRQ vectors installed\r\n");
}
