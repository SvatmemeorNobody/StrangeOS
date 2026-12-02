#include "sc_builtins.h"
__global__ __attribute__((amdgpu_kernel)) void saxpy(int n, const float *x, float *y, float a) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) y[i] = a * x[i] + y[i];
}
