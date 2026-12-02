#ifndef PORT_H
#define PORT_H

#include "../lib/efi.h"

static inline void outb(UINT16 port, UINT8 val) {
    __asm__ __volatile__("outb %0, %1" :: "a"(val), "Nd"(port));
}
static inline void outw(UINT16 port, UINT16 val) {
    __asm__ __volatile__("outw %0, %1" :: "a"(val), "Nd"(port));
}
static inline UINT8 inb(UINT16 port) {
    UINT8 v;
    __asm__ __volatile__("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline UINT16 inw(UINT16 port) {
    UINT16 v;
    __asm__ __volatile__("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
 
static inline void io_wait(void) {
    outb(0x80, 0);
}
static inline void outl(UINT16 port, UINT32 val) {
    __asm__ __volatile__("outl %0, %1" :: "a"(val), "Nd"(port));
}
static inline UINT32 inl(UINT16 port) {
    UINT32 v;
    __asm__ __volatile__("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
 
static inline void hw_reboot(void) {
    extern int acpi_reboot(void);
    acpi_reboot();
    outb(0x64, 0xFE);
    for (;;) __asm__ __volatile__("hlt");
}

 
static inline void hw_poweroff(void) {
    extern int acpi_poweroff(void);
    acpi_poweroff();
    outw(0x604, 0x2000);  /* QEMU */
    outw(0xB004, 0x2000); /* Bochs/older QEMU */
    for (;;) __asm__ __volatile__("hlt");
}

#endif
