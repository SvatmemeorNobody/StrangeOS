#ifndef VIRTIO_GPU_H
#define VIRTIO_GPU_H

#include "virtio.h"
#include "virtqueue.h"

 

 

#define VIRTIO_GPU_CMD_GET_DISPLAY_INFO      0x0100
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_2D    0x0101
#define VIRTIO_GPU_CMD_RESOURCE_UNREF        0x0102
#define VIRTIO_GPU_CMD_SET_SCANOUT           0x0103
#define VIRTIO_GPU_CMD_RESOURCE_FLUSH        0x0104
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D   0x0105
#define VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106
#define VIRTIO_GPU_CMD_RESOURCE_DETACH_BACKING 0x0107
#define VIRTIO_GPU_CMD_GET_CAPSET_INFO       0x0108
#define VIRTIO_GPU_CMD_GET_CAPSET            0x0109
#define VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_2D 0x010a

#define VIRTIO_GPU_CMD_CTX_CREATE            0x0200
#define VIRTIO_GPU_CMD_CTX_DESTROY           0x0201
#define VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE   0x0202
#define VIRTIO_GPU_CMD_CTX_DETACH_RESOURCE   0x0203
#define VIRTIO_GPU_CMD_RESOURCE_CREATE_3D    0x0204
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_3D   0x0205
#define VIRTIO_GPU_CMD_TRANSFER_FROM_HOST_3D 0x0206
#define VIRTIO_GPU_CMD_SUBMIT_3D             0x0207

#define VIRTIO_GPU_RESP_OK_NODATA            0x1100
#define VIRTIO_GPU_RESP_OK_DISPLAY_INFO      0x1101
#define VIRTIO_GPU_RESP_OK_CAPSET_INFO       0x1102
#define VIRTIO_GPU_RESP_OK_CAPSET            0x1103
#define VIRTIO_GPU_RESP_ERR_UNSPEC           0x1200
#define VIRTIO_GPU_RESP_ERR_OUT_OF_MEMORY    0x1201
#define VIRTIO_GPU_RESP_ERR_INVALID_SCANOUT  0x1202
#define VIRTIO_GPU_RESP_ERR_INVALID_RESOURCE 0x1203
#define VIRTIO_GPU_RESP_ERR_INVALID_CONTEXT  0x1204
#define VIRTIO_GPU_RESP_ERR_INVALID_PARAMETER 0x1205

#define VIRTIO_GPU_FLAG_FENCE        (1u << 0)
#define VIRTIO_GPU_FLAG_INFO_RING_IDX (1u << 1)

#define VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM 2

 
#define VIRTIO_GPU_MAX_SCANOUTS 16
#define VIRTIO_GPU_RESP_DISPLAY_INFO_BYTES \
    (24 + VIRTIO_GPU_MAX_SCANOUTS * 24)

 
typedef struct __attribute__((packed)) {
    UINT32 type;
    UINT32 flags;
    UINT64 fence_id;
    UINT32 ctx_id;
    UINT8  ring_idx;
    UINT8  pad[3];
} GpuHdr;

typedef struct __attribute__((packed)) {
    UINT32 x, y, width, height;
} GpuRect;

typedef struct __attribute__((packed)) {
    GpuRect r;
    UINT32  enabled;
    UINT32  flags;
} GpuDisplayOne;                        /* 24 bytes */

typedef struct __attribute__((packed)) {
    GpuHdr       hdr;
    GpuDisplayOne pmodes[VIRTIO_GPU_MAX_SCANOUTS];
} GpuRespDisplayInfo;                   /* 408 bytes */

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    UINT32 resource_id;
    UINT32 format;
    UINT32 width;
    UINT32 height;
} GpuCmdResourceCreate2D;               /* 40 bytes */

typedef struct __attribute__((packed)) {
    GpuRect r;
    UINT64  offset;
    UINT32  resource_id;
    UINT32  pad;
} GpuCmdTransferToHost2D;               /* 56 bytes */

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    GpuRect r;
    UINT32  resource_id;
    UINT32  pad;
} GpuCmdResourceFlush;                  /* 48 bytes */

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    GpuRect r;
    UINT32  scanout_id;
    UINT32  resource_id;
} GpuCmdSetScanout;                     /* 48 bytes */

 
typedef struct __attribute__((packed)) {
    UINT64 addr;
    UINT32 length;
    UINT32 padding;
} GpuMemEntry;

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    UINT32  resource_id;
    UINT32  nr_entries;
     
} GpuCmdAttachBacking;                  /* 32 bytes + entries */

 
#define VIRTIO_GPU_RESOURCE_FIRST 1

 
#define VIRGL_CMD0(cmd, obj, len) ((UINT32)(cmd) | ((UINT32)(obj) << 8) | \
                                    ((UINT32)(len) << 16))

 

#define VIRTIO_GPU_RESOURCE_Y_0_TOP (1u << 0)

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    UINT32  resource_id;
    UINT32  target;
    UINT32  format;
    UINT32  bind;
    UINT32  width;
    UINT32  height;
    UINT32  depth;
    UINT32  array_size;
    UINT32  last_level;
    UINT32  nr_samples;
    UINT32  flags;
    UINT32  padding;
} GpuCmdResourceCreate3D;                 /* 68 */

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    UINT32  nlen;
    UINT32  context_init;
    char    debug_name[64];
} GpuCmdCtxCreate;                       /* 96 */

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    UINT32 resource_id;
    UINT32 padding;
} GpuCmdCtxAttachResource;               /* 32 */

 
#define VIRTIO_GPU_CONTEXT_INIT_CAPSET_ID_MASK 0x000000ff

typedef struct __attribute__((packed)) {
    GpuHdr hdr;
    UINT32  size;
    UINT32  padding;
} GpuCmdSubmit3D;                        /* 32 */

#define VIRTIO_GPU_CAPSET_VIRGL  1
#define VIRTIO_GPU_CAPSET_VIRGL2 2

 
#define VIRTIO_GPU_RESP_NODATA_BYTES 24

#define VIRGL_CCMD_NOP                   0
#define VIRGL_CCMD_CREATE_OBJECT         1
#define VIRGL_CCMD_BIND_OBJECT           2
#define VIRGL_CCMD_DESTROY_OBJECT     3
#define VIRGL_CCMD_SET_VIEWPORT_STATE 4
#define VIRGL_CCMD_SET_FRAMEBUFFER_STATE 5
#define VIRGL_CCMD_SET_VERTEX_BUFFERS    6
#define VIRGL_CCMD_CLEAR                 7
#define VIRGL_CCMD_DRAW_VBO              8
#define VIRGL_CCMD_BLIT                  43
#define VIRGL_CCMD_PIPE_RESOURCE_CREATE  48
#define VIRGL_CCMD_PIPE_RESOURCE_SET_TYPE 49

#define VIRGL_TYPE_RENDERING_CONTROL 0
#define VIRGL_TYPE_V3D               1

#define VIRGL_OBJECT_SHADER       4
#define VIRGL_OBJECT_FRAMEBUFFER  7
#define VIRGL_OBJECT_SURFACE      8

 

 
#define VGL_CCMD_NOP                        0
#define VGL_CCMD_CREATE_OBJECT              1
#define VGL_CCMD_BIND_OBJECT                2
#define VGL_CCMD_DESTROY_OBJECT             3
#define VGL_CCMD_SET_VIEWPORT_STATE         4
#define VGL_CCMD_SET_FRAMEBUFFER_STATE      5
#define VGL_CCMD_SET_VERTEX_BUFFERS          6
#define VGL_CCMD_CLEAR                      7
#define VGL_CCMD_DRAW_VBO                   8
#define VGL_CCMD_RESOURCE_INLINE_WRITE      9
#define VGL_CCMD_BIND_SHADER               31
#define VGL_CCMD_SET_SHADER_BUFFERS        34
#define VGL_CCMD_LAUNCH_GRID               37
#define VGL_CCMD_SET_FRAMEBUFFER_STATE_NO_ATTACH 38
#define VGL_CCMD_PIPE_RESOURCE_CREATE      48
#define VGL_CCMD_PIPE_RESOURCE_SET_TYPE     49
#define VGL_CCMD_PIPE_RESOURCE_SET_TYPE     49

 
#define VGL_OBJECT_NULL       0
#define VGL_OBJECT_SHADER     4
#define VGL_OBJECT_SURFACE    8

 
#define VGL_CMD0(cmd, obj, len) ((UINT32)(cmd) | ((UINT32)(obj) << 8) | ((UINT32)(len) << 16))

 
#define VGL_RES_CREATE_TARGET        1
#define VGL_RES_CREATE_FORMAT        2
#define VGL_RES_CREATE_BIND          3
#define VGL_RES_CREATE_WIDTH         4
#define VGL_RES_CREATE_HEIGHT        5
#define VGL_RES_CREATE_DEPTH         6
#define VGL_RES_CREATE_ARRAY_SIZE    7
#define VGL_RES_CREATE_LAST_LEVEL    8
#define VGL_RES_CREATE_NR_SAMPLES    9
#define VGL_RES_CREATE_FLAGS        10
#define VGL_RES_CREATE_BLOB_ID      11
#define VGL_RES_CREATE_LEN          11      

/* CLEAR's operands. */
#define VGL_CLEAR_BUFFERS      1
#define VGL_CLEAR_COLOR_0      2      /* four dwords: one RGBA value */
#define VGL_CLEAR_DEPTH_0      6      /* a double: two dwords */
#define VGL_CLEAR_STENCIL      8
#define VGL_CLEAR_LEN          8       

 
#define VGL_FB_NR_CBUFS        1
#define VGL_FB_ZSURF_HANDLE    2
#define VGL_FB_SURF_HANDLE_0   3
#define VGL_FB_STATE_LEN       3      /* for one colour buffer */

 
#define VGL_TARGET_2D                   2       /* PIPE_TEXTURE_2D */
#define VGL_FORMAT_B8G8R8X8_UNORM       2       /* VIRGL_FORMAT_B8G8R8X8_UNORM */
#define VGL_BIND_RENDER_TARGET          2       /* PIPE_BIND_RENDER_TARGET */
#define VGL_CLEAR_COLOR0                4       /* PIPE_CLEAR_COLOR0, 1 << 2 */
#define VGL_BIND_FRAMEBUFFER            0       /* the bind target: a framebuffer */
#define VGL_BIND_INDEX_0                0       /* and which one */

 
#define VGL_F32_ZERO  0x00000000u
#define VGL_F32_ONE   0x3f800000u
#define VGL_F64_ONE_LO 0x00000000u
#define VGL_F64_ONE_HI 0x3ff00000u

 
typedef struct {
    UINT64 base;
    UINT32 used;
} VirglStream;

void vs_start(VirglStream *s, UINT64 buf);
void vs_dword(VirglStream *s, UINT32 v);
UINT32 vs_len(VirglStream *s);

/* ---- command execution ---- */

 
UINT64 gpu_buf_alloc(void);

/* Run one controlq command and wait for the response.
 *
 * The descriptor chain is built in the order the protocol requires and cannot be
 * got wrong by the caller: cmd, then the optional payload, then the
 * device-write response LAST (spec 2.6.4.2). Pass payload_len == 0 or
 * resp_len == 0 to omit those.
 *
 * Returns 0 on completion -- and then `*out_type` is the response type, 0 if the
 * caller did not ask for it -- or negative on a LOCAL failure: no frame, a full
 * ring, or the device never returning the chain. A completed command that the
 * device rejected also returns 0, because an error response is still a
 * response: checking `*out_type` is the caller's job and the only way to tell
 * OK_NODATA from ERR_UNSPEC apart from a timeout. */
int gpu_exec(VirtQueue *q,
             UINT64 cmd_addr,  UINT32 cmd_len,
             UINT64 payload_addr, UINT32 payload_len,
             UINT64 resp_addr, UINT32 resp_len,
             UINT32 *out_type, UINT32 *out_written);

#endif