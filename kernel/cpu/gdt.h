#ifndef KERNEL_GDT_H
#define KERNEL_GDT_H

#include "../kernel.h"

 
#define GDT_SEL_NULL   0x00
#define GDT_SEL_KCODE  0x08
#define GDT_SEL_KDATA  0x10
#define GDT_SEL_UCODE  0x18
#define GDT_SEL_UDATA  0x20
#define GDT_SEL_TSS    0x28

 
#define GDT_SEL_UCODE3 (GDT_SEL_UCODE | 3)
#define GDT_SEL_UDATA3 (GDT_SEL_UDATA | 3)

 
int  gdt_init(void);

/* Publish the TSS into the table at GDT_SEL_TSS. `limit` is the TSS segment
 * size minus one (0x67 for a 104-byte TSS). Does NOT load TR -- the caller
 * does that with `ltr` once it is satisfied the descriptor is good. */
void gdt_set_tss(UINT64 base, UINT32 limit);

 
UINT32 gdt_limit(void);

#endif /* KERNEL_GDT_H */