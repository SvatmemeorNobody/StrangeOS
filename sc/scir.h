/* scir.h -- the standalone StrangeCompute library.
 *
 * This is the whole host-facing surface. The design goal was that a host
 * program is ORDINARY C: no annotations, no language extension, nothing to
 * learn. You compile it with your normal compiler and link -lscir, exactly
 * like -lm.
 *
 *     gcc host.c -o host -L. -lscir
 *
 * The two-file split, same shape as Vulkan:
 *
 *     kernel.sc   -- GPU code, compiled AHEAD OF TIME to a .hsaco
 *     host.c      -- CPU code, compiled normally, loads the .hsaco
 *
 * A host program never compiles GPU code and never sees a shader language. It
 * loads a module, makes a pipeline, binds arguments, and dispatches.
 */
#ifndef SCIR_H
#define SCIR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Three-dimensional extent. A 1-D launch writes {n, 1, 1}, same as CUDA. */
typedef struct { uint32_t x, y, z; } ScirDim3;

/* ---------------------------------------------------------------- errors */

/* Every call that can fail leaves a human-readable reason here. A NULL return
 * plus a message beats an errno nobody can interpret: "ESRCH" is not an
 * explanation, "amdkfd would not give this process a device context" is. */
const char *scirError(void);

/* --------------------------------------------------------------- context */

/* Opens the GPU, finds a node, creates the device context. This is the only
 * call that talks to the driver directly; everything else takes a context. */
typedef struct ScirContext ScirContext;

ScirContext *scirCreate(void);
void         scirDestroy(ScirContext *ctx);

/* Human-readable name of the device the context is bound to ("gfx803", ...).
 * NULL before a context exists. */
const char *scirDeviceName(ScirContext *ctx);

/* ---------------------------------------------------------------- module */

/* A compiled kernel file (.hsaco), loaded from disk. Built by build-kernel.sh. */
typedef struct ScirModule ScirModule;

ScirModule *scirLoadModule(ScirContext *ctx, const char *path);
void        scirFreeModule(ScirModule *mod);

/* -------------------------------------------------------------- pipeline */

/* One entry point within a module. Holds the queue, the kernel handle and the
 * bound arguments. */
typedef struct ScirPipeline ScirPipeline;

ScirPipeline *scirCreatePipeline(ScirContext *ctx, ScirModule *mod,
                                 const char *entry_name);
void          scirDestroyPipeline(ScirPipeline *p);

/* ---------------------------------------------------------------- buffer */

/* Device memory. One allocation, mappable both ways, so a host program can
 * read results back without a second mechanism. */
typedef struct ScirBuffer ScirBuffer;

ScirBuffer *scirAllocBuffer(ScirContext *ctx, size_t bytes);
void        scirFreeBuffer(ScirBuffer *buf);

/* Copy host -> device and device -> host. Both are blocking. */
int scirWriteBuffer(ScirBuffer *buf, const void *src, size_t bytes);
int scirReadBuffer(ScirBuffer *buf, void *dst, size_t bytes);

/* ------------------------------------------------------------- arguments */

/* A kernel argument is either a small by-value scalar or a buffer. They are
 * separate functions rather than one tagged one because the sizes differ by
 * three orders of magnitude and a tag out of line is a bug waiting. */
int scirSetArg(ScirPipeline *p, unsigned index, size_t size, const void *value);
int scirSetBufferArg(ScirPipeline *p, unsigned index, ScirBuffer *buf);

/* -------------------------------------------------------------- dispatch */

/* Enqueue the kernel. `shared` is bytes of block-local memory the kernel
 * declared with __shared__; the driver allocates it from device scratch and
 * refuses the launch if the device cannot supply that much. */
int scirDispatch(ScirPipeline *p, ScirDim3 grid, ScirDim3 block, size_t shared);

/* Block until the last dispatch on this pipeline has retired. */
int scirWait(ScirPipeline *p);

#ifdef __cplusplus
}
#endif
#endif /* SCIR_H */