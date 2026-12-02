#include "virtqueue.h"
#include "../../mem/paging.h"
#include "../console/fbcon.h"

 
#define BARRIER() __asm__ __volatile__("mfence" ::: "memory")

UINTN virtq_avail_bytes(UINT16 size) { return 6 + 2 * (UINTN)size; }
UINTN virtq_used_bytes(UINT16 size)  { return 6 + 8 * (UINTN)size; }

 
static void *frame_zeroed(void) {
    UINT64 f = pmem_alloc_frame();
    if (!f) return 0;                      
    for (int i = 0; i < 4096; i++) ((volatile UINT8 *)(UINTN)f)[i] = 0;
    return (void *)(UINTN)f;
}

int virtq_create(VirtQueue *q, VirtioPci *v, int idx) {
    for (int i = 0; i < (int)sizeof(*q); i++) ((UINT8 *)q)[i] = 0;
    q->v = v;
    q->idx = idx;

     
    virtio_cc_w16(v, VIRTIO_CC_QUEUE_SELECT, (UINT16)idx);
    UINT16 want = virtio_cc_r16(v, VIRTIO_CC_QUEUE_SIZE);
    if (want == 0) return -1;
    q->size = want;

    q->desc  = (VringDesc *)frame_zeroed();
    q->avail = (VringAvail *)frame_zeroed();
    q->used  = (VringUsed  *)frame_zeroed();
    if (!q->desc || !q->avail || !q->used) return -2;

    /* Chain every descriptor into one long list up front. `free_head` then walks
     * it, so submitting is O(1) and there is no per-submit allocation. The
     * alternative -- a free list -- is more code for a ring this size. */
    for (UINT16 i = 0; i < q->size; i++) {
        q->desc[i].addr  = 0;
        q->desc[i].len   = 0;
        q->desc[i].flags = 0;
        q->desc[i].next  = (i + 1 < q->size) ? (UINT16)(i + 1) : 0;
    }

     
    q->avail->flags = 0;
    q->avail->idx   = 0;
    q->used->flags  = 0;
    q->used->idx    = 0;
    q->free_head    = 0;
    q->posted       = 0;
    q->consumed     = 0;

     
    if (virtio_queue_setup(v, idx, q->size,
                           (UINT64)(UINTN)q->desc,
                           (UINT64)(UINTN)q->avail,
                           (UINT64)(UINTN)q->used) != 0)
        return -3;
    return 0;
}

int virtq_submit(VirtQueue *q, UINT64 *addrs, UINT32 *lens, UINT16 *flags,
                 int n) {
    if (n < 1) return -1;
     
    if ((UINT32)q->free_head + (UINT32)n > q->size) return -1;

    int head = q->free_head;
    for (int i = 0; i < n; i++) {
        int d = head + i;
        q->desc[d].addr  = addrs[i];
        q->desc[d].len   = lens[i];
        q->desc[d].flags = (UINT16)((i + 1 < n) ? VRING_DESC_F_NEXT : 0) |
                           (UINT16)flags[i];
        q->desc[d].next  = (i + 1 < n) ? (UINT16)(d + 1) : 0;
    }

     
    UINT16 slot = (UINT16)(q->posted % q->size);
    q->avail->ring[slot] = (UINT16)head;
    q->posted++;

    BARRIER();
    q->avail->idx = q->posted;
    BARRIER();

    q->free_head = (UINT16)((head + n) % q->size);

    virtio_notify(q->v, q->idx);
    return head;
}

int virtq_poll(VirtQueue *q, int head, UINT32 *out_len) {
    extern void kernel_stall(UINTN us);

     
    UINT16 seen = q->used->idx;
    for (int spin = 0; spin < 20000; spin++) {
        seen = q->used->idx;
        if (seen != q->consumed) {
             
            VringUsedElem *e = &q->used->ring[q->consumed % q->size];
            if ((int)e->id == head) {
                if (out_len) *out_len = e->len;
                q->consumed = seen;
                /* Reclaim the chain's descriptors.
                 *
                 * Only sound because the caller submits one chain and waits for
                 * it before submitting the next, so `head` is still the oldest
                 * outstanding chain and nothing has been handed out beyond it.
                 * A driver that batched submissions would have to track
                 * per-chain lengths instead -- but a ring that never reclaims is
                 * a ring that dies after size/n submissions, which for
                 * controlq at 256 with 2-3 descriptors per command is about 85
                 * commands into a session. */
                q->free_head = (UINT16)head;
                return 1;
            }
            q->consumed = seen;
        }
        kernel_stall(250);
    }
    return 0;
}