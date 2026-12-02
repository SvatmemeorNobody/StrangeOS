#include "pic.h"

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

static inline void outb(UINT16 port, UINT8 val) {
    __asm__ __volatile__("outb %0, %1" :: "a"(val), "Nd"(port));
}
static inline UINT8 inb(UINT16 port) {
    UINT8 v;
    __asm__ __volatile__("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

 
static inline void pic_delay(void) { outb(0x80, 0); }

void pic_remap(void) {
    UINT8 mask1 = inb(PIC1_DATA);
    UINT8 mask2 = inb(PIC2_DATA);

    outb(PIC1_CMD, 0x11);   pic_delay();   /* ICW1: init, ICW4 needed */
    outb(PIC2_CMD, 0x11);   pic_delay();

    outb(PIC1_DATA, 0x20);  pic_delay();   /* ICW2: master base = 32 */
    outb(PIC2_DATA, 0x28);  pic_delay();   /* ICW2: slave base  = 40 */

    outb(PIC1_DATA, 0x04);  pic_delay();   /* ICW3: slave on IRQ2 */
    outb(PIC2_DATA, 0x02);  pic_delay();   /* ICW3: cascade identity */

    outb(PIC1_DATA, 0x01);  pic_delay();   /* ICW4: 8086 mode */
    outb(PIC2_DATA, 0x01);  pic_delay();

    outb(PIC1_DATA, mask1);                /* restore masks */
    outb(PIC2_DATA, mask2);
}

void pic_init(void) {
    outb(PIC1_DATA, 0xFE);    
    outb(PIC2_DATA, 0xFF);   /* slave:  all masked */

     
    outb(PIC1_CMD, 0x20);
    outb(PIC2_CMD, 0x20);
}

void pic_mask_all(void) {
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void pic_mask(int irq) {
    UINT16 port;
    UINT8 bit;
    if (irq < 8) { port = PIC1_DATA; bit = (UINT8)(1 << irq); }
    else         { port = PIC2_DATA; bit = (UINT8)(1 << (irq - 8)); }
    outb(port, (UINT8)(inb(port) | bit));
}

void pic_unmask(int irq) {
    UINT16 port;
    UINT8 bit;
    if (irq < 8) { port = PIC1_DATA; bit = (UINT8)(1 << irq); }
    else         { port = PIC2_DATA; bit = (UINT8)(1 << (irq - 8)); }
    outb(port, (UINT8)(inb(port) & ~bit));

     
    if (irq >= 8) {
        outb(PIC1_DATA, (UINT8)(inb(PIC1_DATA) & ~(1 << 2)));
    }
}

UINT16 pic_get_mask(void) {
    return ((UINT16)inb(PIC2_DATA) << 8) | inb(PIC1_DATA);
}
