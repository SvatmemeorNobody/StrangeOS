/* host.c -- the CPU file. ORDINARY C. No annotations, no extensions, nothing to
 * learn. It is compiled by your normal compiler and linked like -lm.
 *
 *     gcc host.c -o host -L. -lscir
 *
 * The only SC-specific things here are the scir* calls and the fact that the
 * work itself lives in kernel.sc. If those two are the whole of it, the design
 * is right; if this file needs to know anything about shaders, it is not. */
#include <stdio.h>
#include <stdlib.h>
#include "scir.h"

#define N     4096
#define BLK   256

int main(void) {
    ScirContext *ctx = scirCreate();
    if (!ctx) {
        /* The library always has a reason. This is the entire error path. */
        printf("cannot use the GPU: %s\n", scirError());
        return 1;
    }
    printf("device: %s\n", scirDeviceName(ctx));

    /* ---- what a real program does, written exactly as CUDA would ---- */
    ScirModule   *mod  = scirLoadModule(ctx, "gfx803/saxpy.hsaco");
    if (!mod)  { printf("module: %s\n", scirError()); return 1; }

    ScirPipeline *pipe = scirCreatePipeline(ctx, mod, "saxpy");
    if (!pipe) { printf("pipeline: %s\n", scirError()); return 1; }

    ScirBuffer *x = scirAllocBuffer(ctx, N * sizeof(float));
    ScirBuffer *y = scirAllocBuffer(ctx, N * sizeof(float));
    if (!x || !y) { printf("buffer: %s\n", scirError()); return 1; }

    float *hx = malloc(N * sizeof(float));
    float *hy = malloc(N * sizeof(float));
    for (int i = 0; i < N; i++) { hx[i] = (float)i; hy[i] = 0; }
    scirWriteBuffer(x, hx, N * sizeof(float));
    scirWriteBuffer(y, hy, N * sizeof(float));

    int   n = N;
    float a = 2.0f;
    scirSetArg(pipe, 0, sizeof n, &n);
    scirSetBufferArg(pipe, 1, x);
    scirSetBufferArg(pipe, 2, y);
    scirSetArg(pipe, 3, sizeof a, &a);

    ScirDim3 grid = { (N + BLK - 1) / BLK, 1, 1 };
    ScirDim3 block = { BLK, 1, 1 };
    if (scirDispatch(pipe, grid, block, 0) != 0) {
        printf("dispatch: %s\n", scirError());
        return 1;
    }
    scirWait(pipe);

    scirReadBuffer(y, hy, N * sizeof(float));
    printf("y[0]=%g y[1]=%g y[2048]=%g y[4095]=%g  (expect 0 2 4096 8190)\n",
           hy[0], hy[1], hy[2048], hy[4095]);
    printf("%s\n", (hy[2048] == 4096.0f && hy[4095] == 8190.0f)
                    ? "GPU COMPUTE OK" : "MISMATCH");

    scirDestroyPipeline(pipe);
    scirFreeBuffer(x); scirFreeBuffer(y);
    scirFreeModule(mod);
    scirDestroy(ctx);
    return 0;
}
