#ifndef PCI_H
#define PCI_H

#include "../efi.h"

 

/* ---- config space ports ---- */

#define PCI_CFG_ADDR_PORT  0x0CF8
#define PCI_CFG_DATA_PORT  0x0CFC

 

#define PCI_VENDOR_ID       0x00
#define PCI_DEVICE_ID       0x02
#define PCI_COMMAND         0x04
#define PCI_STATUS          0x06
#define PCI_REVISION        0x08
#define PCI_CLASS_PROG_IF   0x09
#define PCI_CLASS_DEVICE    0x0A       /* subclass */
#define PCI_CLASS_BASE      0x0B       /* base class */
#define PCI_HEADER_TYPE     0x0E
#define PCI_BIST            0x0F
#define PCI_BAR0            0x10
#define PCI_CAP_PTR         0x34       /* first capability in the list */

/* COMMAND bits */
#define PCI_CMD_IO          0x0001
#define PCI_CMD_MEM         0x0002
#define PCI_CMD_BUS_MASTER  0x0004

/* HEADER_TYPE bits */
#define PCI_HDR_MULTIFUNC   0x80
#define PCI_HDR_TYPE_MASK   0x7F

 
#define PCI_CLASS_BRIDGE_PCI    0x0604
#define PCI_CLASS_BRIDGE_CARDBUS 0x0602
#define PCI_CLASS_DISPLAY       0x0300

 
#define PCI_CAP_ID_VENDOR  0x09    /* the virtio one */
#define PCI_CAP_ID_MSI     0x05
#define PCI_CAP_ID_MSI_X   0x11
#define PCI_CAP_ID_NOTIFY  0x12    /* PCI Express INTx, not virtio's */
#define PCI_CAP_ID_PM      0x01
#define PCI_CAP_ID_EXP     0x10

 
#define PCI_BAR_F_IO        0x01
#define PCI_BAR_F_64BIT     0x02     
#define PCI_BAR_F_PREFETCH  0x04
#define PCI_BAR_F_CONSUMED  0x80    

 
#define PCI_DEV(b, d, f)   ((UINT8)(((b) << 8) | ((d) << 3) | (f)))

/* ---- one device ---- */

typedef struct {
    UINT8  bus, dev, fn;
    UINT16 vendor, device;
    UINT8  class_base, class_sub, class_prog;
    UINT8  header_type;

     
    UINT64 bar_addr[6];
    UINT32 bar_size[6];
    UINT8  bar_flags[6];
} PciDev;

#define PCI_MAX_DEVS 48

 
_Static_assert(sizeof(PciDev) == 96, "PciDev layout drifted between TUs");
_Static_assert(__builtin_offsetof(PciDev, bar_addr) == 16, "PciDev.bar_addr moved");
_Static_assert(__builtin_offsetof(PciDev, bar_size) == 64, "PciDev.bar_size moved");
_Static_assert(__builtin_offsetof(PciDev, bar_flags) == 88, "PciDev.bar_flags moved");

 

UINT32 pci_cfg_read32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off);
UINT16 pci_cfg_read16(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off);
UINT8  pci_cfg_read8 (UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off);
void   pci_cfg_write32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off, UINT32 val);

/* ---- enumeration ---- */

 
int pci_scan(PciDev *out, int max);

 
PciDev *pci_find_class(PciDev *devs, int n, UINT8 base, UINT8 sub);

 
PciDev *pci_find_id(PciDev *devs, int n, UINT16 vendor, UINT16 device);

 
UINT8 pci_find_capability(const PciDev *d, UINT8 id);

 
void pci_set_command(const PciDev *d, UINT16 set, UINT16 clear);

 
int pci_size_bar(PciDev *d, int idx);

 
int pci_assign_bar(PciDev *d, int idx, UINT64 addr);

/* The 32-bit PCI memory hole, as configured by firmware, on the i440fx host
 * bridge. Everything a PCI device can decode lives inside it, and that is a
 * hardware window rather than a convention: a BAR programmed above
 * PCI_MEM_LIMIT is simply not routed, so the device never sees it and the
 * guest reads back whatever the unassigned handler returns.
 *
 * Returns 0 if there is no host bridge or it reports no window, which means
 * "do not guess" rather than "the whole address space". */
int pci_mem_window(PciDev *devs, int n, UINT64 *lo, UINT64 *hi);

/* Lowest address at or above `base`, aligned to `size`, that overlaps no
 * implemented BAR of any device in `devs` and does not run past `limit`.
 * Returns 0 if there is no such hole -- stated rather than clamped, because a
 * clamped address silently overlaps something. */
UINT64 pci_find_mmio_hole(const PciDev *devs, int n, UINT64 base,
                          UINT64 size, UINT64 limit);

#endif