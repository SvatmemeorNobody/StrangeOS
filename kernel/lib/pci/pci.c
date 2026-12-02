#include "pci.h"
#include "../../hw/port.h"
#include "../console/fbcon.h"

 

/* ---- raw config space ---- */

static UINT32 cfg_addr(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
     
    return 0x80000000u
         | ((UINT32)bus << 16)
         | ((UINT32)dev << 11)
         | ((UINT32)fn << 8)
         | (off & 0xFC);
}

UINT32 pci_cfg_read32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    outl(PCI_CFG_ADDR_PORT, cfg_addr(bus, dev, fn, off));
    return inl(PCI_CFG_DATA_PORT);
}

void pci_cfg_write32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off, UINT32 val) {
    outl(PCI_CFG_ADDR_PORT, cfg_addr(bus, dev, fn, off));
    outl(PCI_CFG_DATA_PORT, val);
}

UINT16 pci_cfg_read16(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    UINT32 v = pci_cfg_read32(bus, dev, fn, off & ~3u);
    return (off & 2) ? (UINT16)(v >> 16) : (UINT16)v;
}

UINT8 pci_cfg_read8(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    UINT32 v = pci_cfg_read32(bus, dev, fn, off & ~3u);
    return (UINT8)(v >> ((off & 3) * 8));
}

/* ---- BAR sizing ---- */

 
static UINT32 bar_mask(UINT8 flags) {
    return (flags & PCI_BAR_F_IO) ? 0xFFFFFFFCu : 0xFFFFFFF0u;
}

int pci_size_bar(PciDev *d, int idx) {
    if (idx < 0 || idx > 5) return -1;
    UINT8  off   = (UINT8)(PCI_BAR0 + idx * 4);
    UINT32 save = pci_cfg_read32(d->bus, d->dev, d->fn, off);
    if (save == 0) { d->bar_size[idx] = 0; return -1; }   /* unimplemented */

     
    UINT8 flags = d->bar_flags[idx];

    pci_cfg_write32(d->bus, d->dev, d->fn, off, 0xFFFFFFFFu);
    UINT32 sized = pci_cfg_read32(d->bus, d->dev, d->fn, off);
    pci_cfg_write32(d->bus, d->dev, d->fn, off, save);   /* always put it back */

    UINT32 mask = bar_mask(flags);
    UINT32 v = sized & mask;
    if (v == 0xFFFFFFFFu || v == 0) {
         
        d->bar_size[idx] = 0;
        return -1;
    }
    d->bar_size[idx] = (~v) + 1;
    return 0;
}

/* ---- capability walk ---- */

UINT8 pci_find_capability(const PciDev *d, UINT8 id) {
     
    UINT8 ptr = pci_cfg_read8(d->bus, d->dev, d->fn, PCI_CAP_PTR);
    if (ptr < 0x40) return 0;              /* 0 means none; <0x40 is invalid */

     
    for (int guard = 0; guard < 48; guard++) {
        UINT8 id_here = pci_cfg_read8(d->bus, d->dev, d->fn, ptr);
        if (id_here == id) return ptr;
        UINT8 next = pci_cfg_read8(d->bus, d->dev, d->fn, (UINT8)(ptr + 1));
        if (next < 0x40) return 0;
        ptr = next;
    }
    return 0;
}

void pci_set_command(const PciDev *d, UINT16 set, UINT16 clear) {
    UINT32 cmd = pci_cfg_read16(d->bus, d->dev, d->fn, PCI_COMMAND);
    UINT16 next = (UINT16)((cmd | set) & ~(UINT32)clear & 0xFFFFu);
    if (next == cmd) return;
    pci_cfg_write32(d->bus, d->dev, d->fn, PCI_COMMAND, next);
}

/* ---- scan one bus ---- */

static int scan_bus(UINT8 bus, PciDev *out, int max, int *n, int depth);

static int record(PciDev *out, int max, int *n, UINT8 bus, UINT8 dev, UINT8 fn) {
    if (*n >= max) return -1;
    PciDev *d = &out[*n];
    for (int i = 0; i < (int)sizeof(*d); i++) ((UINT8 *)d)[i] = 0;

    d->bus = bus; d->dev = dev; d->fn = fn;
    d->vendor = pci_cfg_read16(bus, dev, fn, PCI_VENDOR_ID);
    d->device = pci_cfg_read16(bus, dev, fn, PCI_DEVICE_ID);
    d->class_prog  = pci_cfg_read8(bus, dev, fn, PCI_CLASS_PROG_IF);
    d->class_sub   = pci_cfg_read8(bus, dev, fn, PCI_CLASS_DEVICE);
    d->class_base  = pci_cfg_read8(bus, dev, fn, PCI_CLASS_BASE);
    d->header_type = pci_cfg_read8(bus, dev, fn, PCI_HEADER_TYPE);

     
    int next_bar = -1;
    for (int i = 0; i < 6; i++) {
        UINT32 lo = pci_cfg_read32(bus, dev, fn, (UINT8)(PCI_BAR0 + i * 4));
        if (lo == 0) { d->bar_flags[i] = 0; continue; }   /* unimplemented */

         
        UINT8  flags = 0;
        UINT32 mask;
        if (lo & 1u) {
            flags = PCI_BAR_F_IO;
            mask  = 0xFFFFFFFCu;
        } else {
             
             
            if ((lo & 0x6u) == 0x4u) flags |= PCI_BAR_F_64BIT;
            if (lo & 0x8u)           flags |= PCI_BAR_F_PREFETCH;
            mask = 0xFFFFFFF0u;
        }

        UINT64 base = (UINT64)(lo & mask);
        if (flags & PCI_BAR_F_64BIT) {
             
            if (i + 1 >= 6) break;
            UINT32 hi = pci_cfg_read32(bus, dev, fn,
                                       (UINT8)(PCI_BAR0 + (i + 1) * 4));
            base |= ((UINT64)hi) << 32;
            d->bar_size[i + 1]   = 0;
            d->bar_flags[i + 1]  = PCI_BAR_F_CONSUMED;  /* not its own BAR */
            d->bar_addr[i + 1]   = 0;
            next_bar = i + 2;
        } else {
            next_bar = i + 1;
        }

        d->bar_flags[i] = flags;
        d->bar_addr[i]  = base;
        pci_size_bar(d, i);       

        i = next_bar - 1;
    }
    (*n)++;
    return 0;
}

static int scan_bus(UINT8 bus, PciDev *out, int max, int *n, int depth) {
     
    if (depth > 8) return 0;

    for (UINT8 dev = 0; dev < 32; dev++) {
        UINT8 fn_limit = 1;
        for (UINT8 fn = 0; fn < fn_limit; fn++) {
            UINT16 vendor = pci_cfg_read16(bus, dev, fn, PCI_VENDOR_ID);
            if (vendor == 0xFFFFu) {
                 
                if (fn == 0) break;
                continue;
            }
            if (record(out, max, n, bus, dev, fn) != 0) return -1;

            UINT8 cls = pci_cfg_read8(bus, dev, fn, PCI_CLASS_BASE);
            UINT8 sub = pci_cfg_read8(bus, dev, fn, PCI_CLASS_DEVICE);
            int is_bridge = (cls == 0x06 && (sub == 0x04 || sub == 0x02));

            if (is_bridge) {
                 
                UINT8 sec = pci_cfg_read8(bus, dev, fn, 0x19);
                if (cls == 0x06 && sub == 0x02)
                    sec = pci_cfg_read8(bus, dev, fn, 0x1A);
                if (sec != 0 && sec != bus) {
                    scan_bus(sec, out, max, n, depth + 1);
                }
            }

            if (fn == 0) {
                UINT8 ht = pci_cfg_read8(bus, dev, fn, PCI_HEADER_TYPE);
                if (ht & PCI_HDR_MULTIFUNC) fn_limit = 8;
            }
        }
    }
    return 0;
}

int pci_scan(PciDev *out, int max) {
    if (!out || max <= 0) return -1;
    int n = 0;
    if (scan_bus(0, out, max, &n, 0) != 0) return -1;
    return n;
}

PciDev *pci_find_class(PciDev *devs, int n, UINT8 base, UINT8 sub) {
    for (int i = 0; i < n; i++)
        if (devs[i].class_base == base && devs[i].class_sub == sub)
            return &devs[i];
    return 0;
}

PciDev *pci_find_id(PciDev *devs, int n, UINT16 vendor, UINT16 device) {
    for (int i = 0; i < n; i++)
        if (devs[i].vendor == vendor && devs[i].device == device)
            return &devs[i];
    return 0;
}
int pci_assign_bar(PciDev *d, int idx, UINT64 addr) {
    if (idx < 0 || idx > 5) return -1;
    if (!d->bar_flags[idx]) return -1;

    UINT64 mask = (d->bar_flags[idx] & PCI_BAR_F_IO) ? 0xFFFFFFFCu : 0xFFFFFFF0u;
    UINT64 lo   = addr & mask;

    pci_cfg_write32(d->bus, d->dev, d->fn, (UINT8)(PCI_BAR0 + idx * 4),
                    (UINT32)lo);
    if (d->bar_flags[idx] & PCI_BAR_F_64BIT) {
        if (idx + 1 > 5) return -1;
        pci_cfg_write32(d->bus, d->dev, d->fn, (UINT8)(PCI_BAR0 + (idx + 1) * 4),
                        (UINT32)(addr >> 32));
    }

     
    UINT32 rb = pci_cfg_read32(d->bus, d->dev, d->fn, (UINT8)(PCI_BAR0 + idx * 4));
    if ((UINT64)(rb & mask) != lo) return -1;
    d->bar_addr[idx] = addr;
    return 0;
}

UINT64 pci_find_mmio_hole(const PciDev *devs, int n, UINT64 base,
                          UINT64 size, UINT64 limit) {
    if (size == 0) return 0;
    UINT64 a = (base + size - 1) & ~(size - 1);      /* align UP to the size */
    if (a < base) return 0;

    /* Move up one whole BAR at a time until nothing overlaps. Finite because
     * `limit` is finite; `limit` being reached is the answer "no hole". */
    for (int guard = 0; guard < 4096; guard++) {
        if (a + size > limit || a + size < a) return 0;
        int clash = 0;
        for (int i = 0; i < n; i++) {
            for (int b = 0; b < 6; b++) {
                UINT8 bf = devs[i].bar_flags[b];
                if (!bf || (bf & PCI_BAR_F_CONSUMED)) continue;
                if (bf & PCI_BAR_F_IO) continue;   /* I/O ports are not MMIO */
                UINT64 s = devs[i].bar_size[b];
                if (!s) continue;
                UINT64 lo = devs[i].bar_addr[b], hi = lo + s;
                if (a < hi && lo < a + size) { clash = 1; break; }
            }
            if (clash) break;
        }
        if (!clash) return a;
         
        UINT64 next = 0;
        for (int i = 0; i < n && !next; i++) {
            for (int b = 0; b < 6; b++) {
                UINT8 bf = devs[i].bar_flags[b];
                if (!bf || (bf & PCI_BAR_F_CONSUMED) || (bf & PCI_BAR_F_IO)) continue;
                UINT64 s = devs[i].bar_size[b];
                if (!s) continue;
                UINT64 lo = devs[i].bar_addr[b], hi = lo + s;
                if (a < hi && lo < a + size)
                    next = (hi + size - 1) & ~(size - 1);
            }
        }
        if (!next || next <= a) return 0;
        a = next;
    }
    return 0;
}

/* i440fx / piix: 0x60 is PCI_MEM_BASE, 0x64 is PCI_MEM_LIMIT, and both are
 * 32-bit registers holding base[31:16] in the high half -- a 1 MB granularity
 * window. The bits below that are read-only and hold the low bits of the
 * current address, which is why reading them and shifting is not optional. */
int pci_mem_window(PciDev *devs, int n, UINT64 *lo, UINT64 *hi) {
    PciDev *hb = 0;
    for (int i = 0; i < n; i++)
        if (devs[i].class_base == 0x06 && devs[i].class_sub == 0x00) { hb = &devs[i]; break; }
    if (!hb) return -1;

    UINT32 b = pci_cfg_read32(hb->bus, hb->dev, hb->fn, 0x60);
    UINT32 l = pci_cfg_read32(hb->bus, hb->dev, hb->fn, 0x64);

    UINT64 base = (UINT64)(b & 0xFFF00000u);
    UINT64 lim  = (UINT64)(l & 0xFFF00000u);

     
    if (base > lim) return -1;
    if (base == 0 && lim == 0) return -1;

    if (lo) *lo = base;
    if (hi) *hi = lim | 0xFFFFFu;
    return 0;
}
