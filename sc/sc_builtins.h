/* SC builtins, v0 -- the CUDA-shaped surface. */
typedef unsigned int uint;
struct sc_dim3 { uint x, y, z; };
static const struct sc_dim3 threadIdx = {0,0,0};
static const struct sc_dim3 blockIdx  = {0,0,0};
static const struct sc_dim3 blockDim  = {1,1,1};
static const struct sc_dim3 gridDim   = {1,1,1};
#define __global__
#define __device__
#define __shared__  __attribute__((address_space(3)))
#define __syncthreads() __builtin_amdgcn_barrier()
typedef unsigned int uint3_dummy;
