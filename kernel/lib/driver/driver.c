#include "driver.h"
#include "../console/fbcon.h"

 

static DriverSlot g_drv[DRV_MAX];
static int        g_drv_n = 0;

void drv_forget_all(void) {
    for (int i = 0; i < DRV_MAX; i++) {
        g_drv[i].drv     = 0;
        g_drv[i].name[0] = 0;
        g_drv[i].claimed = 0;
        g_drv[i].allowed = 0;
        g_drv[i].state   = DRV_STATE_REGISTERED;
        g_drv[i].priv    = 0;
    }
    g_drv_n = 0;
}

void drv_fill(StrangeDrv *d) {
    if (!d) return;
    d->magic   = DRV_MAGIC;
    d->version = DRV_VERSION;
     
    d->caps    = DRV_POLICY;
    if (!d->name) d->name = "unnamed";
}

int drv_register(StrangeDrv *d) {
    if (!d) return -1;

     
    if (d->magic != DRV_MAGIC) {
        fbcon_dbg("drv: bad magic, not a driver table\n");
        return -2;
    }
    if (d->version != DRV_VERSION) {
        fbcon_dbg("drv: version mismatch, kernel wants 1\n");
        return -3;
    }
    if (g_drv_n >= DRV_MAX) {
        fbcon_dbg("drv: registry full at 16, raise DRV_MAX\n");
        return -4;
    }

    DriverSlot *s = &g_drv[g_drv_n];
    s->drv     = d;
    s->claimed = d->caps;
     
    s->allowed = d->caps & DRV_POLICY;
    s->state   = DRV_STATE_REGISTERED;
    s->priv    = 0;

    for (int i = 0; i < 31 && d->name && d->name[i]; i++) s->name[i] = d->name[i];
    s->name[31] = 0;

     
    if ((s->allowed & DRV_CAP_PROBE) && !d->probe)
        s->allowed &= ~DRV_CAP_PROBE;
    if ((s->allowed & DRV_CAP_START) && !d->start)
        s->allowed &= ~DRV_CAP_START;
    if ((s->allowed & DRV_CAP_STOP)  && !d->stop)
        s->allowed &= ~DRV_CAP_STOP;
    if ((s->allowed & DRV_CAP_IOCTL) && !d->ioctl)
        s->allowed &= ~DRV_CAP_IOCTL;

    fbcon_dbg("drv: registered '");
    fbcon_dbg(s->name);
    fbcon_dbg("' caps=");
    { char b[12]; int n = 0; UINT32 v = s->allowed;
      do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
      while (n--) fbcon_putc(b[n]); }
    fbcon_dbg(" allowed\n");
    return g_drv_n++;
}

 
static DriverSlot *slot_for(int idx, UINT32 cap, const char *what) {
    if (idx < 0 || idx >= g_drv_n) return 0;
    DriverSlot *s = &g_drv[idx];
    if (!(s->allowed & cap)) {
        fbcon_dbg("drv: '");
        fbcon_dbg(s->name);
        fbcon_dbg("' refused ");
        fbcon_dbg(what);
        fbcon_dbg(", capability not granted\n");
        return 0;
    }
    if (!s->drv) return 0;
    return s;
}

int drv_probe(int idx) {
    DriverSlot *s = slot_for(idx, DRV_CAP_PROBE, "probe");
    if (!s || !s->drv->probe) return -1;
    int rc = s->drv->probe();
    s->state = (rc == 0) ? DRV_STATE_PROBED : DRV_STATE_REGISTERED;
    return rc;
}

int drv_start(int idx) {
    DriverSlot *s = slot_for(idx, DRV_CAP_START, "start");
    if (!s || !s->drv->start) return -1;
    int rc = s->drv->start();
    s->state = (rc == 0) ? DRV_STATE_STARTED : s->state;
    return rc;
}

int drv_stop(int idx) {
    DriverSlot *s = slot_for(idx, DRV_CAP_STOP, "stop");
    if (!s || !s->drv->stop) return -1;
    int rc = s->drv->stop();
    s->state = (rc == 0) ? DRV_STATE_STOPPED : s->state;
    return rc;
}

int drv_ioctl(int idx, UINT32 req, void *arg) {
    DriverSlot *s = slot_for(idx, DRV_CAP_IOCTL, "ioctl");
    if (!s || !s->drv->ioctl) return -1;
    return s->drv->ioctl(req, arg);
}

int drv_count(void) { return g_drv_n; }

int drv_snapshot(UINT32 idx, DriverSlot *out) {
    if (!out || (int)idx >= g_drv_n) return -1;
    *out = g_drv[idx];
    return 0;
}

static void put_hex4(UINT32 v) {
    static const char hx[] = "0123456789abcdef";
    char b[5];
    for (int i = 0; i < 4; i++) b[3 - i] = hx[(v >> (i * 4)) & 0xF];
    b[4] = 0;
    fbcon_puts(b);
}

void drv_print(void) {
    fbcon_puts("  drivers: ");
    char n[8]; int k = 0; UINT32 v = (UINT32)g_drv_n;
    if (v == 0) n[k++] = '0';
    while (v) { n[k++] = (char)('0' + v % 10); v /= 10; }
    while (k--) fbcon_putc(n[k]);
    fbcon_puts("\n");

    for (int i = 0; i < g_drv_n; i++) {
        fbcon_puts("    [");
        fbcon_putc((char)('0' + i));
        fbcon_puts("] ");
        fbcon_puts(g_drv[i].name);
        fbcon_puts("  claimed=");
        put_hex4(g_drv[i].claimed);
        fbcon_puts(" allowed=");
        put_hex4(g_drv[i].allowed);
         
        if (g_drv[i].claimed != g_drv[i].allowed)
            fbcon_puts("  <- reduced by policy");
        fbcon_puts("  state=");
        fbcon_putc((char)('0' + g_drv[i].state));
        fbcon_puts("\n");
    }
}
