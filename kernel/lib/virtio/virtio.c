#include "virtio.h"
#include "../console/fbcon.h"
#include "../../mem/paging.h"

 

PciDev *virtio_find(PciDev *devs, int n, int virtio_id) {
    UINT16 want = (UINT16)(VIRTIO_PCI_ID_BASE + virtio_id);
    for (int i = 0; i < n; i++)
        if (devs[i].vendor == VIRTIO_PCI_VENDOR &&
            devs[i].device >= VIRTIO_PCI_ID_BASE &&
            devs[i].device <= VIRTIO_PCI_ID_MASK &&
            devs[i].device == want)
            return &devs[i];
    return 0;
}

/* ---- raw device memory ---- */

 
static volatile UINT8 *mmio_at(VirtioPci *v, UINT32 off) {
    return (volatile UINT8 *)(UINTN)(v->mmio_base + v->common.offset + off);
}

UINT8 virtio_cc_r8(VirtioPci *v, UINT16 off)  { return *mmio_at(v, off); }
UINT16 virtio_cc_r16(VirtioPci *v, UINT16 off) {
    volatile UINT16 *p = (volatile UINT16 *)(UINTN)(v->mmio_base + v->common.offset + off);
    return *p;
}
UINT32 virtio_cc_r32(VirtioPci *v, UINT16 off) {
    volatile UINT32 *p = (volatile UINT32 *)(UINTN)(v->mmio_base + v->common.offset + off);
    return *p;
}
void virtio_cc_w8(VirtioPci *v, UINT16 off, UINT8 val) {
    *mmio_at(v, off) = val;
}
void virtio_cc_w16(VirtioPci *v, UINT16 off, UINT16 val) {
    volatile UINT16 *p = (volatile UINT16 *)(UINTN)(v->mmio_base + v->common.offset + off);
    *p = val;
}
void virtio_cc_w32(VirtioPci *v, UINT16 off, UINT32 val) {
    volatile UINT32 *p = (volatile UINT32 *)(UINTN)(v->mmio_base + v->common.offset + off);
    *p = val;
}

void virtio_cc_w64(VirtioPci *v, UINT16 off, UINT64 val) {
     
    virtio_cc_w32(v, off, (UINT32)val);
    virtio_cc_w32(v, (UINT16)(off + 4), (UINT32)(val >> 32));
}

/* ---- capability discovery ---- */

static void region_from_cap(VirtioRegion *r, const PciDev *d, UINT8 ptr) {
    r->cfg_type = pci_cfg_read8(d->bus, d->dev, d->fn, (UINT8)(ptr + VIRTIO_PCI_CAP_OFF_CFG_TYPE));
    r->bar      = pci_cfg_read8(d->bus, d->dev, d->fn, (UINT8)(ptr + VIRTIO_PCI_CAP_OFF_BAR));
    r->offset   = pci_cfg_read32(d->bus, d->dev, d->fn, (UINT8)(ptr + VIRTIO_PCI_CAP_OFF_OFFSET));
    r->length   = pci_cfg_read32(d->bus, d->dev, d->fn, (UINT8)(ptr + VIRTIO_PCI_CAP_OFF_LENGTH));
    r->mult     = 0;
}

int virtio_pci_probe(VirtioPci *v, PciDev *d) {
    for (int i = 0; i < (int)sizeof(*v); i++) ((UINT8 *)v)[i] = 0;
    v->dev = *d;

    UINT8 cap = pci_find_capability(d, PCI_CAP_ID_VENDOR);
    if (cap == 0) return -1;

     
    int seen = 0;
    UINT8 ptr = cap;
    for (int guard = 0; guard < 48; guard++) {
        UINT8 len = pci_cfg_read8(d->bus, d->dev, d->fn, (UINT8)(cap + 2));
        if (len < 16) return -2;              /* not a virtio_pci_cap */

        VirtioRegion r;
        region_from_cap(&r, d, ptr);

        if (r.cfg_type == VIRTIO_PCI_CAP_COMMON_CFG && !v->common.length) {
            v->common = r;
            seen |= 1;
        } else if (r.cfg_type == VIRTIO_PCI_CAP_NOTIFY_CFG && !v->have_notify) {
            if (len < VIRTIO_NOTIFY_CAP_MULT + 4) return -3;
            r.mult = pci_cfg_read32(d->bus, d->dev, d->fn,
                                    (UINT8)(ptr + VIRTIO_NOTIFY_CAP_MULT));
            v->notify = r;
            v->have_notify = 1;
            seen |= 2;
        } else if (r.cfg_type == VIRTIO_PCI_CAP_ISR_CFG && !v->have_isr) {
            v->isr = r; v->have_isr = 1;
        } else if (r.cfg_type == VIRTIO_PCI_CAP_DEVICE_CFG && !v->have_devcfg) {
            v->devcfg = r; v->have_devcfg = 1;
        }

        ptr = pci_cfg_read8(d->bus, d->dev, d->fn, (UINT8)(ptr + 1));
        if (ptr < 0x40) break;
    }

     
    if (!(seen & 1)) return -4;
    if (v->common.length < VIRTIO_CC_MIN_LEN) return -5;
    if (v->common.bar > 5) return -6;
    return 0;
}

/* ---- MMIO placement ---- */

int virtio_assign_mmio(VirtioPci *v, const PciDev *others, int nothers,
                       UINT64 base, UINT64 limit) {
    int bar = v->common.bar;
    if (bar > 5) return -1;
    if (v->dev.bar_flags[bar] & PCI_BAR_F_IO) return -2;
    if (v->dev.bar_flags[bar] & PCI_BAR_F_CONSUMED) return -3;

     
    if (v->dev.bar_addr[bar] != 0 && v->dev.bar_addr[bar] <= 0xFFFFFFFFULL) {
        v->mmio_base = v->dev.bar_addr[bar];
        v->mmio_len  = v->dev.bar_size[bar];
        v->mmio_assigned = 0;
        return 0;
    }

    UINT64 size = v->dev.bar_size[bar];
    if (!size) return -4;

    UINT64 at = pci_find_mmio_hole(others, nothers, base, size, limit);
    if (at == 0) return -5;

    if (pci_assign_bar(&v->dev, bar, at) != 0) return -6;

     
     
    UINT64 real_base = at;
    if (bar + 1 <= 5 && !(v->dev.bar_flags[bar] & PCI_BAR_F_64BIT)) {
        UINT32 nxt = pci_cfg_read32(v->dev.bus, v->dev.dev, v->dev.fn,
                                    (UINT8)(PCI_BAR0 + (bar + 1) * 4));
        if ((nxt & 0xFFFFFFF0u) == 0) {
            pci_cfg_write32(v->dev.bus, v->dev.dev, v->dev.fn,
                            (UINT8)(PCI_BAR0 + (bar + 1) * 4), 0);
        } else {
            real_base = ((UINT64)nxt << 32) | (at & 0xFFFFFFF0ULL);
        }
    }

    {
         
        UINT32 rb = pci_cfg_read32(v->dev.bus, v->dev.dev, v->dev.fn,
                                    (UINT8)(PCI_BAR0 + bar * 4));
        UINT32 rn = 0;
        if (bar + 1 <= 5)
            rn = pci_cfg_read32(v->dev.bus, v->dev.dev, v->dev.fn,
                                 (UINT8)(PCI_BAR0 + (bar + 1) * 4));
        char dbg[80];
        int d = 0;
        const char *hex = "0123456789abcdef";
        dbg[d++] = 'b'; dbg[d++] = 'a'; dbg[d++] = 'r'; dbg[d++] = '=';
        for (int i = 7; i >= 0; i--) dbg[d++] = hex[(rb >> (i * 4)) & 15];
        dbg[d++] = ' '; dbg[d++] = 'h'; dbg[d++] = 'i'; dbg[d++] = '=';
        for (int i = 7; i >= 0; i--) dbg[d++] = hex[(rn >> (i * 4)) & 15];
        dbg[d] = 0;
        fbcon_dbg("virtio: ");
        fbcon_dbg(dbg);
        fbcon_dbg("\n");
    }

     
    {
        extern int paging_set_page_flags(UINT64 virt, UINT64 flags);
        for (UINT64 off = 0; off < size; off += 4096) {
            if (paging_set_page_flags(real_base + off,
                    PTE_PRESENT | PTE_WRITE | PTE_PCD | PTE_PWT) != 0) {
                fbcon_puts("virtio: cannot map the mmio\n");
                return -7;
            }
        }
    }

    v->mmio_base = real_base;
    v->mmio_len  = size;
    v->mmio_assigned = 1;

     
    if (v->have_notify && v->notify.bar <= 5 &&
        !(v->dev.bar_flags[v->notify.bar] & PCI_BAR_F_CONSUMED)) {
        if (v->dev.bar_addr[v->notify.bar])
            v->notify_base = (UINT32)(v->dev.bar_addr[v->notify.bar] + v->notify.offset);
        else
            v->notify_base = (UINT32)(real_base + v->notify.offset);
    }
    return 0;
}

 

int virtio_init(VirtioPci *v, UINT32 want_lo, UINT32 want_hi) {
    extern void kernel_stall(UINTN ms);

     
    virtio_cc_w8(v, VIRTIO_CC_STATUS, 0);
    for (int i = 0; i < 200; i++) {
        if (virtio_cc_r8(v, VIRTIO_CC_STATUS) == 0) break;
        kernel_stall(1);
        if (i == 199) return -1;
    }

    /* 2-3. ACK then DRIVER. */
    virtio_cc_w8(v, VIRTIO_CC_STATUS, VIRTIO_S_ACKNOWLEDGE);
    virtio_cc_w8(v, VIRTIO_CC_STATUS, VIRTIO_S_ACKNOWLEDGE | VIRTIO_S_DRIVER);

     
    UINT32 dev_lo, dev_hi;
    virtio_cc_w32(v, VIRTIO_CC_DEV_FEAT_SELECT, 0);
    dev_lo = virtio_cc_r32(v, VIRTIO_CC_DEV_FEAT);
    virtio_cc_w32(v, VIRTIO_CC_DEV_FEAT_SELECT, 1);
    dev_hi = virtio_cc_r32(v, VIRTIO_CC_DEV_FEAT);

    UINT32 drv_lo = dev_lo & want_lo;
    UINT32 drv_hi = dev_hi & want_hi;

    virtio_cc_w32(v, VIRTIO_CC_DRV_FEAT_SELECT, 0);
    virtio_cc_w32(v, VIRTIO_CC_DRV_FEAT, drv_lo);
    virtio_cc_w32(v, VIRTIO_CC_DRV_FEAT_SELECT, 1);
    virtio_cc_w32(v, VIRTIO_CC_DRV_FEAT, drv_hi);

     
    UINT8 st = (UINT8)(virtio_cc_r8(v, VIRTIO_CC_STATUS) | VIRTIO_S_FEATURES_OK);
    virtio_cc_w8(v, VIRTIO_CC_STATUS, st);
    if (!(virtio_cc_r8(v, VIRTIO_CC_STATUS) & VIRTIO_S_FEATURES_OK)) {
        virtio_cc_w8(v, VIRTIO_CC_STATUS, (UINT8)(st | VIRTIO_S_FAILED));
        return -2;
    }

     
    virtio_cc_w8(v, VIRTIO_CC_STATUS,
                 (UINT8)(st | VIRTIO_S_DRIVER_OK));

     
    virtio_pci_features(v, &v->feat_lo, &v->feat_hi);
    return 0;
}

void virtio_pci_features(VirtioPci *v, UINT32 *lo, UINT32 *hi) {
     
    UINT32 l, h;
    virtio_cc_w32(v, VIRTIO_CC_DRV_FEAT_SELECT, 0);
    l = virtio_cc_r32(v, VIRTIO_CC_DRV_FEAT);
    virtio_cc_w32(v, VIRTIO_CC_DRV_FEAT_SELECT, 1);
    h = virtio_cc_r32(v, VIRTIO_CC_DRV_FEAT);
    if (lo) *lo = l;
    if (hi) *hi = h;
}

/* ---- queues ---- */

int virtio_queue_setup(VirtioPci *v, int idx, UINT16 size,
                       UINT64 desc, UINT64 driver, UINT64 device) {
     
    virtio_cc_w16(v, VIRTIO_CC_QUEUE_SELECT, (UINT16)idx);
    virtio_cc_w16(v, VIRTIO_CC_QUEUE_SIZE, size);

     
    virtio_cc_w64(v, VIRTIO_CC_QUEUE_DESC,   desc);
    virtio_cc_w64(v, VIRTIO_CC_QUEUE_DRIVER, driver);
    virtio_cc_w64(v, VIRTIO_CC_QUEUE_DEVICE, device);

    virtio_cc_w16(v, VIRTIO_CC_QUEUE_MSIX_VEC, 0xFFFF);  /* VIRTIO_MSI_NO_VECTOR */
    virtio_cc_w16(v, VIRTIO_CC_QUEUE_ENABLE, 1);
    return 0;
}

void virtio_notify(VirtioPci *v, int idx) {
    extern void kernel_stall(UINTN ms);
    if (!v->have_notify) return;

    virtio_cc_w16(v, VIRTIO_CC_QUEUE_SELECT, (UINT16)idx);
    UINT16 noff = virtio_cc_r16(v, VIRTIO_CC_QUEUE_NOTIFY_OFF);

    if (v->notify.mult == 0) {
         
        fbcon_dbg("virtio: pio notify not supported\n");
        return;
    }

     
    UINT32 addr = v->notify_base + noff * v->notify.mult;
    volatile UINT16 *p = (volatile UINT16 *)(UINTN)addr;
    *p = (UINT16)idx;
    (void)kernel_stall;
}