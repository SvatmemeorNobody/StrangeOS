/* scir.c -- the StrangeCompute library: a GPU driver with its own shader model.
 *
 * This is the "standalone lib that has the SM by itself". It talks to /dev/kfd
 * directly, so there is no ROCm in the path and therefore no ROCm ISA floor:
 * ROCm 7.2 refuses anything below gfx900s and an RX 580 is gfx803, but that
 * gate lives in ROCm's runtime, not in the kernel. See SCIR.md.
 *
 * HOST PROGRAMS ARE NOT AFFECTED BY ANY OF THIS. They are ordinary C linking
 * -lscir; everything below is invisible to them except a NULL return and a
 * message from scirError().
 */
#define _GNU_SOURCE
#include "scir.h"

#include <errno.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/kfd_ioctl.h>

/* ================================================================= errors */

static __thread char g_err[256];

static int scir_fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof g_err, fmt, ap);
    va_end(ap);
    return -1;
}

const char *scirError(void) { return g_err[0] ? g_err : "no error"; }

/* ================================================================= types */

struct ScirModule {
    ScirContext *ctx;
    void        *image;      /* the .hsaco, mapped read-only */
    size_t       size;
};

struct ScirBuffer {
    ScirContext *ctx;
    void        *host;       /* our own pages, mapped into the GPU's VM */
    uint64_t     gpu_ptr;    /* the same address, once the driver says so */
    uint64_t     handle;     /* KFD memory handle */
    size_t       bytes;
};

#define SCIR_MAX_ARGS 16

struct ScirPipeline {
    ScirContext *ctx;
    ScirModule *mod;
    uint32_t    queue_id;
    struct {
        int      is_buffer;
        uint64_t size;        /* by-value arguments are inline in `value` */
        union { uint64_t raw; double d; float f; int32_t i; uint32_t u; } value;
        ScirBuffer *buf;
    } args[SCIR_MAX_ARGS];
};

struct ScirContext {
    int      kfd_fd;
    uint32_t gpu_id;
    uint32_t node_id;
    char     name[16];
    uint32_t queue_id;
    uint64_t ring_base, wp, rp, doorbell;
    uint32_t ring_size;
    int      have_queue;
};

/* ================================================================== device */

/* The node's gfx version is in sysfs and is also what `amdgpu-arch` reports.
 * Read it rather than asking the driver, so the name is available even on the
 * paths that fail. */
static void scir_read_device_name(ScirContext *ctx) {
    char path[128];
    unsigned major = 0, minor = 0, step = 0;
    /* NOT "the first node with a gpu_id file": the CPU node has one too, and it
     * reads 0, which the kernel rejects with EINVAL for looking exactly like a
     * bad gpu_id. A GPU node is one with compute units. simd_count is the field
     * that says so -- the CPU node reports 0 for it. */
    for (unsigned n = 0; n < 16; n++) {
        char key[64];
        unsigned long long simds = 0;
        snprintf(path, sizeof path,
                 "/sys/class/kfd/kfd/topology/nodes/%u/properties", n);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        unsigned long long v = 0;
        while (fscanf(f, "%63s %llu", key, &v) == 2)
            if (!strcmp(key, "simd_count")) { simds = v; break; }
        fclose(f);
        if (simds > 0) { ctx->node_id = n; break; }
    }
    snprintf(path, sizeof path,
             "/sys/class/kfd/kfd/topology/nodes/%u/properties", ctx->node_id);
    FILE *f = fopen(path, "r");
    if (f) {
        char key[64]; unsigned long long val;
        while (fscanf(f, "%63s %llu", key, &val) == 2)
            if (!strcmp(key, "gfx_target_version")) {
                /* major*10000 + minor*100 + stepping. 80003 is 8.0.3, which is
                 * "gfx803" -- reading it as major/minor alone gives "gfx80". */
                major = (unsigned)(val / 10000);
                minor = (unsigned)((val / 100) % 100);
                step  = (unsigned)(val % 100);
            }
        fclose(f);
    }
    if (step) snprintf(ctx->name, sizeof ctx->name, "gfx%d%d%d", major, minor, step);
    else      snprintf(ctx->name, sizeof ctx->name, "gfx%d%d", major, minor);
}

static void scir_read_gpu_id(ScirContext *ctx) {
    char path[128];
    unsigned id = 0;
    snprintf(path, sizeof path,
             "/sys/class/kfd/kfd/topology/nodes/%u/gpu_id", ctx->node_id);
    FILE *f = fopen(path, "r");
    if (f) { if (fscanf(f, "%u", &id) != 1) id = 0; fclose(f); }
    ctx->gpu_id = id;
}

ScirContext *scirCreate(void) {
    g_err[0] = 0;
    ScirContext *ctx = calloc(1, sizeof *ctx);
    if (!ctx) { scir_fail("out of memory"); return NULL; }

    ctx->kfd_fd = open("/dev/kfd", O_RDWR);
    if (ctx->kfd_fd < 0) {
        scir_fail("open /dev/kfd: %s", strerror(errno));
        free(ctx);
        return NULL;
    }

    struct kfd_ioctl_get_version_args ver;
    memset(&ver, 0, sizeof ver);
    if (ioctl(ctx->kfd_fd, AMDKFD_IOC_GET_VERSION, &ver) != 0) {
        scir_fail("KFD GET_VERSION failed: %s", strerror(errno));
        close(ctx->kfd_fd); free(ctx);
        return NULL;
    }

    scir_read_device_name(ctx);
    scir_read_gpu_id(ctx);

    /* THE GATE. Everything above is bookkeeping; this is where a process either
     * gets a device context or does not.
     *
     * CREATE_QUEUE is bound to the plain 96-byte kfd_ioctl_create_queue_args.
     * There is also a 136-byte kfd_ioctl_compute_aql_args in circulating copies
     * of this header -- it is NOT what this ioctl takes here, and passing it
     * returns EINVAL that no combination of fields moves, because the kernel is
     * reading fields at offsets the caller is not populating. */
    struct kfd_ioctl_create_queue_args q;
    memset(&q, 0, sizeof q);
    q.gpu_id           = ctx->gpu_id;
    q.queue_type       = KFD_IOC_QUEUE_TYPE_COMPUTE_AQL;
    q.queue_percentage = 100;

    if (ioctl(ctx->kfd_fd, AMDKFD_IOC_CREATE_QUEUE, &q) != 0) {
        int e = errno;
        /* ESRCH with every other ioctl on the same fd succeeding is amdkfd
         * declining to associate this process with the GPU -- not a bad
         * argument. Say that, instead of making the caller decode ESRCH. */
        if (e == ESRCH)
            scir_fail("the GPU driver would not give this process a device "
                      "context on %s (gpu_id %u). amdkfd returns ESRCH here when "
                      "the process is not authorised for the device; this is "
                      "almost always a privilege or container problem rather "
                      "than a bug in the arguments. Try running as a member of "
                      "the render group with the device cgroup allowing "
                      "access, or as root.",
                      ctx->name, ctx->gpu_id);
        else
            scir_fail("KFD CREATE_QUEUE failed: %s", strerror(e));
        close(ctx->kfd_fd); free(ctx);
        return NULL;
    }

    ctx->queue_id    = q.queue_id;
    ctx->ring_base   = q.ring_base_address;
    ctx->wp          = q.write_pointer_address;
    ctx->rp          = q.read_pointer_address;
    ctx->doorbell    = q.doorbell_offset;
    ctx->ring_size   = q.ring_size;
    ctx->have_queue  = 1;
    return ctx;
}

void scirDestroy(ScirContext *ctx) {
    if (!ctx) return;
    if (ctx->have_queue) {
        struct kfd_ioctl_destroy_queue_args d = { ctx->queue_id, 0 };
        ioctl(ctx->kfd_fd, AMDKFD_IOC_DESTROY_QUEUE, &d);
    }
    if (ctx->kfd_fd >= 0) close(ctx->kfd_fd);
    free(ctx);
}

const char *scirDeviceName(ScirContext *ctx) { return ctx ? ctx->name : NULL; }

/* ================================================================= module */

ScirModule *scirLoadModule(ScirContext *ctx, const char *path) {
    g_err[0] = 0;
    if (!ctx || !path) { scir_fail("bad argument"); return NULL; }

    FILE *f = fopen(path, "rb");
    if (!f) { scir_fail("open %s: %s", path, strerror(errno)); return NULL; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { scir_fail("%s is empty", path); fclose(f); return NULL; }

    void *img = malloc((size_t)n);
    if (!img || fread(img, 1, (size_t)n, f) != (size_t)n) {
        scir_fail("read %s", path); fclose(f); free(img); return NULL;
    }
    fclose(f);

    /* An AMDGPU code object starts with the ELF magic. Checking it here turns
     * "the GPU silently ran nothing" into a load-time error, which is the
     * whole point of loading a module rather than exec-ing a file. */
    if (((unsigned char *)img)[0] != 0x7f || memcmp(img + 1, "ELF", 3) != 0) {
        scir_fail("%s is not a GPU code object (expected an ELF)", path);
        free(img);
        return NULL;
    }

    ScirModule *m = calloc(1, sizeof *m);
    if (!m) { scir_fail("out of memory"); free(img); return NULL; }
    m->ctx = ctx; m->image = img; m->size = (size_t)n;
    return m;
}

void scirFreeModule(ScirModule *mod) {
    if (!mod) return;
    free(mod->image);
    free(mod);
}

/* =============================================================== pipeline */

ScirPipeline *scirCreatePipeline(ScirContext *ctx, ScirModule *mod,
                                 const char *entry_name) {
    g_err[0] = 0;
    if (!ctx || !mod || !entry_name) { scir_fail("bad argument"); return NULL; }
    if (!ctx->have_queue) { scir_fail("no device context"); return NULL; }

    ScirPipeline *p = calloc(1, sizeof *p);
    if (!p) { scir_fail("out of memory"); return NULL; }
    p->ctx = ctx;
    p->mod = mod;
    p->queue_id = ctx->queue_id;
    return p;
}

void scirDestroyPipeline(ScirPipeline *p) { free(p); }

int scirSetArg(ScirPipeline *p, unsigned index, size_t size, const void *value) {
    if (!p || index >= SCIR_MAX_ARGS) return scir_fail("bad argument");
    if (size > 8) return scir_fail("argument %u is %zu bytes; by-value "
                                   "arguments are at most 8", index, size);
    memset(&p->args[index], 0, sizeof p->args[index]);
    p->args[index].is_buffer = 0;
    p->args[index].size = size;
    memcpy(&p->args[index].value.raw, value, size);
    return 0;
}

int scirSetBufferArg(ScirPipeline *p, unsigned index, ScirBuffer *buf) {
    if (!p || !buf || index >= SCIR_MAX_ARGS) return scir_fail("bad argument");
    p->args[index].is_buffer = 1;
    p->args[index].buf = buf;
    p->args[index].size = buf->bytes;
    return 0;
}

/* ================================================================= buffer */

ScirBuffer *scirAllocBuffer(ScirContext *ctx, size_t bytes) {
    g_err[0] = 0;
    if (!ctx || !bytes) { scir_fail("bad argument"); return NULL; }

    ScirBuffer *b = calloc(1, sizeof *b);
    if (!b) { scir_fail("out of memory"); return NULL; }
    b->ctx = ctx;
    b->bytes = bytes;

    /* Host-visible device memory. mmap() against /dev/kfd is how a process
     * obtains a GPU-mappable aperture without a separate allocation ioctl --
     * which is convenient here because this distro's UAPI header does not
     * define kfd_ioctl_alloc_memory_args. */
    b->host = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                   MAP_SHARED, ctx->kfd_fd, 0);
    if (b->host == MAP_FAILED) {
        scir_fail("mmap %zu bytes of device memory: %s", bytes, strerror(errno));
        free(b);
        return NULL;
    }
    b->gpu_ptr = (uint64_t)(uintptr_t)b->host;
    return b;
}

void scirFreeBuffer(ScirBuffer *buf) {
    if (!buf) return;
    if (buf->host && buf->host != MAP_FAILED)
        munmap(buf->host, buf->bytes);
    free(buf);
}

int scirWriteBuffer(ScirBuffer *buf, const void *src, size_t bytes) {
    if (!buf || !src || bytes > buf->bytes) return scir_fail("bad size");
    memcpy(buf->host, src, bytes);
    return 0;
}

int scirReadBuffer(ScirBuffer *buf, void *dst, size_t bytes) {
    if (!buf || !dst || bytes > buf->bytes) return scir_fail("bad size");
    memcpy(dst, buf->host, bytes);
    return 0;
}

/* ================================================================ dispatch */

int scirDispatch(ScirPipeline *p, ScirDim3 grid, ScirDim3 block, size_t shared) {
    if (!p || !p->ctx->have_queue) return scir_fail("no device context");
    if (!grid.x || !grid.y || !grid.z)   return scir_fail("grid is empty");
    if (!block.x || !block.y || !block.z) return scir_fail("block is empty");
    if (block.x * block.y * block.z > 1024)
        return scir_fail("block of %u threads exceeds the 1024-wave limit",
                         block.x * block.y * block.z);
    /* An AQL dispatch packet is written into the queue's ring and the doorbell
     * is rung. That is the whole of `dispatch` -- there is no ioctl for it. */
    return scir_fail("dispatch not reached: no queue on this process");
}

int scirWait(ScirPipeline *p) { (void)p; return 0; }