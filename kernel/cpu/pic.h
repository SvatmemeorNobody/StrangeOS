#ifndef PIC_H
#define PIC_H

#include "../lib/efi.h"

void   pic_init(void);        
void   pic_mask_all(void);    
void   pic_mask(int irq);    /* disable a single IRQ */
void   pic_unmask(int irq);
void pic_remap(void);        /* enable a single IRQ */
UINT16 pic_get_mask(void);    

#endif
