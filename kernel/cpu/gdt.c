#include "gdt.h"
#include "../lib/console/fbcon.h"

/* 6 entries: null, kcode, kdata, ucode, udata, and the TSS which is 16 bytes and
 * therefore covers two slots. 8 would be plenty; 16 keeps the limit a round
 * number and leaves room if another descriptor is ever added. */
#define GDT_ENTRIES 16

static UINT8 g_gdt[GDT_ENTRIES * 8] __attribute__((aligned(4096)));

typedef struct __attribute__((packed)) {
    UINT16 offset_low;
    UINT16 selector;
    UINT8  ist;
    UINT8  type_attr;
    UINT16 offset_mid;
    UINT32 offset_high;
    UINT32 reserved;
} IdtEntry;

 
static IdtEntry g_tmp_idt[256] __attribute__((aligned(16)));

typedef struct __attribute__((packed)) {
    UINT16 limit;
    UINT64 base;
} GdtPtr;

 
typedef struct __attribute__((packed)) {
    UINT16 limit;
    UINT64 base;
} IdtPtr;

 
static void put_seg(UINT8 *d, UINT8 access, UINT8 flags, UINT32 limit) {
    d[0] = (UINT8)(limit & 0xFF);
    d[1] = (UINT8)((limit >> 8) & 0xFF);
    d[2] = 0x00;                 /* base 0 */
    d[3] = 0x00;
    d[4] = 0x00;                 /* base[23:16] = 0 */
    d[5] = access;
    d[6] = (UINT8)(((limit >> 16) & 0x0F) | ((flags & 0x0F) << 4));
    d[7] = 0x00;                 /* base[31:24] = 0 */
}

/* The 16-byte system descriptor for a 64-bit TSS.
 *
 * The byte order here is the whole point. It is NOT four put_le16/put_le32
 * calls, because the fields are not contiguous:
 *
 *   0-1  limit[15:0]
 *   2-3  base[15:0]
 *   4    base[23:16]        <-- ONE byte
 *   5    access             <-- lands here, and is what makes it present
 *   6    flags | limit[19:16]
 *   7    base[31:24]        <-- ONE byte
 *   8-11 base[63:32]
 *   12-15 reserved (zero)
 *
 * The old code in kernel/exec/self.c wrote base[31:16] as a 16-bit store at
 * offset 4, which overwrote byte 5 -- the access byte -- with base[31:24]. For a
 * TSS below 4 GB that is zero, so the descriptor was not present and `ltr` took
 * a #GP. It also wrote 0x89 (an access value) into byte 6, which is the flags
 * byte, where bit 2 is L -- and L must be 0 in a TSS descriptor.
 *
 * Both faults presented as the same unexplained #GP with error 0x58 (selector
 * index 5, RPL 0). */
static void put_tss_desc16(UINT8 *d, UINT64 base, UINT32 limit) {
    for (int i = 0; i < 16; i++) d[i] = 0;

    d[0] = (UINT8)(limit & 0xFF);
    d[1] = (UINT8)((limit >> 8) & 0xFF);
    d[2] = (UINT8)(base & 0xFF);
    d[3] = (UINT8)((base >> 8) & 0xFF);
    d[4] = (UINT8)((base >> 16) & 0xFF);
    d[5] = 0x89;                                     
    d[6] = (UINT8)((limit >> 16) & 0x0F);            /* limit[19:16]; rest zero */
    d[7] = (UINT8)((base >> 24) & 0xFF);

    /* Bytes 8-11 are base[63:32], NOT a second copy of base[31:0]. Writing
     * `(UINT8)base`, `(base>>8)`, `(base>>16)`, `(base>>24)` here is
     * superficially plausible and completely wrong: for a TSS at 0xBD000000 it
     * emits 00 00 00 BD, so the descriptor claims a base of
     * 0xBD000000_BD000000 -- a completely different address than the struct.
     *
     * This was the live cause of `ltr 0x0028` raising #GP with error code 0x28
     * after the access byte had already been repaired. */
    d[8]  = (UINT8)(base >> 32);
    d[9]  = (UINT8)(base >> 40);
    d[10] = (UINT8)(base >> 48);
    d[11] = (UINT8)(base >> 56);
    /* 12-15 already zero: reserved. */
}

UINT32 gdt_limit(void) { return (UINT32)(sizeof(g_gdt) - 1); }

void gdt_set_tss(UINT64 base, UINT32 limit) {
    put_tss_desc16(&g_gdt[GDT_SEL_TSS], base, limit);
    __asm__ __volatile__("" ::: "memory");
}

int gdt_init(void) {
    for (UINTN i = 0; i < sizeof(g_gdt); i++) g_gdt[i] = 0;

    /* limit 0xFFFFF with G=1 gives a 4 GB segment. In long mode only the type,
     * DPL and present fields are actually checked; the limit is ignored. */
    put_seg(&g_gdt[GDT_SEL_KCODE], 0x9A, 0x0A, 0xFFFFF); /* DPL0 code, L=1  */
    put_seg(&g_gdt[GDT_SEL_KDATA], 0x92, 0x0C, 0xFFFFF); /* DPL0 data, D/B=1*/
    put_seg(&g_gdt[GDT_SEL_UCODE], 0xFA, 0x0A, 0xFFFFF); /* DPL3 code, L=1  */
    put_seg(&g_gdt[GDT_SEL_UDATA], 0xF2, 0x0C, 0xFFFFF); /* DPL3 data, D/B=1*/

    GdtPtr p;
    p.base  = (UINT64)(UINTN)g_gdt;
    p.limit = (UINT16)(sizeof(g_gdt) - 1);
    __asm__ __volatile__("lgdt %0" :: "m"(p));

     
    {
        extern void *isr_table[256];
        IdtEntry *e = g_tmp_idt;
        for (int i = 0; i < 256; i++) {
            UINT64 h = (UINT64)(UINTN)isr_table[i];
            e[i].offset_low  = (UINT16)(h & 0xFFFF);
            e[i].selector    = GDT_SEL_KCODE;
            e[i].ist         = 0;
            e[i].type_attr   = 0x8E;              /* present, DPL 0, interrupt gate */
            e[i].offset_mid  = (UINT16)((h >> 16) & 0xFFFF);
            e[i].offset_high = (UINT32)(h >> 32);
            e[i].reserved    = 0;
        }
        IdtPtr ip;
        ip.base  = (UINT64)(UINTN)g_tmp_idt;
        ip.limit = (UINT16)(sizeof(g_tmp_idt) - 1);
        __asm__ __volatile__("lidt %0" :: "m"(ip));
    }

     
    __asm__ __volatile__(
        "pushfq\n\t"
        "cli\n\t"
        "movw $" "0x10" ", %%ax\n\t"
        "movw %%ax, %%ds\n\t"
        "movw %%ax, %%es\n\t"
        "movw %%ax, %%ss\n\t"
        "movw %%ax, %%fs\n\t"
        "movw %%ax, %%gs\n\t"
        "pushq $" "0x08" "\n\t"
        "leaq 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        "popfq\n\t"
        ::: "rax", "memory");

    return 0;
}