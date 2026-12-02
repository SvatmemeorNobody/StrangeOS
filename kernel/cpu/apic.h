#ifndef APIC_H
#define APIC_H

#include "../lib/efi.h"

#define LAPIC_TIMER_VEC 48

int    lapic_init(void);
void   lapic_eoi(void);
UINT32 lapic_id(void);

void   lapic_timer_calibrate(void);
void   lapic_timer_start(void);
UINT64 lapic_timer_ticks(void);
void   lapic_timer_tick(void);

#endif
