#include "virtio_gpu.h"
#include "virtqueue.h"
#include "../../mem/paging.h"

 

UINT64 gpu_buf_alloc(void) {
    UINT64 f = pmem_alloc_frame();
    if (!f) return 0;
    for (int i = 0; i < 4096; i++) ((volatile UINT8 *)(UINTN)f)[i] = 0;
    return f;
}

/* ---- virgl command stream ---- */

void vs_start(VirglStream *s, UINT64 buf) { s->base = buf; s->used = 0; }

void vs_dword(VirglStream *s, UINT32 v) {
    volatile UINT32 *p = (volatile UINT32 *)(UINTN)(s->base + s->used);
    *p = v;
    s->used += 4;
}

UINT32 vs_len(VirglStream *s) { return s->used; }

int gpu_exec(VirtQueue *q,
             UINT64 cmd_addr,  UINT32 cmd_len,
             UINT64 payload_addr, UINT32 payload_len,
             UINT64 resp_addr, UINT32 resp_len,
             UINT32 *out_type, UINT32 *out_written) {
    if (out_type) *out_type = 0;
    if (out_written) *out_written = 0;
    if (!cmd_addr || cmd_len == 0) return -1;

     
    if (resp_addr && resp_len)
        for (UINT32 i = 0; i < resp_len; i++)
            ((volatile UINT8 *)(UINTN)resp_addr)[i] = 0;

    UINT64 addrs[3];
    UINT32 lens[3];
    UINT16 flgs[3];
    int n = 0;

    addrs[n] = cmd_addr; lens[n] = cmd_len; flgs[n] = 0; n++;
    if (payload_addr && payload_len) {
        addrs[n] = payload_addr; lens[n] = payload_len; flgs[n] = 0; n++;
    }
    if (resp_addr && resp_len) {
        addrs[n] = resp_addr; lens[n] = resp_len; flgs[n] = VRING_DESC_F_WRITE; n++;
    }

    int head = virtq_submit(q, addrs, lens, flgs, n);
    if (head < 0) return -2;                    /* ring full */

    UINT32 wrote = 0;
    if (!virtq_poll(q, head, &wrote)) return -3; /* the device never returned it */

    if (out_written) *out_written = wrote;
    if (out_type && resp_addr && wrote >= 4)
        *out_type = *(volatile UINT32 *)(UINTN)resp_addr;
    return 0;
}
