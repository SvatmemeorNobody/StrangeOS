#include "ata.h"
#include "ahci.h"
#include "port.h"
#include "../kernel.h"
#include "../lib/console/fbcon.h"

#define ATA_PRIMARY_IO    0x1F0
#define ATA_PRIMARY_CTRL  0x3F6
#define ATA_SECONDARY_IO  0x170
#define ATA_SECONDARY_CTRL 0x376

/* Register offsets from io_base */
#define ATA_REG_DATA      0
#define ATA_REG_ERROR     1
#define ATA_REG_FEATURES  1
#define ATA_REG_SECCOUNT  2
#define ATA_REG_LBA_LO    3
#define ATA_REG_LBA_MID   4
#define ATA_REG_LBA_HI    5
#define ATA_REG_DRIVE     6
#define ATA_REG_STATUS    7
#define ATA_REG_COMMAND   7

/* Status bits */
#define ATA_SR_BSY   0x80
#define ATA_SR_DRDY  0x40
#define ATA_SR_DF    0x20
#define ATA_SR_DSC   0x10
#define ATA_SR_DRQ   0x08
#define ATA_SR_ERR   0x01

/* Commands */
#define ATA_CMD_READ     0x20
#define ATA_CMD_WRITE    0x30
#define ATA_CMD_IDENTIFY 0xEC

#define ATA_MAX_DEVS 12
static AtaDevice g_devs[ATA_MAX_DEVS];
static int       g_count = 0;

AtaDevice *ahci_alloc_device(void) {
    if (g_count >= ATA_MAX_DEVS) return 0;
    AtaDevice *d = &g_devs[g_count++];
    d->present = 0;
    d->type = ATA_TYPE_AHCI;
    d->ahci_port = 0;
    return d;
}

static inline void io_delay400(void) {
     
    inb(ATA_PRIMARY_CTRL);
    inb(ATA_PRIMARY_CTRL);
    inb(ATA_PRIMARY_CTRL);
    inb(ATA_PRIMARY_CTRL);
}

 
static UINT8 wait_not_busy(UINT16 io_base) {
    for (int i = 0; i < 1000000; i++) {
        UINT8 st = inb(io_base + ATA_REG_STATUS);
        if (!(st & ATA_SR_BSY)) return st;
    }
    return 0xFF;
}

 
static UINT8 wait_drq(UINT16 io_base) {
    for (int i = 0; i < 1000000; i++) {
        UINT8 st = inb(io_base + ATA_REG_STATUS);
        if (st & ATA_SR_ERR) return st;
        if (st & ATA_SR_DF)  return st;
        if (st & ATA_SR_DRQ) return st;
        if (!(st & ATA_SR_BSY) && (st & ATA_SR_DRDY) == 0) return st;
    }
    return 0xFF;
}

static void ata_soft_reset(UINT16 ctrl_base) {
    outb(ctrl_base, 0x04);   /* SRST = 1 */
    io_delay400();
    outb(ctrl_base, 0x00);   /* SRST = 0 */
    io_delay400();
}

 
static int ata_identify(UINT16 io_base, UINT16 ctrl_base, int master, AtaDevice *out) {
     
    outb(io_base + ATA_REG_DRIVE, master ? 0xA0 : 0xB0);
    io_delay400();

     
    outb(io_base + ATA_REG_SECCOUNT, 0);
    outb(io_base + ATA_REG_LBA_LO,   0);
    outb(io_base + ATA_REG_LBA_MID,  0);
    outb(io_base + ATA_REG_LBA_HI,   0);
    outb(io_base + ATA_REG_COMMAND,  ATA_CMD_IDENTIFY);
    io_delay400();

    UINT8 st = inb(io_base + ATA_REG_STATUS);
    if (st == 0) return 0;            /* no device */

    st = wait_not_busy(io_base);
    if (st == 0xFF) return 0;

     
    if (inb(io_base + ATA_REG_LBA_MID) != 0 ||
        inb(io_base + ATA_REG_LBA_HI)  != 0) return 0;

    st = wait_drq(io_base);
    if (st == 0xFF || (st & ATA_SR_ERR)) return 0;

     
    UINT16 id[256];
    for (int i = 0; i < 256; i++) id[i] = inw(io_base + ATA_REG_DATA);

     
    for (int i = 0; i < 20; i++) {
        UINT16 w = id[27 + i];
        out->model[i*2]     = (char)(w >> 8);
        out->model[i*2 + 1] = (char)(w & 0xFF);
    }
    out->model[40] = 0;
    /* Trim trailing spaces */
    for (int i = 39; i >= 0 && out->model[i] == ' '; i--) out->model[i] = 0;

    /* Serial string — words 10..19 */
    for (int i = 0; i < 10; i++) {
        UINT16 w = id[10 + i];
        out->serial[i*2]     = (char)(w >> 8);
        out->serial[i*2 + 1] = (char)(w & 0xFF);
    }
    out->serial[20] = 0;
    for (int i = 19; i >= 0 && out->serial[i] == ' '; i--) out->serial[i] = 0;

     
    out->sectors = (UINT32)id[60] | ((UINT32)id[61] << 16);

     
    out->lba48 = (id[83] & (1 << 10)) ? 1 : 0;

    out->io_base   = io_base;
    out->ctrl_base = ctrl_base;
    out->is_master = master;
    out->is_primary = (io_base == ATA_PRIMARY_IO);
    out->type      = ATA_TYPE_PIO;
    out->ahci_port = 0;
    out->present   = 1;
    return 1;
}

int ata_init(void) {
    g_count = 0;
    for (int i = 0; i < ATA_MAX_DEVS; i++) {
        g_devs[i].present = 0;
        g_devs[i].type = ATA_TYPE_PIO;
        g_devs[i].ahci_port = 0;
    }

    /* Soft-reset both channels first */
    ata_soft_reset(ATA_PRIMARY_CTRL);
    ata_soft_reset(ATA_SECONDARY_CTRL);

     
    if (ata_identify(ATA_PRIMARY_IO,   ATA_PRIMARY_CTRL,   1, &g_devs[g_count]))
        g_count++;
    if (ata_identify(ATA_PRIMARY_IO,   ATA_PRIMARY_CTRL,   0, &g_devs[g_count]))
        g_count++;
    if (ata_identify(ATA_SECONDARY_IO, ATA_SECONDARY_CTRL, 1, &g_devs[g_count]))
        g_count++;
    if (ata_identify(ATA_SECONDARY_IO, ATA_SECONDARY_CTRL, 0, &g_devs[g_count]))
        g_count++;

     
    ahci_init();

    return 0;
}

int        ata_count(void)       { return g_count; }
AtaDevice *ata_get(int idx)      { return (idx >= 0 && idx < g_count) ? &g_devs[idx] : 0; }

 
static void ata_setup_lba(AtaDevice *d, UINT32 lba, UINT8 count) {
    UINT16 base = d->io_base;

    outb(base + ATA_REG_DRIVE, (UINT8)(0xE0 | ((lba >> 24) & 0x0F) |
                                       (d->is_master ? 0 : 0x10)));
    io_delay400();

    outb(base + ATA_REG_SECCOUNT, count);
    outb(base + ATA_REG_LBA_LO, (UINT8)(lba & 0xFF));
    outb(base + ATA_REG_LBA_MID, (UINT8)((lba >> 8) & 0xFF));
    outb(base + ATA_REG_LBA_HI, (UINT8)((lba >> 16) & 0xFF));
}

int ata_read(AtaDevice *d, UINT32 lba, UINT8 count, void *buf) {
    if (!d || !d->present || count == 0) return -1;
    if (d->type == ATA_TYPE_AHCI) return ahci_read(d, lba, count, buf);
    UINT16 base = d->io_base;

    UINT8 st = wait_not_busy(base);
    if (st == 0xFF) return -2;

    ata_setup_lba(d, lba, count);
    outb(base + ATA_REG_COMMAND, ATA_CMD_READ);

    UINT16 *out = (UINT16 *)buf;
    for (int s = 0; s < count; s++) {
        st = wait_drq(base);
        if (st == 0xFF || (st & ATA_SR_ERR) || (st & ATA_SR_DF)) return -3;

        for (int i = 0; i < 256; i++) {
            out[s * 256 + i] = inw(base + ATA_REG_DATA);
        }
    }

     
    inb(base + ATA_REG_STATUS);
    return 0;
}

int ata_write(AtaDevice *d, UINT32 lba, UINT8 count, const void *buf) {
    if (d->type == ATA_TYPE_AHCI) return ahci_write(d, lba, count, buf);
    UINT16 base = d->io_base;

    UINT8 st = wait_not_busy(base);
    if (st == 0xFF) return -2;

    ata_setup_lba(d, lba, count);
    outb(base + ATA_REG_COMMAND, ATA_CMD_WRITE);

    const UINT16 *in = (const UINT16 *)buf;
    for (int s = 0; s < count; s++) {
        st = wait_drq(base);
        if (st == 0xFF || (st & ATA_SR_ERR) || (st & ATA_SR_DF)) return -3;

        for (int i = 0; i < 256; i++) {
            outw(base + ATA_REG_DATA, in[s * 256 + i]);
        }
    }

     
    outb(base + ATA_REG_COMMAND, 0xE7);   /* CACHE FLUSH */
    wait_not_busy(base);

    return 0;
}
