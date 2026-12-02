#ifndef STRANGEDRV_H
#define STRANGEDRV_H

 

#define STRANGEDRV_MAGIC   0x53545247u   /* 'STRG' */
#define STRANGEDRV_VERSION 1

 
#define STRANGE_CAP_PROBE   (1u << 0)   /* may look for its hardware      */
#define STRANGE_CAP_START   (1u << 1)   /* may program it                 */
#define STRANGE_CAP_STOP    (1u << 2)   /* may quiesce it                 */
#define STRANGE_CAP_IOCTL   (1u << 3)   /* may be asked things            */
#define STRANGE_CAP_IRQ     (1u << 4)   /* may claim an IRQ               */
#define STRANGE_CAP_DMA     (1u << 5)   /* may hand the DMA engine a ring */

 
#define STRANGE_CAP_ALL (STRANGE_CAP_PROBE | STRANGE_CAP_START | \
                         STRANGE_CAP_STOP  | STRANGE_CAP_IOCTL)

 
#define STRANGEDRV_OK          0
#define STRANGEDRV_ERR        -1   /* unspecified                        */
#define STRANGEDRV_ERR_NODEV  -2   /* hardware not present               */
#define STRANGEDRV_ERR_BUSY   -3   /* someone else has it                */
#define STRANGEDRV_ERR_PERM   -4   /* kernel refused this capability     */
#define STRANGEDRV_ERR_STATE  -5   /* probe/start/stop out of order      */

typedef struct StrangeDrv StrangeDrv;

 
struct StrangeDrv {
    UINT32 magic;         
    UINT32 version;       
    const char *name;     
    UINT32 caps;          

    int  (*probe)(void);                    /* is my hardware there?      */
    int  (*start)(void);                    /* bring it up                */
    int  (*stop)(void);                     /* quiesce it                 */
    int  (*ioctl)(UINT32 req, void *arg);   /* do a thing                 */
};

#ifndef __KERNEL__
#include "libstrange.h"

 
typedef struct {
    char     name[32];
    UINT32   caps;
    UINT32   allowed;    
    int      state;      
    void    *priv;
} StrangeDrvInfo;

#define STRANGEDRV_MAX 16

 
static inline int st_drv_register(StrangeDrv *d) {
    return SYS->drv_register(d);
}

 
static inline int st_drv_list(StrangeDrvInfo *out, int max) {
    return SYS->drv_list(out, max);
}

static inline int st_drv_probe(int idx)  { return SYS->drv_probe(idx); }
static inline int st_drv_start(int idx)  { return SYS->drv_start(idx); }
static inline int st_drv_stop(int idx)   { return SYS->drv_stop(idx); }
static inline int st_drv_ioctl(int idx, UINT32 req, void *arg) {
    return SYS->drv_ioctl(idx, req, arg);
}

 
#define STRANGEDRV_ENTRY "strangdrv_provide"
#define strangdrv_provide() ({ static StrangeDrv _d; SYS->drv_fill(&_d); &_d; })

#endif /* __KERNEL__ */

#endif
