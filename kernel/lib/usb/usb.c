#include "usb.h"
#include "../pci/pci.h"
#include "../console/fbcon.h"
#include "../../hw/port.h"

extern UINT64 pmem_alloc_frame(void);

 

#define USB_CLASS_HID  0x03
#define USB_SUB_BOOT   0x01
#define USB_PROTO_KBD  0x01
#define USB_PROTO_MOUSE 0x02

typedef volatile UINT32 vu32;
typedef volatile UINT16 vu16;
typedef volatile UINT8  vu8;

typedef struct __attribute__((packed, aligned(32))) {
    UINT32 next;      /* QH horizontal link pointer */
    UINT32 epchar;
    UINT32 epcap;
    UINT32 cur_qtd;
    /* overlay */
    UINT32 next_qtd;
    UINT32 alt_next_qtd;
    UINT32 token;
    UINT32 buf[5];
} EhciQh;

typedef struct __attribute__((packed, aligned(32))) {
    UINT32 next;
    UINT32 alt_next;
    UINT32 token;
    UINT32 buf[5];
} EhciQtd;

typedef struct __attribute__((packed)) {
    UINT8 bmRequestType, bRequest;
    UINT16 wValue, wIndex, wLength;
} UsbSetup;

typedef struct __attribute__((packed)) {
    UINT8 bLength, bDescriptorType;
    UINT16 bcdUSB;
    UINT8 bDeviceClass, bDeviceSubClass, bDeviceProtocol;
    UINT8 bMaxPacketSize0;
    UINT16 idVendor, idProduct, bcdDevice;
    UINT8 iManufacturer, iProduct, iSerialNumber;
    UINT8 bNumConfigurations;
} UsbDevDesc;

typedef struct __attribute__((packed)) {
    UINT8 bLength, bDescriptorType;
    UINT16 wTotalLength;
    UINT8 bNumInterfaces, bConfigurationValue, iConfiguration;
    UINT8 bmAttributes, bMaxPower;
} UsbCfgDesc;

typedef struct __attribute__((packed)) {
    UINT8 bLength, bDescriptorType;
    UINT8 bInterfaceNumber, bAlternateSetting;
    UINT8 bNumEndpoints, bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol;
    UINT8 iInterface;
} UsbIfDesc;

typedef struct __attribute__((packed)) {
    UINT8 bLength, bDescriptorType;
    UINT8 bEndpointAddress, bmAttributes;
    UINT16 wMaxPacketSize;
    UINT8 bInterval;
} UsbEpDesc;

typedef struct {
    int present;
    int addr;
    int proto; /* 1=kbd,2=mouse */
    int ep;
    int maxpkt;
    int toggle;
    EhciQh *qh;
    EhciQtd *qtd;
    UINT8 *buf;
    UINT8 last[8];
    int has_last;
} UsbHidDev;

static vu32 *g_op = 0;  
static int g_ehci_found = 0;
static UsbHidDev g_hid[4];
static int g_hid_n = 0;
static int g_usb_ready = 0;

 
static const UINT8 hid_to_set1[128] = {
    [0x04]='a'-'a'+0x1E,[0x05]='b'-'a'+0x30,[0x06]='c'-'a'+0x2E,[0x07]='d'-'a'+0x20,
    [0x08]='e'-'a'+0x12,[0x09]='f'-'a'+0x21,[0x0A]='g'-'a'+0x22,[0x0B]='h'-'a'+0x23,
    [0x0C]='i'-'a'+0x17,[0x0D]='j'-'a'+0x24,[0x0E]='k'-'a'+0x25,[0x0F]='l'-'a'+0x26,
    [0x10]='m'-'a'+0x32,[0x11]='n'-'a'+0x31,[0x12]='o'-'a'+0x18,[0x13]='p'-'a'+0x19,
    [0x14]='q'-'a'+0x10,[0x15]='r'-'a'+0x13,[0x16]='s'-'a'+0x1F,[0x17]='t'-'a'+0x14,
    [0x18]='u'-'a'+0x16,[0x19]='v'-'a'+0x2F,[0x1A]='w'-'a'+0x11,[0x1B]='x'-'a'+0x2D,
    [0x1C]='y'-'a'+0x15,[0x1D]='z'-'a'+0x2C,
    [0x1E]=0x02,[0x1F]=0x03,[0x20]=0x04,[0x21]=0x05,[0x22]=0x06,[0x23]=0x07,[0x24]=0x08,[0x25]=0x09,[0x26]=0x0A,[0x27]=0x0B,
    [0x28]=0x1C,[0x29]=0x01,[0x2A]=0x0E,[0x2B]=0x0F,[0x2C]=0x39,
    [0x2D]=0x0C,[0x2E]=0x0D,[0x2F]=0x1A,[0x30]=0x1B,[0x31]=0x2B,
    [0x33]=0x27,[0x34]=0x28,[0x35]=0x29,[0x36]=0x33,[0x37]=0x34,[0x38]=0x35,
    [0x4F]=0x4D,[0x50]=0x4B,[0x51]=0x50,[0x52]=0x48,  
};

static void delay_loops(int n) { for (volatile int i = 0; i < n * 10000; i++) __asm__ __volatile__("pause"); }

static void *dma_alloc_4k(void) {
    UINT64 p = pmem_alloc_frame();
    if (!p) return 0;
    for (int i = 0; i < 4096; i++) ((UINT8 *)(UINTN)p)[i] = 0;
    return (void *)(UINTN)p;
}

static inline UINT32 phys32(void *p) { return (UINT32)(UINTN)p; }

static void ehci_write_usbcmd(UINT32 v) { g_op[0] = v; }
static UINT32 ehci_read_usbcmd(void) { return g_op[0]; }
static UINT32 ehci_read_usbsts(void) { return g_op[1]; }
static void ehci_write_usbsts(UINT32 v) { g_op[1] = v; }

static void qtd_fill(EhciQtd *q, UINT32 pid, void *buf, int len, int toggle) {
    q->next = 1; q->alt_next = 1;
    q->token = (UINT32)((len & 0x7FFF) << 16) | ((toggle & 1) << 31) | (3u << 10) | ((pid & 3) << 8) | (1u << 7); /* active */
    UINT32 pa = phys32(buf);
    q->buf[0] = pa;
    for (int i = 1; i < 5; i++) { pa = (pa & ~0xFFFu) + 0x1000; q->buf[i] = pa; }
}

static void qh_init(EhciQh *qh, int addr, int ep, int maxpkt, int speed, EhciQtd *overlay) {
    qh->next = phys32(qh) | 2; /* circular, QH type */
    qh->epchar = (UINT32)(maxpkt << 16) | (1u << 14) | ((speed & 3) << 12) | ((ep & 0xF) << 8) | (addr & 0x7F);
    qh->epcap = (1u << 30);
    qh->cur_qtd = 0;
    qh->next_qtd = phys32(overlay);
    qh->alt_next_qtd = 1;
    qh->token = 0;
    for (int i = 0; i < 5; i++) qh->buf[i] = 0;
}

static int ehci_run_qh(EhciQh *qh) {
     
    for (int i = 0; i < 2000000; i++) {
        if (!(qh->token & (1u << 7))) return (qh->token & 0x7C) ? -1 : 0;
    }
    return -2;
}

static int ehci_ctrl_xfer(int addr, int maxpkt, int speed, UsbSetup *s, void *data, int len, int in) {
    EhciQh *qh = (EhciQh *)dma_alloc_4k();
    EhciQtd *qtds = (EhciQtd *)dma_alloc_4k();
    UsbSetup *sdma = (UsbSetup *)dma_alloc_4k();
    UINT8 *ddma = (UINT8 *)dma_alloc_4k();
    if (!qh || !qtds || !sdma || !ddma) return -1;
    *sdma = *s;
    if (!in && data && len > 0) for (int i = 0; i < len; i++) ddma[i] = ((UINT8 *)data)[i];

    qtd_fill(&qtds[0], 2 /*SETUP*/, sdma, 8, 0);
    int n = 1;
    int remaining = len;
    int off = 0;
    int toggle = 1;
    while (remaining > 0) {
        int chunk = remaining > maxpkt ? maxpkt : remaining;
        qtd_fill(&qtds[n], in ? 1 : 0, ddma + off, chunk, toggle);
        qtds[n-1].next = phys32(&qtds[n]);
        toggle ^= 1; off += chunk; remaining -= chunk; n++;
    }
    qtd_fill(&qtds[n], in ? 0 : 1 /*status opposite*/, 0, 0, 1);
    qtds[n-1].next = phys32(&qtds[n]);

    qh_init(qh, addr, 0, maxpkt, speed, &qtds[0]);
     
    EhciQh *head = (EhciQh *)(UINTN)(g_op[6] & ~0x1Fu); /* ASYNCLISTADDR */
    qh->next = head->next;
    head->next = phys32(qh) | 2;
    int rc = ehci_run_qh(qh);
    /* remove */
    head->next = qh->next;
    if (rc == 0 && in && data && len > 0) for (int i = 0; i < len; i++) ((UINT8 *)data)[i] = ddma[i];
    return rc;
}

static int g_next_usb_addr = 1;
static int usb_set_address(int speed) {
    int addr = g_next_usb_addr;
    if (addr > 127) return -1;
    UsbSetup s = {0x00, 5, (UINT16)addr, 0, 0}; /* SET_ADDRESS */
    if (ehci_ctrl_xfer(0, 64, speed, &s, 0, 0, 0) != 0) return -1;
    g_next_usb_addr++;
    delay_loops(2);
    return addr;
}

static int parse_hid_config(UINT8 *cfg, int len, UsbHidDev *out) {
    int off = 0; int if_proto = 0; int in_ep = 0, in_max = 8;
    while (off + 2 <= len) {
        UINT8 l = cfg[off]; UINT8 t = cfg[off+1];
        if (l < 2) break;
        if (t == 4 && l >= sizeof(UsbIfDesc)) {
            UsbIfDesc *id = (UsbIfDesc *)(cfg+off);
            if (id->bInterfaceClass == USB_CLASS_HID && id->bInterfaceSubClass == USB_SUB_BOOT)
                if_proto = id->bInterfaceProtocol;
        }
        if (t == 5 && l >= sizeof(UsbEpDesc) && if_proto) {
            UsbEpDesc *ed = (UsbEpDesc *)(cfg+off);
            if ((ed->bmAttributes & 3) == 3 && (ed->bEndpointAddress & 0x80)) {
                in_ep = ed->bEndpointAddress & 0x0F;
                in_max = ed->wMaxPacketSize & 0x7FF;
                out->proto = if_proto; out->ep = in_ep; out->maxpkt = in_max;
                return 0;
            }
        }
        off += l;
    }
    return -1;
}

static void usb_kbd_enqueue_set1(UINT8 code, int release);
static void usb_kbd_set_modifier(UINT8 mask, UINT8 bit, UINT8 make, UINT8 brk);

static void hid_handle_kbd(UsbHidDev *d, UINT8 *rep) {
     
    UINT8 mod = rep[0];
    static UINT8 last_mod = 0;
    UINT8 changed = mod ^ last_mod;
    if (changed & 0x01) usb_kbd_set_modifier(mod, 0x01, 0x1D, 0x9D); /* LCtrl */
    if (changed & 0x02) usb_kbd_set_modifier(mod, 0x02, 0x2A, 0xAA); /* LShift */
    if (changed & 0x04) usb_kbd_set_modifier(mod, 0x04, 0x38, 0xB8); /* LAlt */
    if (changed & 0x10) usb_kbd_set_modifier(mod, 0x10, 0x1D, 0x9D); /* RCtrl - map to ctrl */
    if (changed & 0x20) usb_kbd_set_modifier(mod, 0x20, 0x36, 0xB6); /* RShift */
    if (changed & 0x40) usb_kbd_set_modifier(mod, 0x40, 0x38, 0xB8); /* RAlt */
    last_mod = mod;

    /* releases */
    for (int i = 2; i < 8; i++) {
        UINT8 k = d->last[i];
        if (!k) continue;
        int still = 0;
        for (int j = 2; j < 8; j++) if (rep[j] == k) still = 1;
        if (!still) {
            UINT8 s1 = k < 128 ? hid_to_set1[k] : 0;
            if (k >= 0x4F && k <= 0x52) { usb_kbd_enqueue_set1(0xE0,0); usb_kbd_enqueue_set1(s1,1); }
            else if (s1) usb_kbd_enqueue_set1(s1, 1);
        }
    }
    /* presses */
    for (int j = 2; j < 8; j++) {
        UINT8 k = rep[j];
        if (!k || k >= 128) continue;
        int was = 0;
        for (int i = 2; i < 8; i++) if (d->last[i] == k) was = 1;
        if (was) continue;
        UINT8 s1 = hid_to_set1[k];
        if (k >= 0x4F && k <= 0x52) { usb_kbd_enqueue_set1(0xE0,0); usb_kbd_enqueue_set1(s1,0); }
        else if (s1) usb_kbd_enqueue_set1(s1, 0);
    }
    for (int i = 0; i < 8; i++) d->last[i] = rep[i];
    d->has_last = 1;
}

static int g_usb_mouse_dx, g_usb_mouse_dy, g_usb_mouse_btn, g_usb_mouse_pending;
static void hid_handle_mouse(UINT8 *rep) {
    g_usb_mouse_btn = rep[0] & 7;
    int dx = (signed char)rep[1];
    int dy = (signed char)rep[2];
    g_usb_mouse_dx += dx;
    g_usb_mouse_dy += dy;
    g_usb_mouse_pending = 1;
}

 
#define USB_KBD_RING 64
static UINT8 g_usb_kbd_ring[USB_KBD_RING];
static int g_usb_kbd_r = 0, g_usb_kbd_w = 0;
static void usb_kbd_enqueue_set1(UINT8 code, int release) {
    UINT8 b = release ? (code | 0x80) : code;
    if (code == 0xE0) b = 0xE0; /* prefix not released */
    int n = (g_usb_kbd_w + 1) % USB_KBD_RING;
    if (n == g_usb_kbd_r) return;
    g_usb_kbd_ring[g_usb_kbd_w] = b;
    g_usb_kbd_w = n;
}
static void usb_kbd_set_modifier(UINT8 mask, UINT8 bit, UINT8 make, UINT8 brk) {
    usb_kbd_enqueue_set1((mask & bit) ? make : brk, (mask & bit) ? 0 : 1);
}

int usb_kbd_poll(void) {
     
    for (int i = 0; i < g_hid_n; i++) {
        UsbHidDev *d = &g_hid[i];
        if (!d->present || d->proto != USB_PROTO_KBD) continue;
        /* poll qh overlay */
        if (d->qh->token & (1u << 7)) continue; /* still active */
        if (!(d->qh->token & 0x7C)) {
            UINT8 rep[8]; for (int k=0;k<8;k++) rep[k]=d->buf[k];
            hid_handle_kbd(d, rep);
        }
        /* rearm */
        qtd_fill(d->qtd, 1 /*IN*/, d->buf, 8, d->toggle);
        d->toggle ^= 1;
        d->qh->next_qtd = phys32(d->qtd);
        d->qh->alt_next_qtd = 1;
        d->qh->token = 0;
    }
    if (g_usb_kbd_r == g_usb_kbd_w) return -1;
    UINT8 b = g_usb_kbd_ring[g_usb_kbd_r];
    g_usb_kbd_r = (g_usb_kbd_r + 1) % USB_KBD_RING;
    return b;
}

int usb_mouse_poll(int *dx, int *dy, int *btn) {
    for (int i = 0; i < g_hid_n; i++) {
        UsbHidDev *d = &g_hid[i];
        if (!d->present || d->proto != USB_PROTO_MOUSE) continue;
        if (d->qh->token & (1u << 7)) continue;
        if (!(d->qh->token & 0x7C)) {
            hid_handle_mouse(d->buf);
        }
        qtd_fill(d->qtd, 1, d->buf, d->maxpkt < 8 ? d->maxpkt : 8, d->toggle);
        d->toggle ^= 1;
        d->qh->next_qtd = phys32(d->qtd);
        d->qh->alt_next_qtd = 1;
        d->qh->token = 0;
    }
    if (!g_usb_mouse_pending) return 0;
    *dx = g_usb_mouse_dx; *dy = g_usb_mouse_dy; *btn = g_usb_mouse_btn;
    g_usb_mouse_dx = g_usb_mouse_dy = 0; g_usb_mouse_pending = 0;
    return 1;
}

static int ehci_init_controller(PciDev *d) {
    /* enable bus master + mmio */
    UINT32 cmdsts = pci_cfg_read32(d->bus, d->dev, d->fn, 0x04);
    cmdsts |= 0x0006;
    pci_cfg_write32(d->bus, d->dev, d->fn, 0x04, cmdsts);

    UINT64 bar0 = d->bar_addr[0] & ~0xFULL;
    if (!bar0) return -1;
    vu32 *cap = (vu32 *)(UINTN)bar0;
    UINT32 caplen = cap[0] & 0xFF;
    g_op = (vu32 *)(UINTN)(bar0 + caplen);

     
    UINT32 hcc = cap[2];
    UINT8 eecp = (hcc >> 8) & 0xFF;
    if (eecp >= 0x40) {
        UINT32 legsup = pci_cfg_read32(d->bus, d->dev, d->fn, eecp);
        if (legsup & (1u<<16)) {
            pci_cfg_write32(d->bus, d->dev, d->fn, eecp, legsup | (1u<<24));
            for (int i=0;i<1000000;i++) {
                legsup = pci_cfg_read32(d->bus, d->dev, d->fn, eecp);
                if (!(legsup & (1u<<16))) break;
            }
        }
    }

    /* halt */
    ehci_write_usbcmd(ehci_read_usbcmd() & ~1u);
    for (int i=0;i<1000000;i++) if (ehci_read_usbsts() & (1u<<12)) break;
    /* reset */
    ehci_write_usbcmd(ehci_read_usbcmd() | (1u<<1));
    for (int i=0;i<1000000;i++) if (!(ehci_read_usbcmd() & (1u<<1))) break;

    /* async list head */
    EhciQh *head = (EhciQh *)dma_alloc_4k();
    if (!head) return -1;
    head->next = phys32(head) | 2;
    head->epchar = (1u<<15); /* H bit */
    head->epcap = 0;
    head->cur_qtd = 0;
    head->next_qtd = 1; head->alt_next_qtd = 1; head->token = 0;
    g_op[6] = phys32(head); /* ASYNCLISTADDR */

    g_op[2] = 0x3F; /* USBINTR off for polling */
    g_op[5] = 0; /* CTRLDSSEGMENT */
    g_op[4] = 0; /* PERIODICLISTBASE - not used */
    g_op[16] = 1;  
    ehci_write_usbcmd((1u<<0) | (1u<<5)); /* run, async schedule enable */
    for (int i=0;i<1000000;i++) if (ehci_read_usbsts() & (1u<<15)) break; /* async status */
    delay_loops(10);
    return 0;
}

static void ehci_try_port(int port, int speed) {
    (void)speed;
    vu32 *portsc = &g_op[17 + port];
    UINT32 v = *portsc;
    if (!(v & 1)) return; /* no connect */
    /* reset port */
    *portsc = (v & ~((1u<<2)|(1u<<3))) | (1u<<8); /* port reset */
    delay_loops(50);
    v = *portsc;
    *portsc = v & ~(1u<<8);
    delay_loops(10);
    v = *portsc;
    if (!(v & 1)) return;
    int spd = (v >> 26) & 3; /* 0=full,1=low,2=high */
    if (spd != 2) { fbcon_puts("usb: non-high-speed device, skipping (minimal)\n"); return; }

    int addr = usb_set_address(2);
    if (addr < 0) { fbcon_puts("usb: SET_ADDRESS failed\n"); return; }

    UsbDevDesc dd;
    UsbSetup gs = {0x80, 6, (1<<8), 0, 18};
    if (ehci_ctrl_xfer(addr, 64, 2, &gs, &dd, 18, 1) != 0) return;

    UINT8 cfgbuf[256];
    UsbSetup gc = {0x80, 6, (2<<8), 0, sizeof(cfgbuf)};
    if (ehci_ctrl_xfer(addr, dd.bMaxPacketSize0 ? dd.bMaxPacketSize0 : 64, 2, &gc, cfgbuf, 9, 1) != 0) return;
    UsbCfgDesc *cd = (UsbCfgDesc *)cfgbuf;
    UINT16 total = cd->wTotalLength; if (total > sizeof(cfgbuf)) total = sizeof(cfgbuf);
    gc.wLength = total;
    if (ehci_ctrl_xfer(addr, dd.bMaxPacketSize0 ? dd.bMaxPacketSize0 : 64, 2, &gc, cfgbuf, total, 1) != 0) return;

    UsbHidDev hd = {0};
    if (parse_hid_config(cfgbuf, total, &hd) != 0) return;
    /* SET_CONFIGURATION */
    UsbSetup scfg = {0x00, 9, cd->bConfigurationValue, 0, 0};
    if (ehci_ctrl_xfer(addr, dd.bMaxPacketSize0 ? dd.bMaxPacketSize0 : 64, 2, &scfg, 0, 0, 0) != 0) return;
    /* SET_PROTOCOL boot */
    UsbSetup sp = {0x21, 0x0B, 0, 0, 0};
    (void)ehci_ctrl_xfer(addr, dd.bMaxPacketSize0 ? dd.bMaxPacketSize0 : 64, 2, &sp, 0, 0, 0);

    if (g_hid_n >= 4) return;
    UsbHidDev *dev = &g_hid[g_hid_n++];
    *dev = hd;
    dev->present = 1; dev->addr = addr;
    dev->qh = (EhciQh *)dma_alloc_4k();
    dev->qtd = (EhciQtd *)dma_alloc_4k();
    dev->buf = (UINT8 *)dma_alloc_4k();
    if (!dev->qh || !dev->qtd || !dev->buf) { dev->present = 0; return; }
    qtd_fill(dev->qtd, 1, dev->buf, dev->maxpkt < 8 ? dev->maxpkt : 8, 0);
    dev->toggle = 1;
    qh_init(dev->qh, addr, dev->ep, dev->maxpkt, 2, dev->qtd);
    EhciQh *head = (EhciQh *)(UINTN)(g_op[6] & ~0x1Fu);
    dev->qh->next = head->next;
    head->next = phys32(dev->qh) | 2;
    fbcon_puts("usb: HID "); fbcon_puts(dev->proto == 1 ? "keyboard" : "mouse"); fbcon_puts(" ready\n");
    g_usb_ready = 1;
}

int usb_ready(void) { return g_usb_ready; }

void usb_init(void) {
    g_usb_ready = 0; g_hid_n = 0; g_ehci_found = 0; g_op = 0;
    static PciDev devs[PCI_MAX_DEVS];
    int n = pci_scan(devs, PCI_MAX_DEVS);
    for (int i = 0; i < n; i++) {
        PciDev *d = &devs[i];
        if (d->class_base == 0x0C && d->class_sub == 0x03) {
            const char *nm = d->class_prog == 0x20 ? "EHCI" : d->class_prog == 0x30 ? "xHCI" : d->class_prog == 0x00 ? "UHCI" : "OHCI";
            fbcon_puts("usb: "); fbcon_puts(nm); fbcon_puts(" controller found\n");
            if (d->class_prog == 0x20 && !g_ehci_found) {
                g_ehci_found = 1;
                if (ehci_init_controller(d) == 0) {
                    UINT32 nports = ((vu32 *)(UINTN)(d->bar_addr[0] & ~0xFULL))[1] & 0xF; /* HCSPARAMS.N_PORTS */
                    for (UINT32 p = 0; p < nports && p < 8; p++) ehci_try_port((int)p, 2);
                } else {
                    fbcon_puts("usb: EHCI init failed\n");
                }
            }
        }
    }
    if (!g_ehci_found) fbcon_puts("usb: no EHCI controller found\n");
    if (!g_usb_ready) fbcon_puts("usb: no USB HID ready; use PS/2/firmware emulation\n");
}

int usb_hcd_init(void) { usb_init(); return g_usb_ready ? 0 : -1; }
