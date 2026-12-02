 
#include "hda.h"
#include "port.h"
#include "../lib/console/fbcon.h"
#include "../mem/paging.h"

#define PCI_ADDR 0xCF8
#define PCI_DATA 0xCFC

#define HDA_REG_GCTL   0x08
#define HDA_REG_RICW   0x04
#define HDA_REG_COD    0x08
#define HDA_REG_CIR    0x0C

 
#define VERB_LIST_CODEC      0xF000    
#define VERB_RESET           0x01FF   /* codec self-test */
#define VERB_CONFIGURE       0x0702   /* 0 = power off, 1 = power on */
#define VERB_POWER_STATE_D0  0x0782   /* D0 state */

static volatile UINT32 *g_mm;        /* BAR0 */
static UINT32 g_io;                  /* BAR1, unused for now */
static int g_ready;
static UINT32 g_out_base;             
static UINT64 g_bdl_phys;
static UINT32 g_buf_phys;
static int g_playing;

static void dbg(const char *tag, UINT32 v) {
    static const char *H = "0123456789abcdef";
    char b[9];
    for (int i = 0; i < 8; i++) b[7 - i] = H[(v >> (i * 4)) & 0xF];
    b[8] = 0;
    fbcon_puts("hda: "); fbcon_puts(tag); fbcon_puts(b); fbcon_puts("\n");
}

static UINT32 pci_read(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off) {
    UINT32 a = 0x80000000u | (UINT32)bus << 16 | (UINT32)dev << 11 |
               (UINT32)fn << 8 | (off & 0xFC);
    outl(PCI_ADDR, a);
    return inl(PCI_DATA);
}

static void pci_write(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 off, UINT32 v) {
    UINT32 a = 0x80000000u | (UINT32)bus << 16 | (UINT32)dev << 11 |
               (UINT32)fn << 8 | (off & 0xFC);
    outl(PCI_ADDR, a);
    outl(PCI_DATA, v);
}

 
#define ICW 0x60
#define IRR 0x64
#define ICS 0x68

static volatile void *memb(UINT16 off) { return (volatile void *)((UINTN)g_mm + (UINTN)off); }
static void mm_w32(UINT16 r, UINT32 v) { *(volatile UINT32 *)memb(r) = v; }
static UINT32 mm_r32(UINT16 r) { return *(volatile UINT32 *)memb(r); }

 
static int verb(UINT8 cad, UINT8 nid, UINT16 id, UINT32 payload, UINT32 *out) {
    if (!g_mm) return -1;
    UINT32 sd = (id >= 0x700) ? (((UINT32)id << 8) | (payload & 0xFF))
                               : (((UINT32)id << 12) | (payload & 0xFFFF));
    UINT32 word = ((UINT32)cad << 28) | ((UINT32)nid << 20) | sd;

     
    mm_w32(ICW, word);
    mm_w32(ICS, 0x0001);                    /* bit0 BUSY = launch */
    for (int spins = 400000; spins > 0; spins--) {
        if (mm_r32(ICS) & 0x0002) {         /* bit1 VALID */
            if (out) *out = mm_r32(IRR);
            return 0;
        }
        io_wait();
    }
    return -1;
}

int hda_init(void) {
    if (g_ready) return 1;

    for (UINT8 dev = 0; dev < 32; dev++) {
         
        UINT32 cls = pci_read(0, dev, 0, 0x09);
        if (((cls >> 24) & 0xFF) != 0x04) continue;    /* multimedia */
        if (((cls >> 16) & 0xFF) != 0x03) continue;    /* audio device */

         
        UINT32 bar0 = pci_read(0, dev, 0, 0x10);
        if (bar0 & 1) continue;                     /* BAR0 must be memory */
        if (bar0 == 0) { fbcon_puts("hda: BAR0 unassigned\n"); continue; }

        UINT32 cmd = pci_read(0, dev, 0, 0x04);
         
        pci_write(0, dev, 0, 0x04, cmd | 0x06);

        g_mm = (volatile UINT32 *)(UINTN)(bar0 & 0xFFFFFFF0u);
        g_io = 0;
        dbg("mmio=", (UINT32)(UINTN)g_mm);
        dbg("io=", g_io);

         
        mm_w32(HDA_REG_GCTL, 0);
        for (int i = 0; i < 10000; i++) io_wait();
        mm_w32(HDA_REG_GCTL, 1); /* CRST */
        for (int i = 0; i < 10000; i++) {
            if (mm_r32(HDA_REG_GCTL) & 1) break;
            io_wait();
        }
        dbg("gctl=", mm_r32(HDA_REG_GCTL));
         
        UINT32 r = 0;
        struct { const char *what; UINT8 nid; UINT16 id; UINT32 pay; UINT32 want; } t[] = {
            { "vendor ", 0, 0xF00, 0x00, 0x1AF40012 },
            { "nodecnt", 0, 0xF00, 0x04, 0x00010001 },
            { "daccaps", 2, 0xF00, 0x09, 0x0000001D },
        };
        int bad = 0;
        for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
            int rc = verb(0, t[i].nid, t[i].id, t[i].pay, &r);
            dbg(t[i].what, rc ? 0xFFFFFFFFu : r);
            if (rc || r != t[i].want) {
                fbcon_puts("hda: codec sanity check FAILED (verb path wrong)\n");
                bad = 1;
            }
        }
         
        verb(0, 2, 0x706, 0x00, &r);
        verb(0, 2, 0x200, 0x11, &r);         /* 48kHz / 16-bit / stereo */
        UINT32 fmt = 0;
        if (verb(0, 2, 0xA00, 0x00, &fmt) == 0) {
            dbg("format ", fmt);
            if (fmt != 0x11) fbcon_puts("hda: format readback mismatch\n");
            else fbcon_puts("hda: codec verified, format round-trip ok\n");
        }

        if (bad) {
             
            fbcon_puts("hda: no codec responded, audio unavailable\n");
            g_ready = 0;
            return 0;
        }

        g_ready = 1;
        return 1;
    }
    return 0;
}

int hda_ready(void) { return g_ready; }

static void codec_setup_48k(void) {
    UINT32 r = 0;
    /* Power up AFG/DAC/pin */
    verb(0, 1, 0x705, 0x00, &r); /* AFG D0 */
    verb(0, 2, 0x705, 0x00, &r); /* DAC D0 */
    verb(0, 3, 0x705, 0x00, &r); /* Pin D0 */
    /* Stream 1, channel 0 on DAC */
    verb(0, 2, 0x706, 0x10, &r);
    /* 48kHz, 16-bit, 2ch */
    verb(0, 2, 0x200, 0x0011, &r);
    /* Pin out enable + HP enable */
    verb(0, 3, 0x707, 0x40, &r);
     
    verb(0, 2, 0x300, 0xB07F, &r); /* DAC out amp */
    verb(0, 3, 0x300, 0xB07F, &r); /* Pin out amp */
    /* EAPD/BTL on pin */
    verb(0, 3, 0x70C, 0x02, &r);
}

static int ensure_stream(void) {
    if (g_out_base) return 0;
    UINT32 gcap = mm_r32(0x00);
    UINT32 iss = (gcap >> 8) & 0x0F;
    UINT32 oss = (gcap >> 12) & 0x0F;
    if (oss == 0) { fbcon_puts("hda: no output stream\n"); return -1; }
    g_out_base = 0x80 + iss * 0x20; /* output stream 0 */
    dbg("oss=", oss);
    dbg("out=", g_out_base);
     
    g_bdl_phys = pmem_alloc_frame();
    if (!g_bdl_phys) return -1;
    g_buf_phys = 0;
    UINT64 first = pmem_alloc_frame();
    if (!first) return -1;
    g_buf_phys = (UINT32)first;
    for (int i = 1; i < 32; i++) {
        UINT64 p = pmem_alloc_frame();
        if (!p) break; /* use what we got */
    }
    /* zero BDL */
    volatile UINT32 *bdl = (volatile UINT32 *)(UINTN)g_bdl_phys;
    for (int i = 0; i < 1024; i++) bdl[i] = 0;
    return 0;
}

void hda_stop(void) {
    if (!g_mm || !g_out_base) return;
    /* clear RUN */
    UINT32 ctl = mm_r32(g_out_base + 0x00);
    mm_w32(g_out_base + 0x00, ctl & ~0x02u);
    for (int i = 0; i < 10000; i++) {
        if (!(mm_r32(g_out_base + 0x00) & 0x02)) break;
        io_wait();
    }
    /* SRST */
    mm_w32(g_out_base + 0x00, mm_r32(g_out_base + 0x00) | 0x01u);
    for (int i = 0; i < 10000; i++) {
        if (mm_r32(g_out_base + 0x00) & 0x01) break;
        io_wait();
    }
    mm_w32(g_out_base + 0x00, mm_r32(g_out_base + 0x00) & ~0x01u);
    for (int i = 0; i < 10000; i++) {
        if (!(mm_r32(g_out_base + 0x00) & 0x01)) break;
        io_wait();
    }
    g_playing = 0;
}

int hda_play(const UINT16 *frames, UINT32 count) {
    if (!g_ready || !g_mm) return -1;
    if (ensure_stream() < 0) return -1;
    if (!frames || count == 0) return -1;

    /* limit to buffer we allocated (32 frames * 4096 = 131072 bytes = 32768 stereo samples) */
    UINT32 max_samples = (32 * 4096) / 4;
    if (count > max_samples) count = max_samples;
    UINT32 bytes = count * 4;

    hda_stop();
    codec_setup_48k();

    /* copy PCM into DMA buffer */
    volatile UINT16 *dst = (volatile UINT16 *)(UINTN)g_buf_phys;
    for (UINT32 i = 0; i < count * 2; i++) dst[i] = frames[i];

    /* BDL entry 0 */
    volatile UINT32 *bdl = (volatile UINT32 *)(UINTN)g_bdl_phys;
    bdl[0] = g_buf_phys;
    bdl[1] = 0;
    bdl[2] = bytes;
    bdl[3] = 1; /* IOC */

    /* program stream descriptor */
    UINT32 base = g_out_base;
    mm_w32(base + 0x18, (UINT32)g_bdl_phys); /* BDPL */
    mm_w32(base + 0x1C, 0);                  /* BDPU */
    mm_w32(base + 0x08, bytes);              /* CBL */
    mm_w32(base + 0x0C, 0);                  /* LVI (1 entry -> 0) */
     
    *(volatile UINT16 *)((UINTN)g_mm + base + 0x12) = 0x0011;
    /* stream number 1, RUN */
    UINT32 ctl = mm_r32(base + 0x00);
    ctl &= ~0x001F0000u; /* clear stream number */
    ctl |= (1u << 20);   /* stream 1 */
    ctl |= 0x1C;         /* IOCE + FEIE + DEIE */
    mm_w32(base + 0x00, ctl);
    mm_w32(base + 0x00, mm_r32(base + 0x00) | 0x02u); /* RUN */
    g_playing = 1;
     
    for (UINT32 spin = 0; spin < 2000000u; spin++) {
        UINT32 lpib = mm_r32(base + 0x04);
        UINT32 sts = mm_r32(base + 0x00) & 0xFF000000u;
        if (lpib >= bytes || (sts & 0x04000000u)) break; /* BCIS */
        io_wait();
    }
    hda_stop();
    return 0;
}

void hda_volume(int pct) {
    if (pct < 0) pct = 0; if (pct > 100) pct = 100;
    UINT32 gain = (UINT32)((pct * 0x7F) / 100);
    UINT32 payload = 0xB000 | (1u<<13) | (1u<<12) | (gain & 0x7F);
    UINT32 r;
    verb(0, 2, 0x300, payload, &r);
    verb(0, 3, 0x300, payload, &r);
}

int hda_tone(UINT32 freq, UINT32 ms, int shape) {
    if (!g_ready) return -1;
    if (freq < 20) freq = 20; if (freq > 20000) freq = 20000;
    if (ms > 1200) ms = 1200;
    UINT32 count = (48000u * ms) / 1000u;
    UINT32 max_samples = (32 * 4096) / 4;
    if (count > max_samples) count = max_samples;

    static UINT16 buf[4096];  
     
    if (count <= 2048) {
        for (UINT32 i = 0; i < count; i++) {
            int s = 0;
            UINT32 phase = (i * freq) % 48000u;
            if (shape == 1) { /* square */
                s = (phase < 24000u) ? 12000 : -12000;
            } else if (shape == 2) { /* tri */
                UINT32 t = (i * freq * 2) % 48000u;
                s = (int)((t < 24000u ? t : 48000u - t) * 24000 / 24000u) - 12000;
            } else { /* sine approx via parabola */
                UINT32 t = (i * freq * 4) % 48000u;
                int q = (int)(t % 12000u);
                int v = 12000 - (q * q) / 12000;
                if (t >= 24000u) v = -v;
                s = v;
            }
            buf[i*2] = (UINT16)(INT16)s;
            buf[i*2+1] = (UINT16)(INT16)s;
        }
        return hda_play(buf, count);
    }

     
    UINT32 played = 0;
    while (played < count) {
        UINT32 chunk = count - played;
        if (chunk > 2048) chunk = 2048;
        for (UINT32 i = 0; i < chunk; i++) {
            UINT32 idx = played + i;
            int s = 0;
            UINT32 phase = (idx * freq) % 48000u;
            if (shape == 1) s = (phase < 24000u) ? 12000 : -12000;
            else if (shape == 2) { UINT32 t = (idx * freq * 2) % 48000u; s = (int)((t < 24000u ? t : 48000u - t)) - 12000; }
            else { UINT32 t = (idx * freq * 4) % 48000u; int q = (int)(t % 12000u); int v = 12000 - (q*q)/12000; if (t >= 24000u) v = -v; s = v; }
            buf[i*2] = (UINT16)(INT16)s; buf[i*2+1] = (UINT16)(INT16)s;
        }
        hda_play(buf, chunk);
        /* wait roughly chunk duration */
        for (volatile UINT32 w = 0; w < chunk * 20u; w++) io_wait();
        played += chunk;
    }
    return 0;
}