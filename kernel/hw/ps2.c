#include "ps2.h"
#include "port.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

#define ST_OUT_FULL 0x01   /* output buffer has data */
#define ST_IN_FULL  0x02   /* input buffer still full */
#define ST_AUX      0x20   /* last byte came from mouse */

/* Wait until input buffer empty */
static void ps2_wait_write(void) {
    for (int i = 0; i < 100000; i++) {
        if (!(inb(PS2_STATUS) & ST_IN_FULL)) return;
        io_wait();
    }
}

 
static int ps2_wait_read(void) {
    for (int i = 0; i < 100000; i++) {
        if (inb(PS2_STATUS) & ST_OUT_FULL) return 1;
        io_wait();
    }
    return 0;
}

static void ps2_write_cmd(UINT8 cmd) {
    ps2_wait_write();
    outb(PS2_CMD, cmd);
}

static void ps2_write_data(UINT8 data) {
    ps2_wait_write();
    outb(PS2_DATA, data);
}

static int ps2_read(void) {
    if (!ps2_wait_read()) return -1;
    return inb(PS2_DATA);
}

 
static void ps2_mouse_write(UINT8 byte) {
    ps2_write_cmd(0xD4);
    ps2_write_data(byte);
    (void)ps2_read();   /* consume ACK (0xFA) */
}

 
static UINT8 g_pkt[4];
static int   g_idx = 0;      /* bytes collected into g_pkt */
static int   g_pktlen = 3;   /* 3 = plain, 4 = IMPS/2 or IMEX */
static int   g_type = 0;     /* as reported by 0xF2: 0, 3 or 4 */
static int   g_wheel = 0;    /* vertical,   positive = down */
static int   g_hwheel = 0;   /* horizontal, positive = right */

int ps2_mouse_type(void) { return g_type; }

int ps2_mouse_wheel_take(int *dy, int *dx) {
    int v = g_wheel, h = g_hwheel;
    g_wheel = g_hwheel = 0;
    if (dy) *dy = v;
    if (dx) *dx = h;
    return (v | h) != 0;
}

 
static void ps2_mouse_negotiate(void) {
    ps2_mouse_write(0xF6);                      /* defaults: also stops reporting */

    ps2_mouse_write(0xF3); ps2_mouse_write(200);
    ps2_mouse_write(0xF3); ps2_mouse_write(100);
    ps2_mouse_write(0xF3); ps2_mouse_write(80);

     
    ps2_write_cmd(0xD4);
    ps2_write_data(0xF2);                       /* AUX_GET_TYPE */
    (void)ps2_read();                           /* ACK */
    int t = ps2_read();                         /* the type */
    if (t < 0 || t > 4) t = 0;

    g_type   = t;
    g_pktlen = t ? 4 : 3;
    g_idx    = 0;

     
    while (inb(PS2_STATUS) & ST_OUT_FULL) inb(PS2_DATA);
}

void ps2_init(void) {
     
    ps2_write_cmd(0xAD);
    ps2_write_cmd(0xA7);

    /* 2. Flush output buffer */
    while (inb(PS2_STATUS) & ST_OUT_FULL) inb(PS2_DATA);

    /* 3. Read config byte */
    ps2_write_cmd(0x20);
    int cfg = ps2_read();
    if (cfg < 0) cfg = 0x00;

     
    cfg |=  0x03;
    cfg |=  0x40;
    cfg &= ~0x20;

    ps2_write_cmd(0x60);
    ps2_write_data((UINT8)cfg);

    /* 4. Enable both ports */
    ps2_write_cmd(0xAE);   /* enable kbd */
    ps2_write_cmd(0xA8);   /* enable aux */

     
    ps2_mouse_negotiate();
}

void ps2_mouse_enable(int on) {
    ps2_mouse_write(on ? 0xF4 : 0xF5);
}

 
 
#define KBD_RING 64
static volatile UINT8 g_kbd_ring[KBD_RING];
static volatile UINT32 g_kbd_head;    /* written by the IRQ */
static volatile UINT32 g_kbd_tail;    /* written by the reader */
static volatile UINT32 g_kbd_dropped;

static void kbd_stamp_now(void);

 
void ps2_kbd_irq(void) {
    for (;;) {
        UINT8 st = inb(PS2_STATUS);
        if (!(st & ST_OUT_FULL)) break;
        UINT8 b = inb(PS2_DATA);
        if (st & ST_AUX) continue;            /* that byte is for the mouse */

        UINT32 next = (g_kbd_head + 1) % KBD_RING;
        if (next == g_kbd_tail) { g_kbd_dropped++; continue; }
        kbd_stamp_now();
        g_kbd_ring[g_kbd_head % KBD_RING] = b;
        g_kbd_head = (g_kbd_head + 1) % KBD_RING;
    }
}

int ps2_kbd_dropped(void) { return (int)g_kbd_dropped; }

 
static volatile UINT64 g_kbd_stamp;

static void kbd_stamp_now(void) {
    UINT32 lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    g_kbd_stamp = ((UINT64)hi << 32) | lo;
}

UINT64 ps2_kbd_stamp(void) { return g_kbd_stamp; }

 
int ps2_kbd_inject(UINT8 scancode) {
    UINT32 next = (g_kbd_head + 1) % KBD_RING;
    if (next == g_kbd_tail) return -1;
    kbd_stamp_now();
    g_kbd_ring[g_kbd_head % KBD_RING] = scancode;
    g_kbd_head = (g_kbd_head + 1) % KBD_RING;
    return 0;
}

int ps2_kbd_poll(void) {
     
    if (g_kbd_tail == g_kbd_head) return -1;
    UINT8 b = g_kbd_ring[g_kbd_tail % KBD_RING];
    g_kbd_tail = (g_kbd_tail + 1) % KBD_RING;
    return (int)b;
}

 
int ps2_mouse_poll(int *dx, int *dy, int *btn) {
    for (int tries = 0; tries < 16; tries++) {
        UINT8 st = inb(PS2_STATUS);
        if (!(st & ST_OUT_FULL)) break;
        if (!(st & ST_AUX)) break;   /* that byte is for the keyboard */

        UINT8 b = inb(PS2_DATA);

         
        if (g_idx == 0 && !(b & 0x08)) continue;

        g_pkt[g_idx++] = b;
        if (g_idx < g_pktlen) continue;

        g_idx = 0;

        UINT8 flags = g_pkt[0];
        int   x     = (int)g_pkt[1];
        int   y     = (int)g_pkt[2];

        if (flags & 0x10) x |= 0xFFFFFF00;   /* sign extend x */
        if (flags & 0x20) y |= 0xFFFFFF00;   /* sign extend y */

         
        if (g_pktlen == 4) {
            int dz = 0, dw = 0;
            if (g_type == 4) {
                 
                if (g_pkt[3] & 0x40) {
                    int v = g_pkt[3] & 0x3F;
                    dw = (v & 0x20) ? v - 0x40 : v;      /* sign extend 6 */
                } else {
                    int v = g_pkt[3] & 0x0F;
                    dz = (v & 0x08) ? v - 0x10 : v;      /* sign extend 4 */
                }
            } else {
                dz = (g_pkt[3] & 0x80) ? (int)g_pkt[3] - 256 : (int)g_pkt[3];
            }
            g_wheel  += dz;
            g_hwheel += dw;
        }

        *dx  = x;
        *dy  = -y;    
         
        *btn = flags & 0x07;
        return 1;
    }
    return 0;
}
