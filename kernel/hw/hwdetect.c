#include "hwdetect.h"
#include "../lib/console/fbcon.h"

static UINT32 pci_read(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    UINT32 addr = 0x80000000u | ((UINT32)bus<<16) | ((UINT32)dev<<11) | ((UINT32)fn<<8) | (off&0xFC);
    __asm__ volatile("outl %0, %1" :: "a"(addr), "Nd"((UINT16)0xCF8));
    UINT32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"((UINT16)0xCFC)); return v;
}

static void put_hex16(UINT16 v){
    static const char *H="0123456789abcdef"; char b[5];
    b[0]=H[(v>>12)&0xF]; b[1]=H[(v>>8)&0xF]; b[2]=H[(v>>4)&0xF]; b[3]=H[v&0xF]; b[4]=0;
    fbcon_puts(b);
}

static void log_dev(const char *kind, UINT8 bus, UINT8 dev, UINT8 fn, UINT16 vendor, UINT16 device, UINT8 cls, UINT8 sub){
    fbcon_puts("[hw] "); fbcon_puts(kind);
    fbcon_puts(" pci "); fbcon_puts("bus="); /* simple decimal */
    char n[4]; n[0]=(char)('0'+(bus/10)%10); n[1]=(char)('0'+bus%10); n[2]=0; fbcon_puts(n);
    fbcon_puts(" dev="); n[0]=(char)('0'+(dev/10)%10); n[1]=(char)('0'+dev%10); n[2]=0; fbcon_puts(n);
    fbcon_puts(" fn="); n[0]=(char)('0'+fn); n[1]=0; fbcon_puts(n);
    fbcon_puts(" ven="); put_hex16(vendor); fbcon_puts(" dev="); put_hex16(device);
    fbcon_puts(" class="); put_hex16((UINT16)((cls<<8)|sub));
    fbcon_puts("\n");
}

void hwdetect_scan(void){
    fbcon_puts("[hw] PCI scan (detect only)\n");
    for(int bus=0; bus<256; bus++){
        for(int dev=0; dev<32; dev++){
            UINT32 id0 = pci_read((UINT8)bus,(UINT8)dev,0,0);
            UINT16 v0 = (UINT16)(id0 & 0xFFFF);
            if(v0 == 0xFFFF) continue;
            /* check multifunction */
            UINT32 hdr = pci_read((UINT8)bus,(UINT8)dev,0,0x0C);
            int mf = ((hdr >> 16) & 0x80) != 0;
            int fnmax = mf ? 8 : 1;
            for(int fn=0; fn<fnmax; fn++){
                UINT32 id = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0);
                UINT16 vendor = (UINT16)(id & 0xFFFF);
                UINT16 device = (UINT16)(id >> 16);
                if(vendor == 0xFFFF) continue;
                UINT32 classreg = pci_read((UINT8)bus,(UINT8)dev,(UINT8)fn,0x08);
                UINT8 cls = (classreg >> 24) & 0xFF;
                UINT8 sub = (classreg >> 16) & 0xFF;
                const char *kind = "device";
                if(cls == 0x03) kind = "GPU/display";
                else if(cls == 0x02) kind = "NIC";
                else if(cls == 0x04) kind = "Audio";
                else if(cls == 0x01) kind = "Storage";
                else if(cls == 0x0C && sub == 0x03) kind = "USB";
                else if(cls == 0x06) kind = "Bridge";
                else if(cls == 0x0D) kind = "Wireless";
                /* only log interesting ones */
                if(cls==0x03 || cls==0x02 || cls==0x04 || (cls==0x0C && sub==0x03) || cls==0x01) {
                    log_dev(kind,(UINT8)bus,(UINT8)dev,(UINT8)fn,vendor,device,cls,sub);
                    /* special note for RX580 2048SP (Polaris 20/ELL, common IDs) */
                    if(vendor==0x1002 && (device==0x6FDF || device==0x67DF || device==0x5800 || device==0x5804 || device==0x5808)){
                        fbcon_puts("[hw] note: AMD Polaris/RX580-class GPU detected (GOP framebuffer only)\n");
                    }
                }
            }
        }
    }
}
