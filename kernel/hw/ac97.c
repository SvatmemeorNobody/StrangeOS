#include "ac97.h"
#include "../lib/console/fbcon.h"

static UINT32 pci_read(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    UINT32 addr = 0x80000000u | ((UINT32)bus<<16) | ((UINT32)dev<<11) | ((UINT32)fn<<8) | (off&0xFC);
    __asm__ volatile("outl %0, %1" :: "a"(addr), "Nd"((UINT16)0xCF8));
    UINT32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"((UINT16)0xCFC)); return v;
}
static void pci_write(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off, UINT32 v) {
    UINT32 addr = 0x80000000u | ((UINT32)bus<<16) | ((UINT32)dev<<11) | ((UINT32)fn<<8) | (off&0xFC);
    __asm__ volatile("outl %0, %1" :: "a"(addr), "Nd"((UINT16)0xCF8));
    __asm__ volatile("outl %0, %1" :: "a"(v), "Nd"((UINT16)0xCFC));
}

static int g_found = 0;
int ac97_present(void){ return g_found; }

int ac97_init(void){
    g_found = 0;
    for(int bus=0; bus<256; bus++){
        for(int dev=0; dev<32; dev++){
            UINT32 id = pci_read((UINT8)bus,(UINT8)dev,0,0);
            if((id & 0xFFFF) == 0xFFFF) continue;
            for(int fn=0; fn<8; fn++){
                id = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0);
                if((id & 0xFFFF) == 0xFFFF) continue;
                UINT32 classreg = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0x08);
                UINT8 base = (classreg >> 24) & 0xFF;
                UINT8 sub  = (classreg >> 16) & 0xFF;
                /* Multimedia audio controller: class 0x04 sub 0x01 (AC97) */
                if(base == 0x04 && sub == 0x01){
                    UINT32 bar0 = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0x10);
                    UINT32 bar1 = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0x14);
                    UINT32 cmd = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0x04);
                    pci_write((UINT8)bus,(UINT8)dev,(UINT8)fn,0x04, cmd | 0x05);
                    fbcon_puts("[ac97] detected audio controller (basic stub, no playback yet)\n");
                    (void)bar0; (void)bar1;
                    g_found = 1;
                    return 0;
                }
            }
        }
    }
    return -1;
}
