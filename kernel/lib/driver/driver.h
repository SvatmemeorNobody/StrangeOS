#ifndef DRIVER_H
#define DRIVER_H

#include "../../lib/efi.h"

 

#define DRV_MAGIC     0x53545247u   /* 'STRG' */
#define DRV_VERSION   1
#define DRV_MAX       16

#define DRV_CAP_PROBE (1u << 0)
#define DRV_CAP_START (1u << 1)
#define DRV_CAP_STOP  (1u << 2)
#define DRV_CAP_IOCTL (1u << 3)
#define DRV_CAP_IRQ   (1u << 4)
#define DRV_CAP_DMA   (1u << 5)

 
#define DRV_POLICY    (DRV_CAP_PROBE | DRV_CAP_START | DRV_CAP_STOP | \
                       DRV_CAP_IOCTL)

#define DRV_STATE_REGISTERED 0
#define DRV_STATE_PROBED     1
#define DRV_STATE_STARTED    2
#define DRV_STATE_STOPPED    3

 
typedef struct {
    UINT32 magic;
    UINT32 version;
    const char *name;
    UINT32 caps;
    int  (*probe)(void);
    int  (*start)(void);
    int  (*stop)(void);
    int  (*ioctl)(UINT32 req, void *arg);
} StrangeDrv;

typedef struct {
    StrangeDrv *drv;       
    char     name[32];
    UINT32   claimed;
    UINT32   allowed;
    int      state;
    void    *priv;
} DriverSlot;

int  drv_register(StrangeDrv *d);
int  drv_count(void);
int  drv_snapshot(UINT32 idx, DriverSlot *out);   /* copy out, safe at ring 3 */
int  drv_probe(int idx);
int  drv_start(int idx);
int  drv_stop(int idx);
int  drv_ioctl(int idx, UINT32 req, void *arg);

 
void drv_print(void);

 
void drv_fill(StrangeDrv *d);

 
void drv_forget_all(void);

#endif
