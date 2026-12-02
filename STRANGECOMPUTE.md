# StrangeCompute — language syntax

**Status: design. No compiler exists yet. Nothing in this document is implemented.**

StrangeCompute is a GPU compute language. One target: the GPU. There is no CPU
fallback, no multi-backend abstraction, no "run it on 4 cores if you have no
device". A kernel is either on the GPU or it did not run, and the language is
shaped so that saying otherwise is not possible.

`scc` compiles `.sc` → SPIR-V. A driver module loads the SPIR-V, creates the
pipeline, binds memory, and dispatches. The language's job ends at SPIR-V.

CUDA is the reference point, not the ceiling. Where something below is strictly
better than the CUDA equivalent it says so, because a design that is only as
good as CUDA's has no reason to exist.

---

## 1. File structure

```
// vector_add.sc
module demo;

export kernel void add_one(global array<f32> data);
```

---

## 2. Types

### 2.1 Scalars

`bool` `i8` `u8` `i16` `u16` `i32` `u32` `i64` `u64` `f16` `f32` `f64`

Sized by width, like C. `i32` is **not** always 32 bits on the wire: the
narrowest type a kernel declares is the narrowest type it may exchange with the
host.

### 2.2 Vectors

```
vec2<f32>  a;
vec4<f32>  rgba;
vec3<i32>  cell;
vec4<u8>   packed;
```

Sugar, for people with muscle memory: `f32x2` `f32x3` `f32x4` `u8x4` `i32x3`.

Vectors are first-class values, not decoration: they add, compare, splat,
conjugate, and take a lane.

```
vec4<f32> v = (1.0f, 2.0f, 3.0f, 4.0f);   // constructor from components
vec3<i32> c = (x, y, z);
vec4<f32> s = splat<f32>(2.0f);            // (2,2,2,2)
```

### 2.3 Matrices

```
mat<f32, 3, 3> m;      // sugar: f32x3x3
mat<f32, 4, 4> t;
```

Row-major. Column-major is `.C()`: `m.C()`.

```
m = m * t;                    // matrix product
m = m * splat<f32>(2.0f);     // scales every element
v = m * v;                    // matrix * column vector
v = v * m;                    // row vector * matrix
```

A matrix and a vector are **different types**. CUDA allows a `float3*` where a
`float4*` is expected and warns; here it is a type error, because a `vec4` built
from a `vec3` is a *conversion with semantics*, and hiding that in a pointer type
is how silent corruption starts.

### 2.4 Arrays and views

```
array<f32>       v;          // runtime length, bounds-checked
array<f32, 1024> tile;        // compile-time length, fully checked
array<i32, 3, 3> grid;        // multidimensional
```

**Bounds-checked by default.** `v[i]` traps when `i` is out of range. This is the
single biggest difference from CUDA and it is deliberate: the overwhelming
majority of GPU bugs are an out-of-bounds read that corrupts a neighbouring
allocation and is diagnosed three weeks later in another module. The check is a
compare and a predicate. When you genuinely know it is safe you say so:

```
global f32* restrict p = ...;   // unchecked, and the compiler may assume it
```

`restrict` is the escape hatch, it is spelled out, and it is the only way to opt
out.

### 2.5 Opaque handles

```
buffer<f32>     tex;       // storage buffer
image2d<f32>    img;       // image, sampled or stored
sampler         samp;
```

---

## 3. Memory and address spaces

Qualifiers say where a pointer points. They are checked, not documentation.

```
global   device memory, visible to the host
local    block-shared memory, per block, explicit and fast
constant read-only, cached like a constant
private thread-local
```

```
kernel void k(global f32* out, local f32* tile, const f32* cst) { }
```

A `global` pointer that is dereferenced inside a branch taken by only some threads
is exactly the divergence hazard it is in CUDA. The language does not pretend
otherwise; see §10.

---

## 4. Kernels

```
kernel void name(params) { }
```

```
kernel void saxpy(int n, global array<f32> x, global array<f32> y, f32 a) {
    int i = global_id();
    if (i >= n) return;
    y[i] = a * x[i] + y[i];
}
```

Exportable, so a host can dispatch it:

```
export kernel void saxpy(int n, global array<f32> x, global array<f32> y, f32 a);
```

Attributes go on the declaration:

```
__launch_bounds__(256) __fast_math__
kernel void saxpy(...) { }
```

---

## 5. Device functions

```
device f32 energy(f32 v) {
    return v * v;
}

inline device f32 clamp01(f32 v) {
    return clamp(v, 0.0f, 1.0f);
}
```

`device` is not `__device__`. `inline` is not `__forceinline__`; use `always_inline`.

---

## 6. The execution model

```
global_id()      thread index over the whole grid          uint3
global_dim()     total threads over the whole grid         uint3
block_id()       which block                              uint3
block_dim()      threads per block                        uint3
local_id()       thread index inside the block             uint3
thread_id()      same as local_id(); the CUDA spelling
lane_id()        thread index inside the warp              int
warp_size()      32                                       int
block_count()    number of blocks                          uint3
```

Scalar forms where a scalar is what you want:

```
int gid = global_id().x;
```

CUDA makes you spell `.x` and separately hand out `blockIdx.x * blockDim.x +
threadIdx.x`. Here `global_id()` is the whole computation, which is the single
most common line in GPU code and should not be a line.

---

## 7. Launch

The dispatch configuration is an argument list, so it is typed, checkable, and
can be built at run time:

```
launch saxpy (grid(n/256, 1, 1), block(256, 1, 1), shmem(0)) (n, a, x, y);
```

```
launch matmul (grid(M/16, N/16, 1), block(16, 16, 1), shmem(0)) (M, N, K, A, B, C);
```

Every field defaults: `grid(1,1,1)`, `block(1,1,1)`, `shmem(0)`.

A launch returns a `Status`, never nothing:

```
Status s = launch saxpy (grid(n/256,1,1), block(256,1,1)) (n, a, x, y);
if (s != SC_OK) report(s);
```

| status | meaning |
|---|---|
| `SC_OK` | dispatched |
| `SC_INVALID_WORKGROUP` | block dims outside the device's limit |
| `SC_TOO_MANY_ARGS` | argument list larger than the device allows |
| `SC_OUT_OF_MEMORY` | the driver could not provide scratch space |
| `SC_NO_DEVICE` | no GPU |

Silently dropping a launch is CUDA's worst habit and it is not repeated here.

**Named constants** so a magic number in a launch is not a magic number:

```
const int BLOCK = 256;
launch saxpy (grid(n/BLOCK,1,1), block(BLOCK,1,1)) (n, a, x, y);
```

---

## 8. Control flow

Ordinary C:

```
for (int i = 0; i < n; i++) { }
while (cond) { }
if (c) { } else { }
switch (v) { case 0: break; default: break; }
break;  continue;  return;
```

**Bounded loops** — the loop count is known, so the compiler may unroll and
software-pipeline:

```
for_each (int i = 0; i < n; i += BLOCK) { }
```

**Lane predicates** — run a block of work across lanes without writing the
divergence dance:

```
if_any (global_id().x >= n) return;      // "did we have any work?"
```

---

## 9. Shared memory

Declared per launch, addressed per block, and the compiler will keep it in
registers when it can:

```
kernel void reduce(local f32* tile, global array<f32> out, int n) {
    int t = thread_id();
    tile[t] = load(t);
    barrier();
    for (int s = block_dim().x / 2; s > 0; s >>= 1) {
        if (t < s) tile[t] += tile[t + s];
        barrier();
    }
    if (t == 0) out[block_id().x] = tile[0];
}
```

Compile-time-sized, so the bounds are free:

```
kernel void histogram(local i32[256] buckets, global u8 px, int n) { }
```

`barrier()` is `__syncthreads()`: all non-exited threads in the block arrive. It
is a real barrier, not a hint.

Async copy, overlapped with compute:

```
copy_async(&tile[i], &src[i], 16);      // device -> shared
tile_ready();
```

---

## 10. Warps

```
lane_id()                   // 0..warp_size()-1
warp_size()                 // 32
elect()                     // bool: exactly one lane true
ballot(pred)                // u32 mask of the lanes where pred held
any(pred)  all(pred)        // warp-aggregated predicates

shfl_down(v, delta)         // shift lanes down
shfl_xor(v, mask)           // butterfly
shfl_select(mask, a, b)     // per-lane select

fma_reconverge(f)           // reduce across the warp, all lanes get the result
```

`fma_reconverger` is the one CUDA forces you to write by hand in every shader
that reduces: `__shfl_down_sync` five times, with the mask, then a broadcast.

---

## 11. Atomics

```
atomic_add(p, v)        atomic_sub(p, v)
atomic_min(p, v)        atomic_max(p, v)
atomic_and(p, v)        atomic_or(p, v)   atomic_xor(p, v)
atomic_exch(p, v)       returns the old value
atomic_cas(p, expect, desired) -> old
atomic_load(p)          atomic_store(p, v)
```

Every one returns the **previous** value. CUDA's `atomicAdd(p, v)` returning
`void` for most types is a legacy of the 32-bit-only days; here there is one
signature and it always answers.

On `global` or `local` pointers. Anywhere else is a compile error, not a runtime
fault.

---

## 12. Math

Standard names, `f32`/`f64` inferred:

```
sqrt  rsqrt  abs  floor  ceil  round  trunc  fract  sign
min   max    clamp  mix  step  smoothstep
pow   exp    exp2  log   log2  log10  fma
sin   cos    tan   asin  acos  atan  atan2
sinh  cosh   tanh
isnan isinf  isfinite
rcp   (fast reciprocal)
```

Matrix and geometric:

```
transpose(m)  inverse(m)  determinant(m)
normalize(v)  dot(a, b)  cross(a, b)  reflect(v, n)  length(v)  distance(a, b)
```

Interleaved helpers, because access patterns are the whole game:

```
vec4<T> load_interleaved(global T* p, int stride);
void     store_interleaved(vec4<T> v, global T* p, int stride);
```

Textures:

```
texel_fetch(tex, coord, lod)
sample(samp, tex, uv)
```

---

## 13. Literals

```
1        1.0f     1.0      1u       1l
(1, 2, 3, 4)                      // vec4<i32>
(1.0f, 2.0f)                     // vec2<f32>
(1.0f, 2.0f, 3.0f, 4.0f)         // vec4<f32>
x                        // scalar swizzle from a vector
```

Swizzles, all of them:

```
v.xy  v.zyx  v.wzyx
v.lo  v.hi  v.even()  v.odd()  v.pad()
v[0]  v[2]
v.swizzle(0, 2, 1)      // runtime permutation, a register shuffle
```

---

## 14. Templates

Shared memory tiles and anything else whose size is a compile-time constant:

```
template<int TILE>
kernel void tiled_mul(global array<f32> A, global array<f32> B, global array<f32> C, int n) {
    local f32[TILE * TILE] as;
    local f32[TILE * TILE] bs;
    ...
}
```

```
launch tiled_mul<64> (grid(n/64,1,1), block(16,16,1)) (A, B, C, n);
```

---

## 15. Modules

```
import libm.sc;             // brings in its kernels and device functions
import libm.sc as linalg;   // or namespaced
```

Compile to an object, link to a module, load:

```
scc -c demo.sc -o demo.spv
sc-link demo.spv libm.spv -o demo.scx
```

A `.scx` is what the driver loads. It carries the SPIR-V, the export table, the
kernel metadata (block limits, shared-memory cost, register estimate) and the
constant bank.

---

## 16. Attributes

```
__launch_bounds__(max_threads, min_blocks)
__maxrregcount__(n)
__fast_math__
__noinline__  __always_inline__
__assume_aligned__(ptr, 16)
__unroll__(n)  __unroll__
__restrict__
__constant__(global const f32 lut[256])   // put this in the constant bank
```

---

## 17. Worked example: tiled matrix multiply

```
const int TILE = 16;

kernel void matmul(int M, int N, int K,
                   global array<f32> A,
                   global array<f32> B,
                   global array<f32> C) {

    local f32[TILE][TILE] as;
    local f32[TILE][TILE] bs;

    int tx = thread_id().x;
    int ty = thread_id().y;
    int bx = block_id().x;
    int by = block_id().y;

    f32 sum = 0.0f;

    for_each (int t = 0; t < K; t += TILE) {
        as[ty][tx] = load_or_zero(A, (by * TILE + ty) * K + t + tx, K);
        bs[ty][tx] = load_or_zero(B, (t + ty) * N + bx * TILE + tx, N);
        barrier();

        for (int i = 0; i < TILE; i++)
            sum = fma(as[ty][i], bs[i][tx], sum);

        barrier();
    }

    C[(by * TILE + ty) * N + bx * TILE + tx] = sum;
}

launch matmul (grid(M/TILE, N/TILE, 1), block(TILE, TILE, 1)) (M, N, K, A, B, C);
```

That is the whole language surface used by the canonical GPU benchmark: a kernel
declaration, shared arrays, a barrier, a fused multiply-add, a bounded loop, a
bounds-checked load with an explicit zero-fill, and a typed launch.

---

## 18. What this deliberately does not have

- **No CPU fallback.** A kernel that cannot run on the GPU does not run.
- **No device-side dynamic allocation.** Same as CUDA: it destroys the
  occupancy model and nothing legitimate needs it.
- **No exceptions, no RTTI.** The GPU has no unwinder.
- **No recursion.** The hardware has no stack.
- **No implicit `this`.** `this` in a kernel is a bug waiting for divergence.

---

## 19. Where it is better than CUDA, in one list

| CUDA | StrangeCompute | why it matters |
|---|---|---|
| `blockIdx.x*blockDim.x+threadIdx.x` | `global_id()` | the most-written line in GPU code |
| unchecked `p[i]` | checked, opt out with `restrict` | OOB is the top source of silent corruption |
| 5 manual `__shfl_down_sync` to reduce | `fma_reconverge(f)` | reduction is unavoidable, so make it one call |
| `atomicAdd` returns `void` for most types | every atomic returns the old value | one signature, always answers |
| `float3` aliases `float4` silently | distinct types | layout bugs become type errors |
| `d_atomicAdd(a,b,c,d)` for vector atomics | vector types atomic directly | |
| launch errors are dropped | `Status` from every launch | a dropped launch is invisible today |
| `shmem = int` | `shmem(n)` | units are not guesswork |
| hand-rolled unrolling | `for_each`, `__unroll__` | the compiler needs to know it's bounded |
| `__CUDA_ARCH__` macros | none needed | target is the GPU, so say so |

---

## 20. Build order, if this gets built

1. **Front end** — lexer, parser, types, templates. Enough to reject bad programs.
2. **Lowering to SPIR-V** for the subset above, with the compiler claiming no
   more than it implements. Refusing an unsupported construct loudly beats
   miscompiling it.
3. **Runtime driver** — a `.scx` loader over the existing virtio/vulkan path.
   `kernel/lib/virtio/` already carries a working controlq round trip and a real
   virgl context; that is where `ATTACH_BACKING` and `SUBMIT_3D` live.
4. **Shared-memory allocation** and the per-block scratch the driver has to hand
   out for `local`.
5. **Bounds checking** — cheap first, so it is on from day one rather than
   retrofitted after the first silent corruption.

Step 3 has real groundwork already: the transport, the virtqueue, the context
and `SUBMIT_3D` are all verified working. Step 5 has none, and is listed last
only because it is a register and a predicate, not because it is optional.