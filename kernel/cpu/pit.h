#ifndef PIT_H
#define PIT_H

#include "../lib/efi.h"

#define PIT_HZ 100    

void   pit_init(void);
void   pit_tick(void);        /* called from IRQ 0 handler */
UINT64 pit_ticks(void);        
UINT64 pit_uptime_ms(void);

void   sleep_ms(UINTN ms);     
void   sleep_us(UINTN us);    /* busy-wait for sub-ms waits */

#endif
