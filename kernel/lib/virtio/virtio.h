#ifndef VIRTIO_H
#define VIRTIO_H

#include "../efi.h"
#include "../pci/pci.h"

 

 

#define VIRTIO_PCI_VENDOR          0x1AF4
#define VIRTIO_PCI_ID_BASE         0x1040    /* + VIRTIO_ID_* */
#define VIRTIO_PCI_ID_MASK         0x107F
#define VIRTIO_ID_GPU              16

 

#define VIRTIO_PCI_CAP_COMMON_CFG  1
#define VIRTIO_PCI_CAP_NOTIFY_CFG  2
#define VIRTIO_PCI_CAP_ISR_CFG     3
#define VIRTIO_PCI_CAP_DEVICE_CFG  4
#define VIRTIO_PCI_CAP_PCI_CFG     5

 
#define VIRTIO_PCI_CAP_OFF_CFG_TYPE   3
#define VIRTIO_PCI_CAP_OFF_BAR        4
#define VIRTIO_PCI_CAP_OFF_ID         5
#define VIRTIO_PCI_CAP_OFF_OFFSET     8
#define VIRTIO_PCI_CAP_OFF_LENGTH     12
#define VIRTIO_NOTIFY_CAP_MULT        16      /* notify_off_multiplier */

 

#define VIRTIO_CC_DEV_FEAT_SELECT  0x00
#define VIRTIO_CC_DEV_FEAT         0x04
#define VIRTIO_CC_DRV_FEAT_SELECT  0x08
#define VIRTIO_CC_DRV_FEAT         0x0C
#define VIRTIO_CC_MSIX_CONFIG      0x10
#define VIRTIO_CC_NUM_QUEUES       0x12
#define VIRTIO_CC_STATUS           0x14
#define VIRTIO_CC_CONFIG_GEN       0x15
#define VIRTIO_CC_QUEUE_SELECT     0x16
#define VIRTIO_CC_QUEUE_SIZE       0x18
#define VIRTIO_CC_QUEUE_MSIX_VEC   0x1A
#define VIRTIO_CC_QUEUE_ENABLE     0x1C
#define VIRTIO_CC_QUEUE_NOTIFY_OFF 0x1E
#define VIRTIO_CC_QUEUE_DESC       0x20      /* 64-bit */
#define VIRTIO_CC_QUEUE_DRIVER     0x28      /* 64-bit */
#define VIRTIO_CC_QUEUE_DEVICE     0x30      /* 64-bit */

 
#define VIRTIO_CC_MIN_LEN          0x38

 

#define VIRTIO_S_ACKNOWLEDGE  0x01
#define VIRTIO_S_DRIVER       0x02
#define VIRTIO_S_DRIVER_OK    0x04
#define VIRTIO_S_FEATURES_OK  0x08
#define VIRTIO_S_FAILED       0x80

/* ---- feature bits ---- */

#define VIRTIO_F_INDIRECT_DESC  28
#define VIRTIO_F_EVENT_IDX      29
#define VIRTIO_F_VERSION_1      32

 
#define VIRTIO_GPU_F_VIRGL        0
#define VIRTIO_GPU_F_EDID         1
#define VIRTIO_GPU_F_RESOURCE_UUID 2
#define VIRTIO_GPU_F_BLOB         3
#define VIRTIO_GPU_F_CONTEXT_INIT 4

 

#define VIRTIO_GPU_CFG_EVENTS_READ    0x00
#define VIRTIO_GPU_CFG_EVENTS_CLEAR   0x04
#define VIRTIO_GPU_CFG_NUM_SCANOUTS   0x08
#define VIRTIO_GPU_CFG_NUM_CAPSETS    0x0C

 

typedef struct {
    UINT8  cfg_type;
    UINT8  bar;           
    UINT32 offset;       /* byte offset within that BAR */
    UINT32 length;
    UINT32 mult;          
} VirtioRegion;

/* ---- the transport ---- */

typedef struct {
    PciDev      dev;
    VirtioRegion common, notify, isr, devcfg;
    int         have_notify, have_isr, have_devcfg;
    UINT64      mmio_base;           
    UINT64      mmio_len;
    UINT32      notify_base;         
    int         mmio_assigned;      /* did WE have to place the BAR? */

     
    UINT32      feat_lo, feat_hi;
} VirtioPci;

 
PciDev *virtio_find(PciDev *devs, int n, int virtio_id);

 
int virtio_pci_probe(VirtioPci *v, PciDev *d);

 
int virtio_assign_mmio(VirtioPci *v, const PciDev *others, int nothers,
                       UINT64 base, UINT64 limit);

 
UINT8  virtio_cc_r8 (VirtioPci *v, UINT16 off);
UINT16 virtio_cc_r16(VirtioPci *v, UINT16 off);
UINT32 virtio_cc_r32(VirtioPci *v, UINT16 off);
void   virtio_cc_w8 (VirtioPci *v, UINT16 off, UINT8 val);
void   virtio_cc_w16(VirtioPci *v, UINT16 off, UINT16 val);
void   virtio_cc_w32(VirtioPci *v, UINT16 off, UINT32 val);

 
void virtio_cc_w64(VirtioPci *v, UINT16 off, UINT64 val);

 
int virtio_init(VirtioPci *v, UINT32 want_lo, UINT32 want_hi);

 
int virtio_queue_setup(VirtioPci *v, int idx, UINT16 size,
                       UINT64 desc, UINT64 driver, UINT64 device);

 
void virtio_pci_features(VirtioPci *v, UINT32 *lo, UINT32 *hi);

 
void virtio_notify(VirtioPci *v, int idx);

#endif