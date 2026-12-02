# sc — StrangeCompute

Two files, like Vulkan.

    saxpy.sc   the GPU half.  C with __global__/threadIdx/__shared__.
               Compiled ahead of time to gfx803/saxpy.hsaco.
    host.c     the CPU half.  Ordinary C, links -lscir like -lm.

## Run it

    cd ~/strangeos/sc
    make
    sudo make run

That is the whole thing. If `sudo make run` works and plain `make run` does
not, the library is correct and amdkfd is simply refusing a device context
to an unprivileged process.

## What is verified

    make            builds clean
    saxpy.sc        ->  1232-byte code object, 16 GCN instructions
    host            links, and runs

`build-kernel.sh` will print the GCN assembly if you want to look:

    /opt/rocm/llvm/bin/llvm-objdump -d gfx803/saxpy.hsaco | grep -E '^\s+[sv]_'

## Where it stops

`scirCreate()` -> `KFD CREATE_QUEUE` -> `ESRCH`.

    GET_VERSION, ACQUIRE_VM   succeed on the same fd
    CREATE_QUEUE              ESRCH, every field combination
    mmap /dev/kfd             ENODEV

The mmap one says it plainly: there is no GPU in this process's aperture.
Not a bad argument, a refusal.

## Files

    scir.h          the entire host-facing API
    scir.c          the library. /dev/kfd, no ROCm in the path.
    host.c          the CPU file
    saxpy.sc        the GPU file
    build-kernel.sh .sc -> LLVM IR -> GCN ISA -> .hsaco
    Makefile
    q5.c            the raw ioctl, kept as the record of where it stops

## Why no ROCm

    rocm_agent_enumerator -> gfx803
    hipGetDeviceCount     -> "no ROCm-capable device is detected"

ROCm 7.2's ISA floor is gfx900s. The RX 580 is gfx803. That gate lives in
ROCm's runtime, not the kernel, which is why `llc` compiles gfx803 happily
and the runtime has to be our own.
