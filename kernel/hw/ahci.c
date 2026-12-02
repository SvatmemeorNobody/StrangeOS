#include "ahci.h"
#include "port.h"
#include "../kernel.h"
#include "../lib/pci/pci.h"
#include "../mem/paging.h"
#include "../lib/console/fbcon.h"

extern void *kmalloc(UINTN size);
extern UINT64 pmem_alloc_frame(void);

#define AHCI_CLASS 0x01
#define AHCI_SUB   0x06

/* HBA registers */
#define HBA_CAP  0x00
#define HBA_GHC  0x04
#define HBA_IS   0x08
#define HBA_PI   0x0C
#define HBA_VS   0x10

#define GHC_AE   (1u << 31)
#define GHC_IE   (1u << 1)
#define GHC_HR   (1u << 0)

/* Port registers */
#define P_CLB  0x00
#define P_CLBU 0x04
#define P_FB   0x08
#define P_FBU  0x0C
#define P_IS   0x10
#define P_IE   0x14
#define P_CMD  0x18
#define P_TFD  0x20
#define P_SIG  0x24
#define P_SSTS 0x28
#define P_SCTL 0x2C
#define P_SERR 0x30
#define P_CI   0x38

#define P_CMD_ST  (1u << 0)
#define P_CMD_FRE (1u << 4)
#define P_CMD_FR  (1u << 14)
#define P_CMD_CR  (1u << 15)

#define P_TFD_BSY 0x80
#define P_TFD_DRQ 0x08
#define P_TFD_ERR 0x01

#define FIS_TYPE_REG_H2D 0x27
#define ATA_CMD_READ_DMA_EX  0x25
#define ATA_CMD_WRITE_DMA_EX 0x35
#define ATA_CMD_IDENTIFY     0xEC

typedef volatile UINT32 v32;
typedef volatile UINT8  v8;

typedef struct {
    UINT32 clb;
    UINT32 clbu;
    UINT32 fb;
    UINT32 fbu;
    UINT32 is;
    UINT32 ie;
    UINT32 cmd;
    UINT32 rsv0;
    UINT32 tfd;
    UINT32 sig;
    UINT32 ssts;
    UINT32 sctl;
    UINT32 serr;
    UINT32 sact;
    UINT32 ci;
    UINT32 sntf;
    UINT32 fbs;
    UINT32 rsv1[11];
    UINT32 vendor[4];
} __attribute__((packed)) HbaPort;

typedef struct {
    UINT32 cap;
    UINT32 ghc;
    UINT32 is;
    UINT32 pi;
    UINT32 vs;
    UINT32 ccc_ctl;
    UINT32 ccc_pts;
    UINT32 em_loc;
    UINT32 em_ctl;
    UINT32 cap2;
    UINT32 bohc;
    UINT8  rsv[0xA0-0x2C];
    UINT8  vendor[0x100-0xA0];
    HbaPort ports[32];
} __attribute__((packed)) HbaMem;

typedef struct {
    UINT8  cfl:5;
    UINT8  a:1;
    UINT8  w:1;
    UINT8  p:1;
    UINT8  r:1;
    UINT8  b:1;
    UINT8  c:1;
    UINT8  rsv0:1;
    UINT8  pmp:4;
    UINT16 prdtl;
    volatile UINT32 prdbc;
    UINT32 ctba;
    UINT32 ctbau;
    UINT32 rsv1[4];
} __attribute__((packed)) HbaCmdHeader;

typedef struct {
    UINT32 dba;
    UINT32 dbau;
    UINT32 rsv0;
    UINT32 dbc:22;
    UINT32 rsv1:9;
    UINT32 i:1;
} __attribute__((packed)) HbaPrdtEntry;

typedef struct {
    UINT8  cfis[64];
    UINT8  acmd[16];
    UINT8  rsv[48];
    HbaPrdtEntry prdt[8];
} __attribute__((packed)) HbaCmdTbl;

typedef struct {
    UINT8 fis_type;
    UINT8 pmport:4;
    UINT8 rsv0:3;
    UINT8 c:1;
    UINT8 command;
    UINT8 featurel;
    UINT8 lba0, lba1, lba2, device;
    UINT8 lba3, lba4, lba5, featureh;
    UINT8 countl, counth, icc, control;
    UINT8 rsv1[4];
} __attribute__((packed)) FisRegH2D;

static HbaMem *g_hba = 0;
static int g_ahci_devs = 0;

static void port_stop(HbaPort *p) {
    p->cmd &= ~P_CMD_ST;
    p->cmd &= ~P_CMD_FRE;
    for (int i = 0; i < 1000000; i++) {
        if (!(p->cmd & P_CMD_CR) && !(p->cmd & P_CMD_FR)) return;
    }
}

static void port_start(HbaPort *p) {
    for (int i = 0; i < 1000000; i++) {
        if (!(p->cmd & P_CMD_CR)) break;
    }
    p->cmd |= P_CMD_FRE;
    p->cmd |= P_CMD_ST;
}

static int find_slot(HbaPort *p) {
    UINT32 slots = p->sact | p->ci;
    for (int i = 0; i < 32; i++) {
        if ((slots & (1u << i)) == 0) return i;
    }
    return -1;
}

static int ahci_cmd(AtaDevice *d, UINT8 cmd, UINT32 lba, UINT16 count, void *buf, int write) {
    HbaPort *p = (HbaPort *)d->ahci_port;
    if (!p) return -1;
    p->is = (UINT32)-1;
    int slot = find_slot(p);
    if (slot < 0) return -2;

    HbaCmdHeader *hdr = (HbaCmdHeader *)(UINTN)(((UINT64)p->clbu << 32) | p->clb);
    hdr += slot;
    hdr->cfl = sizeof(FisRegH2D) / 4;
    hdr->w = write ? 1 : 0;
    hdr->prdtl = 1;
    hdr->c = 1;

    HbaCmdTbl *tbl = (HbaCmdTbl *)(UINTN)(((UINT64)hdr->ctbau << 32) | hdr->ctba);
    for (UINTN i = 0; i < sizeof(HbaCmdTbl); i++) ((UINT8 *)tbl)[i] = 0;

    UINT64 buf_phys = (UINT64)(UINTN)buf;
    tbl->prdt[0].dba = (UINT32)buf_phys;
    tbl->prdt[0].dbau = (UINT32)(buf_phys >> 32);
    tbl->prdt[0].dbc = (UINT32)count * 512 - 1;
    tbl->prdt[0].i = 1;

    FisRegH2D *fis = (FisRegH2D *)tbl->cfis;
    fis->fis_type = FIS_TYPE_REG_H2D;
    fis->c = 1;
    fis->command = cmd;
    fis->lba0 = (UINT8)lba;
    fis->lba1 = (UINT8)(lba >> 8);
    fis->lba2 = (UINT8)(lba >> 16);
    fis->device = 1u << 6; /* LBA mode */
    fis->lba3 = (UINT8)(lba >> 24);
    fis->lba4 = 0;
    fis->lba5 = 0;
    fis->countl = (UINT8)count;
    fis->counth = (UINT8)(count >> 8);

    for (int i = 0; i < 1000000; i++) {
        if (!(p->tfd & (P_TFD_BSY | P_TFD_DRQ))) break;
    }
    p->ci = 1u << slot;
    for (int i = 0; i < 2000000; i++) {
        if (!(p->ci & (1u << slot))) break;
        if (p->is & (1u << 30)) return -3; /* task file error */
    }
    if (p->ci & (1u << slot)) return -4;
    if (p->is & (1u << 30)) return -5;
    return 0;
}

int ahci_read(AtaDevice *d, UINT32 lba, UINT8 count, void *buf) {
    if (!d || !d->present || !buf || count == 0) return -1;
    return ahci_cmd(d, ATA_CMD_READ_DMA_EX, lba, count, buf, 0);
}

int ahci_write(AtaDevice *d, UINT32 lba, UINT8 count, const void *buf) {
    if (!d || !d->present || !buf || count == 0) return -1;
    return ahci_cmd(d, ATA_CMD_WRITE_DMA_EX, lba, count, (void *)(UINTN)buf, 1);
}

static int port_rebase(HbaPort *p, int portno) {
    (void)portno;
    port_stop(p);

    UINT64 clb = pmem_alloc_frame();
    UINT64 fb  = pmem_alloc_frame();
    UINT64 ct0 = pmem_alloc_frame();
    UINT64 ct1 = pmem_alloc_frame();
    if (!clb || !fb || !ct0 || !ct1) return -1;
    for (UINTN i = 0; i < 4096; i++) {
        ((UINT8 *)(UINTN)clb)[i] = 0;
        ((UINT8 *)(UINTN)fb)[i] = 0;
        ((UINT8 *)(UINTN)ct0)[i] = 0;
        ((UINT8 *)(UINTN)ct1)[i] = 0;
    }
    p->clb = (UINT32)clb;
    p->clbu = (UINT32)(clb >> 32);
    p->fb = (UINT32)fb;
    p->fbu = (UINT32)(fb >> 32);

    HbaCmdHeader *hdr = (HbaCmdHeader *)(UINTN)clb;
    for (int i = 0; i < 32; i++) {
        hdr[i].prdtl = 8;
        UINT64 cta = (i < 16) ? (ct0 + (UINT64)i * 256)
                              : (ct1 + (UINT64)(i - 16) * 256);
        hdr[i].ctba = (UINT32)cta;
        hdr[i].ctbau = (UINT32)(cta >> 32);
    }
    port_start(p);
    return 0;
}

static int port_identify(AtaDevice *d) {
    UINT64 id_phys = pmem_alloc_frame();
    if (!id_phys) return -1;
    UINT16 *id = (UINT16 *)(UINTN)id_phys;
    for (int i = 0; i < 256; i++) id[i] = 0;
    if (ahci_cmd(d, ATA_CMD_IDENTIFY, 0, 1, id, 0) != 0) return -1;
    for (int i = 0; i < 20; i++) {
        UINT16 w = id[27 + i];
        d->model[i*2] = (char)(w >> 8);
        d->model[i*2+1] = (char)(w & 0xFF);
    }
    d->model[40] = 0;
    for (int i = 39; i >= 0 && d->model[i] == ' '; i--) d->model[i] = 0;
    d->sectors = (UINT32)id[60] | ((UINT32)id[61] << 16);
    if (id[83] & (1u << 10)) { /* LBA48 */
        d->lba48 = 1;
        UINT64 s48 = ((UINT64)id[100]) | ((UINT64)id[101] << 16) | ((UINT64)id[102] << 32) | ((UINT64)id[103] << 48);
        if (s48) d->sectors = s48;
    }
    return 0;
}

int ahci_init(void) {
    static PciDev devs[PCI_MAX_DEVS];
    int n = pci_scan(devs, PCI_MAX_DEVS);
    if (n <= 0) return -1;
    PciDev *d = pci_find_class(devs, n, AHCI_CLASS, AHCI_SUB);
    if (!d) { fbcon_puts("ahci: no controller\n"); return -1; }

    UINT64 abar = d->bar_addr[5] & ~0xFULL;
    if (!abar) { fbcon_puts("ahci: no ABAR\n"); return -1; }
    for (UINT64 off = 0; off < 0x2000; off += 4096) {
        paging_map_page(abar + off, abar + off, PTE_PRESENT | PTE_WRITE | PTE_PCD | PTE_PWT);
    }
    g_hba = (HbaMem *)(UINTN)abar;
    g_hba->ghc |= GHC_AE;

    UINT32 pi = g_hba->pi;
    int added = 0;
    for (int i = 0; i < 32; i++) {
        if (!(pi & (1u << i))) continue;
        HbaPort *p = &g_hba->ports[i];
        UINT32 ssts = p->ssts;
        UINT8 det = ssts & 0x0F;
        UINT8 ipm = (ssts >> 8) & 0x0F;
        if (det != 3 || ipm != 1) continue; /* not active */
        if (p->sig == 0xEB140101) continue; /* ATAPI */

        AtaDevice *ad = ata_get(ata_count());
         
        extern AtaDevice *ahci_alloc_device(void);
        ad = ahci_alloc_device();
        if (!ad) break;
        ad->present = 1;
        ad->type = ATA_TYPE_AHCI;
        ad->ahci_port = p;
        ad->lba48 = 0;
        ad->sectors = 0;
        if (port_rebase(p, i) != 0) { ad->present = 0; continue; }
        if (port_identify(ad) != 0) { ad->present = 0; continue; }
        added++;
        fbcon_puts("ahci: disk ");
        fbcon_puts(ad->model);
        fbcon_puts("\n");
    }
    g_ahci_devs = added;
    return added > 0 ? 0 : -1;
}
