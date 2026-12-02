#ifndef VIRTQUEUE_H
#define VIRTQUEUE_H

#include "virtio.h"

 

#define VRING_DESC_F_NEXT      1
#define VRING_DESC_F_WRITE     2
#define VRING_DESC_F_INDIRECT  4

#define VRING_AVAIL_F_NO_INTERRUPT 1
#define VRING_USED_F_NO_NOTIFY     1

typedef struct __attribute__((packed)) {
    UINT64 addr;      /* guest PHYSICAL */
    UINT32 len;
    UINT16 flags;
    UINT16 next;
} VringDesc;                            /* 16 bytes */

typedef struct __attribute__((packed)) {
    UINT16 flags;
    UINT16 idx;
    UINT16 ring[];        
     
} VringAvail;

typedef struct __attribute__((packed)) {
    UINT32 id;            
    UINT32 len;          /* bytes the device wrote */
} VringUsedElem;                        /* 8 bytes */

typedef struct __attribute__((packed)) {
    UINT16 flags;
    UINT16 idx;
    VringUsedElem ring[];
    /* UINT16 avail_event; */
} VringUsed;

typedef struct {
    VirtioPci *v;
    int        idx;
    UINT16     size;

    VringDesc *desc;      
    VringAvail *avail;
    VringUsed  *used;

    UINT16     free_head;     
    UINT16     posted;       /* chains handed to the device */
    UINT16     consumed;     /* used->idx seen so far */
} VirtQueue;

 
UINTN virtq_avail_bytes(UINT16 size);
UINTN virtq_used_bytes(UINT16 size);

 
int virtq_create(VirtQueue *q, VirtioPci *v, int idx);

/* Submit a descriptor chain and ring the doorbell.
 *
 * `chain` is a NULL-terminated list of (physical address, length, flags) triples
 * for the buffers to hand the device. **The device-WRITE buffer must be last**:
 * spec 2.6.4.2 requires device-writable descriptors to come after
 * device-readable ones, and Linux relies on it by reading the response straight
 * out of the last entry.
 *
 * Returns the head descriptor index, or -1 if the ring is full. */
int virtq_submit(VirtQueue *q, UINT64 *addrs, UINT32 *lens, UINT16 *flags,
                 int n);

 
int virtq_poll(VirtQueue *q, int head, UINT32 *out_len);

#endif