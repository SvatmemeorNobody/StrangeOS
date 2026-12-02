# SCIR — the StrangeOS Compute IR

**Status: design. No compiler, no driver, no runtime.**

`sc` (source, `STRANGECOMPUTE.md`) → `scc` → **SCIR** (binary) → driver → GPU machine code.

SCIR is the interface between the compiler and the driver. Everything above it is
a compiler problem; everything below it is a driver problem; this document is
about the boundary, because a wrong boundary costs both.

We are deliberately **not** emitting SPIR-V. SPIR-V is well specified and has
excellent tooling, but its shape is dictated by Vulkan — descriptor sets, its
particular memory model, its capability list — and a standalone SM that emits
someone else's SM is not a standalone SM. What we take from SPIR-V is the set of
decisions it got *right*, listed at the end with the reasoning, so the borrowing
is explicit rather than accidental.

---

## 1. The four decisions everything else follows from

**1. SSA form.** Every value is produced exactly once. This is what makes
`loop` fusion, dead-code elimination and common-subexpression elimination
possible before anyone has looked at the hardware.

**2. Structured control flow, and no φ nodes.** A function is a sequence of
blocks; each block ends in exactly one terminator (`br`, `cond_br`, `ret`).
Values that cross a back edge live in memory, not in a φ.

This is the decision that matters most, and it is the one a GPU driver will
thank us for. φ nodes require a register allocator to insert copies on every
edge, and a GPU cannot afford a register allocator at dispatch time. Structured
blocks map directly onto real branches, and a block's live-in set is decided
once, when the block is laid out, not on every traversal.

The cost is real and worth stating: the compiler has to spill a cross-iteration
value to memory to express a loop. That is a `local` store and a `local` load in
practice, and hardware scratch makes it nearly free.

**3. SIMT, not SIMD.** Instructions are *scalar*. Divergence is an execution
mask on each instruction, not a vector of lanes.

Emitting `f32 x4` and hoping the hardware cooperates is how a compiler ends up
producing four times the code with no four times the work. Modern GPUs execute a
warp in lockstep; a scalar instruction with a mask is what they actually
consume. The compiler widens where it is profitable — vectorised loads, packed
math — but the *semantics* are scalar and the driver never has to reverse the
widening.

**4. Named memory spaces, checked.** Every pointer's storage class is in its
type. `ptr<local, f32>` and `ptr<global, f32>` are different types.

Aliasing on a GPU is a race, not a miscompile. If the IR says a load is from
`local` and the driver knows every `local` address in the workgroup, it can
prove the load cannot race with a `global` one. Inferred aliasing — the C
default — gives the driver nothing.

---

## 2. Binary format

A stream of 32-bit little-endian words. No byte alignment requirements, so a
producer on one machine and a consumer on another need no fixups; and it is
trivially streamable, which a loader wants when it is pulling a module off a
device.

```
+0   magic     u32  'SCIR' little-endian  (0x52494353)
+4   version   u32  major<<16 | minor
+8   flags     u32  bit0 = 64-bit pointers, bit1 = little-endian data
+12  words     u32  total length of the word stream that follows
+16  ...       words[]
```

A `.scir` file is this header followed by the word stream. The header is a fixed
16 bytes so a loader can reject a foreign file with four integer compares and
never touch the body.

Endianness is in `flags` even though everything here is little-endian, because
"we will add a big-endian target" is the kind of thing that costs a day if it is
not in byte 0.

---

## 3. Type system

Types are numbered. Every type is defined once and referenced by index
thereafter, so a module with 40,000 types still has one small type section.

### 3.1 Type opcodes

| opcode | operands | meaning |
|---|---|---|
| `TYPE_VOID` | — | the return type of a `void` function |
| `TYPE_BOOL` | — | 1 bit, stored as i32 in memory |
| `TYPE_INT` | width, signed | i8/i16/i32/i64, also u8/u16/u32/u64 |
| `TYPE_FLOAT` | width | f16/f32/f64 |
| `TYPE_VECTOR` | elem, count | 2..4 |
| `TYPE_MATRIX` | elem, rows, cols | elem is float only |
| `TYPE_PTR` | space, pointee | **space is mandatory** |
| `TYPE_FUNC` | ret, params… | |
| `TYPE_STRUCT` | members… | for uniform blocks |

### 3.2 Memory spaces

Not a hint. The space is part of the pointer type and the driver rejects a
module it does not implement.

| space | name | scope | notes |
|---|---|---|---|
| 0 | `private` | one thread | the default for a non-address-taken local |
| 1 | `local` | one block | backed by hardware scratch; size is in the entry record |
| 2 | `global` | whole dispatch | read-write |
| 3 | `constant` | whole dispatch | read-only, driver may use the constant cache |
| 4 | `uniform` | whole dispatch | laid out by the host's rules, not ours |
| 5 | `storage` | whole dispatch | a named buffer binding |

A driver that does not implement `local` refuses the module. A driver that
cannot do `storage` barriers refuses the module. Neither has to silently
miscompile.

---

## 4. Instructions

Every instruction is:

```
[opcode:u16] [result_type:u16] [result_id:u32] [operands: u32 …]
```

`result_type` and `result_id` are `0` for a void instruction. Operands are
32-bit words; a 64-bit value is two words, little-endian, low first — so nothing
is ever unaligned.

This shape is one sentence to describe and one loop to write. The alternative,
a tagged byte stream with variable-length operands, saves nothing worth a byte
and costs a second parser in the loader.

### 4.1 Opcode ranges

| range | group |
|---|---|
| `0x0000–0x0FFF` | constants, types, declarations |
| `0x1000–0x1FFF` | arithmetic and comparison |
| `0x2000–0x2FFF` | memory |
| `0x3000–0x3FFF` | control flow |
| `0x4000–0x4FFF` | synchronisation |
| `0x5000–0x5FFF` | atomics |
| `0x6000–0x6FFF` | image and texture |
| `0x7000–0x7FFF` | builtins and derivatives |

Ranges rather than a flat list, so a driver can reject a group it has not
implemented in one comparison instead of walking a table.

---

## 5. The instruction set

Named for what they do. Only the ones whose *form* carries a decision are
listed individually; the rest is arithmetic you would write down anyway.

### 5.1 Constants and declarations

```
CONST_TRUE, CONST_FALSE
CONST_INT    <type> <id> <words…>       the literal, in the type's width
CONST_FLOAT  <type> <id> <words…>       IEEE-754 bits, always; the IR has no
                                        decimal literals
VAR         <ptr_type> <id> <space>    a slot in the given space
FUNCTION    <func_type> <id>            declared, defined by a block list
ENTRY       <func_type> <id> <local_bytes> <workgroup x,y,z> <grid_allowed>
```

`CONST_FLOAT` takes **bits, never digits**. A decimal literal in a binary format
is a rounding decision that has to be made once, in the compiler, by a rule
whoever wrote the parser invents later. The source owns it.

`ENTRY`'s `local_bytes` is the block's shared-memory requirement. The driver
allocates it from hardware scratch and can refuse a module that asks for more
than the device has — which is why it is in the header of the function and not
inferred.

### 5.2 Arithmetic

Scalar, with an execution mask (see decision 3):

```
IADD ISUB IMUL IDIV IREM        UNEG
FADD FSUB FMUL FDIV FREM        FNEG
FMA                            three operands: a*b + c, one rounding
FMIN FMAX                      quiet NaN propagation left to the driver
FABS FSIGN FCOPYSIGN
IADD_CARRY ISUB_BORROW         carry out, for wide-integer work
FMOD                           IEEE remainder, unlike FREM
SHL SHR SAR                     logical and arithmetic, integer only
BITCAST                        same bits, different type; the only way across
```

`BITCAST` is the *only* instruction that changes a value's type. There is no
implicit integer↔float conversion in the IR. The source has `as`, `f32(x)` and
so on, and the compiler emits exactly one of `BITCAST` or a real conversion —
so "what happened to this value" is always a single instruction in the dump.

### 5.3 Comparison — results are `bool`, and are real values

```
IEQ INE IULT IULE IGTR IGE
FEQ FNE FLT FLE FGT FGE FORD FUNORD
```

A comparison produces a `bool` in `private` space, usable by `cond_br`, by
`select`, and by arithmetic on `bool`. Not a flag in a status register, which is
what the alternative forces and is why every GPU language grows a select anyway.

### 5.4 Memory

```
LOAD       <ptr> <ptr_value> <align:u8> <volatile:u8>
STORE      <ptr> <ptr_value> <align:u8> <volatile:u8>
PTR_ADD    <ptr> <ptr_value> <int_offset>
PTR_DIFF   <int> <ptr_a> <ptr_b>          requires the same space
ATOMIC_*   see 5.7
```

`LOAD` and `STORE` take the **pointer type as the result type and the pointer
value as an operand**, not the other way round. A `LOAD` of a `ptr<local, f32>`
therefore cannot be typed as a `LOAD` of a `ptr<global, f32>`, because the type
is right there in the instruction and there is nowhere to hide the difference.

`align` is explicit because a driver emits different code for a 4-byte and a
16-byte load, and inferring it is guessing.

`volatile` is explicit and defaults to false, and it means memory-order, not
"the compiler may not cache it". See §8.

### 5.5 Control flow

```
LABEL     <block_id>
BR        <block_id>
COND_BR   <bool> <true_block> <false_block>
RET       [value]
UNREACHABLE
```

`COND_BR`'s condition is a value, not a mask — `bool` (§5.3) — so divergence is
*derived* by the driver from which side each lane took, and the IR never has to
say "half the warp is here". That derivation is the driver's whole job and the
reason it needs structured blocks.

### 5.6 Synchronisation

```
BARRIER              local only: every non-exited thread in the block arrives
MEMORY_BARRIER       <space>  orders accesses in one space
WARP_BARRIER         every lane in the warp
BALLOT       <bool> -> u32
ANY  ALL     <bool> -> bool
SHFL         <T> <value> <src_lane|delta|mask> <mode>   from another lane
```

`BARRIER` takes no operands because there is exactly one correct meaning:
`private`-only, whole-block, no return value. Every parameter a barrier has ever
had in a real API (`barrier(id)`, `barrier(local_size)`, `barrier(global_size)`)
is a bug in the API, because the answer to all of them is "the whole workgroup".

Note what is *not* here: no `cooperative_groups::sync`, no partial barrier, no
arrival count. There is no hardware for it and there never will be on a GPU that
has a fixed set of lanes.

### 5.7 Atomics

```
ATOMIC_LOAD   <T> <ptr> <order> -> T
ATOMIC_STORE  <ptr> <value> <order>
ATOMIC_ADD / SUB / AND / OR / XOR / MIN / MAX
ATOMIC_EXCH   <T> <ptr> <value> <order> -> T      old value
ATOMIC_CAS    <T> <ptr> <expect> <desired> <order> -> T
```

Every one returns the **old** value, including `ADD`. There is no `void` variant
and there is no second signature for 64-bit. An atomic that cannot return its
old value does not exist in this IR.

`order` is one of `relaxed`, `acquire`, `release`, `acq_rel`, `seq_cst`, and the
default is `seq_cst` — the *safe* default, so a compiler that forgets to be
specific produces correct code rather than a race.

---

## 6. Modules

```
+0   magic/version/flags header (16 bytes)
+16  types section
+16+ entry section          entry points, workgroup dims, local_bytes
    function section        the instruction stream
    name section            NUL-terminated, referenced by offset
    capability section      what this module requires of a driver
```

The capability section is a list of `(capability_id, version)` pairs. A driver
reads it first and refuses the whole module before executing a single
instruction, so an unsupported feature is a clear error at load rather than a
miscompile on a cold path three dispatches later.

```
CAP_STORAGE_BUFFERS   CAP_LOCAL_MEMORY     CAP_BARRIERS
CAP_ATOMIC64          CAP_F16              CAP_MATRIX
CAP_IMAGES            CAP_FLOAT64          CAP_DYNAMIC_LOOP
```

`CAP_DYNAMIC_LOOP` is the interesting one: a module that was fully unrolled
does not need it, and refusing it lets a driver without loops-in-hardware load
the module anyway.

---

## 7. A worked example

```c
kernel void saxpy(int n, global array<f32> x, global array<f32> y, f32 a) {
    int i = global_id();
    if (i >= n) return;
    y[i] = a * x[i] + y[i];
}
```

Becomes, in outline (not word-for-word — the point is the shape):

```
ENTRY f32            @main      local=0    workgroup=(256,1,1)
  PARAM n            i32            private          ; kernel argument
  PARAM x            ptr<global,f32>  private
  PARAM y            ptr<global,f32>  private
  PARAM a            f32             private

BLOCK b0
  %i1  = GLOBAL_ID_X
  %c1  = IULT        %i1  %n
  COND_BR            %c1  b_body  b_exit

BLOCK b_body
  %p1  = PTR_ADD     %x  %i1
  %p2  = PTR_ADD     %y  %i1
  %v1  = LOAD        %p1  align=4
  %v2  = LOAD        %p2  align=4
  %v3  = FMUL        %a  %v1
  %v4  = FADD        %v3  %v2
  STORE              %p2  %v4  align=4
  BR                 b_exit

BLOCK b_exit
  RET
```

What a reader gets from this that they would not get from C:

- `global_id()` became `GLOBAL_ID_X`, and **the driver knows this lane is one of
  256**, so `b_body` is a 256-wide region and the divergence in `COND_BR` is the
  difference between the workgroup bound and `n`.
- `%p1` is `ptr<global, f32>` and `%p1` for `x` and `y` are the same type, so the
  two loads cannot be reordered across a `local` barrier by anyone.
- There are no φ nodes, so `b_exit` has no incoming copies to insert.
- `FADD` after `FMUL` is two roundings; the compiler emitted no `FMA` because the
  source did not ask and the IR does not fuse. **Fusing is a driver or a
  post-pass decision, made explicitly**, and the dump above shows the source's
  arithmetic exactly.

---

## 8. Memory ordering

Three levels, named, and the default is the strongest.

| level | IR | cost |
|---|---|---|
| `relaxed` | atomic with no ordering | a plain atomic |
| `acquire`/`release` | one atomic, one direction | a fence on the other side |
| `seq_cst` | the default | a full fence |

Plus one non-atomic ordering primitive, because non-atomic cross-workgroup
communication is real and the usual way to do it is a lie:

```
MEMORY_BARRIER <space>        orders every access in `space` issued before it
```

`volatile` in `LOAD`/`STORE` is `relaxed` on the hardware and *nothing else*. It
is not "the compiler may not cache this", because that is a compiler question the
source cannot answer and a hardware question the hardware cannot. If someone
wants a release store, they write `ATOMIC_STORE … release`.

---

## 9. What the driver must provide

The interface's other half. A driver implements:

```
scir_info()                 -> word size, version, capability ids it has
scir_validate(module)       -> 0 or a reason, no side effects
scir_lower(module, target)  -> a pipeline object, or refuse
scir_bind(pipeline, binding)-> attach a buffer / image / sampler
scir_dispatch(p, grid, block)-> run
```

`scir_validate` is the one that matters and the one most systems get wrong. It
must be total — every module either passes or is refused with a reason that
names the instruction. A module that validates and then faults on a cold path is
worse than one that never loaded, because the failure is now intermittent and
attributable to the data.

The driver is also where divergence, local-memory allocation, barrier lowering
and (if it wants) FMA contraction happen. **All four are the driver's business
and none of them appear in the IR.** That is the boundary working.

---

## 10. What was borrowed from SPIR-V, and why

Stated so the borrowing is a decision rather than a habit.

| taken | why |
|---|---|
| word stream, not a tagged byte stream | trivially streamable, no alignment rules, one loop to parse |
| named storage classes on every pointer | aliasing is a race on a GPU; inference gives the driver nothing |
| explicit `align` on memory ops | the driver emits different code for 4 vs 16 bytes |
| capability negotiation up front | refuse the module, don't miscompile it |
| one opcode for each arithmetic op | no fused-multiply-add in the source IR; contraction is an explicit driver decision |
| `bool` as a real value, not a flag | `select` falls out for free instead of being invented per language |

Deliberately **not** taken:

| rejected | why |
|---|---|
| descriptors, descriptor sets, push constants | a Vulkan concept; our host binds named buffers |
| the SPIR-V capability *list* | it encodes Vulkan's feature matrix, not a GPU's |
| `OpKill`, `OpTerminateInvocation` | no hardware; a termination mask is an exit edge |
| implicit 64-bit via capability-only mode | two module shapes is one too many for a system with one target |

---

## 11. Build order

1. **The IR definition** — this document, plus a header and an opcode enum.
   Nothing else can start without it, and it is cheap.
2. **`sccir_dump`** — read a module and print it. It is a hundred lines and it
   is the only way any of the rest can be checked, because an IR you cannot read
   is an IR you cannot debug.
3. **Front end for a subset** — types, kernels, straight-line arithmetic, one
   memory op. Enough to emit a valid module.
4. **Driver-side validation** — `scir_validate` on real modules. The two halves
   are only useful together, and validating against your own emitter proves
   nothing, so this needs modules the compiler did not produce.
5. **The rest of the front end** — control flow, vectors, matrices, templates.
6. **A driver**, against whatever device the tree can actually reach.

Steps 1–4 are unblocked. Step 5 is mechanical. Step 6 is the one with the
`virgl_hw.h` problem sitting behind it, and it is not an IR problem.