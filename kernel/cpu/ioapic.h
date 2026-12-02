#ifndef IOAPIC_H
#define IOAPIC_H
#include "../lib/efi.h"
void ioapic_init(UINT32 base);
void ioapic_mask_all(void);
#endif
