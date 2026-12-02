# StrangeOS — agent briefing

Read this before touching anything. It is the shared context for humans and
sub-agents working on this repo. **If you change something, update this file.**

Then read the other two, in this order:

- **`STATE.md`** — what is done, what is open, corrections to bad claims
- **`COMM.md`** — who owns which files, and what other agents already reported

Do your scratch work and experiments in **`~/agents/strangeos/`**, never in the
repo. It deliberately sits outside `/home/nik/strangeos` so it cannot be
accidentally committed, and outside `/tmp` because **`/tmp` gets wiped** — a
server restart once destroyed the ring 3 audit and handoff outright. Boot logs
(`g.log`, `g.sock`) go there too.

---

## 1. What this is

A hobby 64-bit **UEFI-standalone** OS for x86_64. Not a Linux, not a bootloader
OS — it calls `ExitBootServices` early and owns the machine from there. Boots
itself from a FAT32 disk image under OVMF.

There is a matching web backend (`strangeos-server/`, Cloudflare Workers) and a
client app in the kernel that talks to it. **Out of scope unless asked.**

- `boot/boot.asm` — 19 lines, EFI entry, calls `kernel_main`
- `kernel/` — everything: drivers, memory, scheduler, drivers, GUI, apps
- `userland/` — a `.self` executable toolchain + libc
- `BearSSL/` — vendored upstream TLS. **Do not read or edit.**
- `kernel/net/tls/bearssl/` — second vendored copy. **Do not read or edit.**

## 2. Build / run / test

```bash
make                 # kernel + userland + disk.img  (see makefile for layout)
make clean
```

Headless boot capture — **the single most useful debugging tool here**, because
the kernel mirrors its whole console to COM1:

```bash
make clean check          # build + boot + drive via QEMU monitor + assert
make recheck LOG=/tmp/x.log   # re-assert against a log you already captured
```

`check.zsh` is the automated end-to-end harness: it builds, boots headless,
drives the GUI through the QEMU monitor `sendkey`, and asserts on the COM1 log.
Use it instead of eyeballing the screen. To capture a log by hand:

```bash
rm -f /tmp/os.log
(timeout -s KILL 30 qemu-system-x86_64 -enable-kvm -m 4G -display none \
  -serial file:/tmp/os.log -netdev user,id=net0 -device e1000,netdev=net0 \
  -drive if=pflash,format=raw,file=ovmf/OVMF_CODE.fd,readonly=on \
  -drive if=pflash,format=raw,file=ovmf/OVMF_VARS.fd \
  -drive file=disk.img,format=raw,if=ide >/dev/null 2>&1)
tr -d '\r' < /tmp/os.log
```

A healthy boot ends with `launching desktop...`. Full expected sequence is in
§5. Note `make StrangeOS.efi` alone does **not** refresh the copy inside
`disk.img` — stage it with `mcopy -o -i disk.img` or just run full `make`.

## 3. Traps — these will waste your time

0. **Do not use `check.zsh` / the QEMU monitor harness for `.self` work — use
   `~/agents/strangeos/autorun.zsh <name>`.** Stage `AUTORUN.SELF` in the image
   root, boot, read the log. No monitor, no `sendkey`, no timing assumptions.
   The old harness's worst failure was silent: it left an empty or *stale*
   serial log, so a run that never happened read as a pass. The autorun hook in
   `kernel.c` brackets its output with `=== autorun: begin/end ===`, so "never
   ran" and "ran and printed nothing" are different strings. A probe that blocks
   (e.g. `wait_key()`) hangs the pre-desktop boot — exit via `prog_exit()`.
1. **`pkill -f qemu-system-x86_64` kills your own shell.** The pattern appears
   in the calling command line. Always use `pkill -9 -f 'qemu-syste[m]-x86_64'`.
2. **Leftover QEMU holds `disk.img`** → `Failed to get "write" lock`. Kill first
   with the self-excluding pattern above.
3. **`make` recreates `disk.img` from scratch** (`makefile`: `dd` + `mkfs.fat`).
   Every relink wipes user data on the image. Files must live in the repo, not
   on the image.
4. `netcfg_load()` only ever searches the **root** directory, despite taking a
   path argument. `/sdata/network.conf` in the makefile sense is really
   `./network.conf` in the root.
5. `userland/make` deletes its intermediates (`hello.o`, `hello.elf`). To
   inspect a build, compile manually.
6. **Never put `pkill` and the `qemu-system-x86_64 ...` invocation in one shell
   command.** Trap 1's bracket trick stops the *regex* matching itself, but the
   same command string contains a literal `qemu-system-x86_64`, so `pkill`
   matches its own shell and kills it. The `rm` of the log never runs, QEMU never
   starts, and **you read the previous run's log without noticing** — six
   consecutive bring-up iterations were lost to a stale capture this way. Run
   `pkill` and the boot as separate commands, and check
   `stat -c%y ~/agents/strangeos/g.log` before believing what is in it.
7. `fbcon_puts()` draws into the GUI back buffer and reaches COM1 only
   indirectly at flush time. `fbcon_dbg()` writes straight to COM1. Use
   `fbcon_dbg()` for bring-up diagnostics.

## 4. The one convention that bites everyone

**IP addresses are stored LSB-first** — `a.b.c.d` is
`(a) | (b<<8) | (c<<16) | (d<<24)`. See `NET_FALLBACK_IP` in `net/net.h`
(= 10.0.2.15). Ports use `HTONS`. Three sites already got this backwards and
were fixed; if you touch IP parsing or printing, check which order you used.

Related: `net/net.c` has **one global `TcpConn`** and `net_tcp_connect()`
returns `0` on success, not a handle. Single-connection only, by design for now.

## 5. Current state (verified 2026-10-04)

### The kernel debugger (`kernel/lib/dbg/`)

Built this session, because `rip=0x40000b70` and `puts REJECT` were not
diagnostics. `fbcon_dbg()`/COM1 only, never the framebuffer — a dump that
depends on the thing that just crashed is not a dump.

- `dbg_dump_regs(ctx)` — all 16 GPRs, CR0/2/3/4, EFER+NX, and the full
  RFLAGS via `pushfq`/`popq` (the low byte alone drops the arithmetic bits that
  make a fault readable). EFER comes from `rdmsr`, **not** `movq %efer` — that
  register name is not in the MSVC target's assembler set. **A literal `%` in an
  AT&T asm string is `%%`**; a single `%` makes the assembler read `%rax` as an
  operand specifier and the whole statement fails to parse.
- `dbg_sym(addr)` → `name+0xNN`. `tools/mksyms.py` turns `kernel.map` into a
  table the kernel carries. **lld strips symbols out of a `.efi`**, so
  `llvm-nm StrangeOS.efi` says "no symbols" — `-Map:kernel.map` on the same link
  is the workaround. Three things this has to get right:
  - The table is an *input to the very link that produced the map*, so `make`
    links, generates, links, and regenerates until the file stops changing.
    `tools/mksyms.py` pads to **fixed** sizes (4096 entries / 64 KB of names) so
    the iterations converge instead of shifting every data address forever. A
    `--bootstrap` empty table exists for the first link, at the same size.
  - RVAs are relative to the linker's preferred base (`0x140000000`), and lld
    relocates. `dbg_sym_anchor("kernel_main", &kernel_main)` establishes the
    delta once at boot; `dbg_sym_status()` then **resolves `kernel_main`'s own
    address and asserts it gets `kernel_main` back** — a wrong delta is
    indistinguishable from no symbolisation once you are reading a real fault.
  - Which symbols the table *shifts*: only `.data`/`.bss`, because `dbg_syms.o`
    is last in the link. Use the map's per-symbol `SSSS:` section number — the
    section **header** offsets (`0003:00000ab0`) are offsets *within* a section,
    not RVAs, and using one as a boundary lands inside `.text`.
  - An asm constraint string must sit **directly** against its parenthesised
    operand. Adjacent string-literal concatenation (`"..." "=r"(x)`) makes clang
    parse the whole thing as a function call.
- `dbg_note()` ring buffer (24×96, static, no allocation) dumped by
  `dbg_panic()`; `dbg_backtrace()` walks RBP, symbolized.
- `ptr_reject()` in `self.c` replaced the bare word `REJECT` with the address,
  **both window bounds**, `prog_rsp`, and the resolved symbol.
- The kernel builds with **`-fno-omit-frame-pointer`**; without it backtraces
  cannot work and `-O2` discards RBP.
- `dbg_backtrace(0)` must mean "my own frame" via
  `__builtin_frame_address(0)`. A version that printed "no frame pointer" for
  the one case the function exists for was silently useless.

**Working, boot-to-desktop verified headlessly:**
`StrangeOS boot` → `mmap: captured` → `paging: enabled, CR3=...` →
`pmem: frame pool ready` → `pmem: selftest ok, 763821 frames, 2983MB from
0x1780000` → `self: syscall table read-only` → `=== POST-EBS ===` →
`heap: ready` → `sched: ready` → `test complete` → `tick`×30 / `nap`×5 →
`threads: alive` → `ata: detected` (QEMU HARDDISK) → `fat32: mounted`
(root has `EFI/` and `hello.self`) → `net: e1000 up` → `launching desktop...`

**Memory allocation: both allocators work.** The heap (`kernel/mem/heap.c`) is a
real first-fit allocator with coalescing, magic numbers and poison-based
double-free detection — not the bump allocator older notes described. The PMM
(`pmem_*` in `kernel/mem/paging.c`) is live and hands out 763,821 frames
(2983 MB) starting at `0x1780000`. `pmem_selftest()` runs at every boot and
proves three things: the pool does not overlap the page tables, 512 sequential
allocations are distinct and read back correctly, and the last frame of the
pool is writable. It is still a **bump** allocator — `pmem_free_frame()` is a
no-op. Nothing in the kernel consumes frames yet; the pool exists and is safe,
but there is no page cache or ring-3 page allocator on top of it yet.

**The memory map has a 48-byte stride, not 40.** `sizeof(EFI_MEMORY_DESCRIPTOR)`
is 40, but the map OVMF produced has 48-byte entries. Walking it at 40 lands
every second `Type` field on `0x00` or `0x0F` — neither is a valid
`EFI_MEMORY_TYPE` — and yields plausible-looking garbage: the pool "found" a
4803-page conventional region at `0xbd2c2000` that **contains CR3
(`0xbdcd1000`)**, i.e. the kernel's own page tables. Use `MMAP_DESC_SIZE` in
`paging.c` and `mmap_entry()`, never `sizeof`. Verify with a raw hex dump of the
buffer if a map ever looks wrong.

**Ring 3: the TSS loads and the gate installs — but no `.self` has run at CPL 3
yet.** Boot-verified:
`gdt: self-contained table active` → `self: ltr ok` →
`self: gates installed, vector 0x80 DPL 3 IST 0x01, user CS=0x001b SS=0x0023`,
and the desktop still comes up. Two bugs were the whole blocker, and **neither
was the firmware GDT** — the old note in `STATE.md` blaming it was wrong:

- **`put_tss_desc16()` in `gdt.c` wrote bytes 8-11 wrong.** Those are
  `base[63:32]`; the code wrote `base`, `base>>8`, `base>>16`, `base>>24`. It
  happened to land correctly for a TSS below 4 GB and duplicated the low half
  otherwise.
- **`SelfTss64` omitted the 8-byte reserved field at `0x1C`** that only exists
  in the 64-bit TSS, so all three ISTs sat 8 bytes low and `TSS.IST1` stayed 0.
  `sizeof` was still `0x68`, which is why a size `_Static_assert` never caught
  it — **assert on field offsets, not just size.**

`gdt_init()` (`kernel/cpu/gdt.c`) must stay **before `cpu_init()`** in
`kernel.c`: `idt.c` stamps gates with the live CS, so loading our own GDT first
is what makes every gate name `GDT_SEL_KCODE`. That is the whole of "relocating
the IDT".

Remaining, from an audit of the never-executed path: the syscall dispatch slot
check in `self.c:438` is inverted (every ring 3 syscall is a silent no-op) and
`run_stub.asm:201` restores RSP from the wrong stack slot. Details in
`~/agents/strangeos/` and `~/agents/strangeos/RING3_HANDOFF.md`.

**Network: works.** DNS + TCP + TLS (BearSSL, full root store) + HTTPS HTML
fetch against a real Cloudflare Worker were all confirmed working. Treat the net
stack as functional; the open items are latent defects, not observed failures.

**Audio: does not work, and is parked.** The Intel HDA driver finds the device
and `hda_play()`/`hda_tone()` are still stubs returning `-1`. Every codec verb
times out, so there has never been sound. The boot log now says
`hda: no codec responded, audio unavailable` instead of the false `codec up` it
used to print after a failed sanity check. Don't go looking for a playback bug —
there is no playback path. Ground truth and a **working reference
implementation** were in `/tmp/opencode/AUDIO_RESEARCH.md` and
`/tmp/opencode/qtest3.py` (the latter achieved real playback against QEMU).
**Both were destroyed when `/tmp` was wiped** — regenerate them before resuming
audio work. The one structural
difference worth trying first: the reference drives QEMU's `qtest` interface and
assigns the PCI BAR itself, whereas we boot through OVMF and inherit BAR
assignment — and both the AC'97 and HDA attempts failed in ways consistent with
firmware-assigned BARs not matching what the device models expect.

**Post-EBS memory is mostly `EfiLoaderCode`, not conventional.** On this
machine the single conventional region is only 18.7 MB and the page tables sit
inside it, so the pool has to come from the loader regions — 2.98 GB of
`EfiLoaderCode` at `0x1780000`, which ends just below the page tables and
touches nothing the kernel owns. `pmem_init()` therefore treats
`EfiConventionalMemory`, `EfiLoaderCode` and `EfiLoaderData` as reclaimable
(the UEFI spec only lends the loader regions to loaded images, and StrangeOS is
the only image left after EBS), and rejects any region that overlaps
`PMEM_FLOOR` (16 MB — kernel image, `.bss`, the 8 MB heap arena, boot stack,
framebuffer) or the page tables. ACPI reclaim and boot/runtime services regions
are correctly excluded.

**Fixed this session** (all boot-verified):
- No `sti` anywhere in the kernel → `IF` stayed 0 → `pit_ticks()` never advanced.
  Added `sti` after `pic_init()` in `kernel.c`.
- `thread_exit()` did `for(;;) hlt` when no thread was READY. Deadlocked
  whenever every other thread was merely BLOCKED. Now hlt-in-a-retry-loop.
- `thread_sleep_ms()` unconditionally set itself RUNNING after a yield that
  never switched, so sleeps were silent no-ops. Now idles out its deadline.
  (Those two were masked by a pathological 8.3 MB-per-character blit in fbcon.)
- `paging_protect_ro()` added (`paging.c`) — splits the 2 MB identity page with
  a **static** page table to make the 0x50000000 syscall table read-only.
- `.self` loader: `load_base` window, `bss_size`/`bss_off` validation,
  overflow-safe bounds (subtract, never add), `ptr_ok()` on user pointers.
- `fbcon`: was blitting the whole 1920×1080 frame **per character**.
- **`printf`'s digit loop in `libstrange.c` was unbounded** and wrote up the
  stack, destroying its own saved RBP; the next read of `buf[i-1]` faulted on a
  kernel address. That was the `cr2=0xff4f4f36` `printf("%d")` fault. `put_uint`
  and `itoa` are now bounded (`i < sizeof(buf) - 1`) with `base` pinned to 2..16
  so `dig[v % base]` cannot index past the 16-entry table. **All of `%s`, `%c`,
  `%d` now print correctly, with zero rejects** — but the bound was only half the
  fix; the other half was the RBX clobber below, which is why the first attempt
  still dropped most of a line.

### Ring 0 programs, and the three-confirmation gate

`self_run_mode(path, mode)` runs a program at an explicit privilege level.
**The SysTable API is identical either way** — same handlers, same signatures,
same marshalling. Ring 3 is the default and validates every pointer against the
program's own image and stack windows. Ring 0 calls the handlers directly, skips
`ptr_ok()` entirely, and may touch any physical address.

- `exec <file>` — sandboxed. `exec --full <file>` — ring 0, **asks three times**.
- `self_run_privileged()` is the only path that grants ring 0. Any `n`, any ESC,
  or a ~45 s timeout refuses, and the program then runs **sandboxed rather than
  not at all**. Three prompts, not one: a single y/n is a speed bump people press
  reflexively.
- Nothing inside a `.self` can request privilege — no magic byte, no header field.
  It is a person typing a flag.
- Headless equivalent: **`AUTORUN.FULL` in the image root** runs `AUTORUN.SELF` at
  ring 0. A *second, differently-named file* has to exist; a program cannot create
  it. A machine that must never grant ring 0 simply never gets that file written.
- `g_run_mode` is set by the `self_run_mode()` wrapper and restored after, so a
  program that fails validation cannot leave the **next** program privileged. Five
  early returns existed that would have leaked it; the worker/worker-wrapper split
  gives one exit point instead of patching five paths and hoping.

**Ring 0 has its own exit, and this is not optional.** `prog_exit` at ring 3
rewrites the program's iretq frame (`self_user_kill`). There is **no iretq frame
at ring 0** — the program was entered with `call` — so `self_user_kill` built a
frame nothing would pop, iretq'd through it from CPL 0, and landed on
`self_kill_panic` (`cli` + `hlt`). The program exited, the kernel never got
control back, and the desktop never came up. Ring 0 exits via
`self_returned_ring0`, which loads the kernel stack and falls into
`self_call_ring0_epilogue`.

**Both of those ring-0 bugs printed reassuring lines.** "round trip via ring 3 ok"
appeared under a ring 0 run because it tested `g_ring3_ready` (is ring 3
*available*) instead of the requested mode. Entry was keyed off `g_ring3_ready`
too, so `run at ring 0` still iretq'd to CPL 3 and faulted with `#PF err=0x15` on
the user-readable-only syscall page. **Test the mode, not the capability.**

### mmap / munmap / mprotect (slots 40-42, SysTable size 0x160)

Appended at the tail. `t_map.self` exercises all of it and must print
`t_map:ALL PASS` — 12 checks covering: a mapping is returned inside the user
window, anonymous memory reads as zero, it is writable, two mappings come back
distinct, **the syscall table page and the trampoline page are refused**,
out-of-window addresses are refused, a mapping *spanning* the reserved pages is
refused, the mprotect round trip works, and munmap succeeds.

Three things that had to be true before any of this could work:

- **`pmem_free_frame()` is no longer a no-op.** There is a real free list (a
  singly-linked chain through each frame's own first qword). Splitting a page
  table allocates a frame, so a mapping that could not be torn down would leak
  one per mmap forever. Coalescing is deliberately not done — nothing needs
  contiguous frames yet and coalescing a bump pool with an explicit list is
  where allocator bugs live.
- **Page-table splits come from pmem once the two static ones are spent.**
  `PT_SPLIT_MAX` is 2 and both slots were already used (syscall page, trampoline
  page), which left 4 KB-granular mapping with **zero** budget — 4 MB of
  address space against a 256 MB window. `split_2mb()` allocates from pmem instead
  and tracks the table so it can be freed. The two static ones are kept because
  they are created during `self_init()` before pmem exists.
- **`split_2mb()` must carry `PTE_USER` from the PDE it replaces.** The CPU ANDs
  the U/S bit across **all four** walk levels, so a ring 3 access is vetoed if any
  intermediate entry lacks it — the leaf's own bit is not enough. Splitting a
  user-accessible 2 MB page and dropping U/S from the replacement PDE makes the
  whole range unreachable from ring 3 while every leaf claims to be user. That was
  a `#PF err=0x5` (present, **not-user**) on the first read of an `mmap`ed page.

`mmap(NULL, len, ...)` means "kernel picks" — the standard call. `map_range_sane()`
rejects address 0 as out-of-window, so the hint-vs-fixed decision has to come
*before* the range check, or `mmap(NULL, ...)` fails unconditionally and nothing
using the normal API works.

**Limits, stated rather than hidden.** Anonymous only (no file backing), whole
2 MB units, `munmap` does **not** free the backing frames, and `g_mmap_next` is a
bump pointer so holes are never reused. Enough for an ELF loader's first
segment; not a real allocator. `mprotect(PROT_NONE)` leaves the PTEs present but
unwritable — there is no VM area to unmap from yet.

**Open bugs:**
- **The syscall stub clobbered `RBX` — this was every "48 `puts REJECT`".**
  `self_syscall_entry` did `mov rbx, rsp` to hold the gate frame, relying on the C
  dispatcher preserving it. But **RBX is also callee-saved in the SysV ABI a
  `.self` is compiled for**, and `iretq` restores only RIP/CS/RFLAGS/RSP/SS. The
  program resumed holding the kernel's gate frame address. `printf` keeps its
  2-byte putc buffer in RBX across `SYS->puts` calls (first char printed, rest
  rejected); `keyraw` caches `&k` in RBX for its whole loop (first `read_key`
  worked, rest passed the gate frame). **The compiler was right to reuse RBX; the
  stub was wrong to keep it.** Fixed: save at entry, restore before the iretq.
- **The keyboard IRQ was never unmasked, and its handler threw the data away.**
  `pic_init()` writes `0xFE` (IRQ 0 only) and nothing ever called `pic_unmask(1)`
  — the function existed and was never called. Then `isr_dispatch` had no IRQ-1 arm,
  so every vector >= 32 except 0 took the generic branch: **EOI and return**. ACKing
  tells the PIC "handled", so the scan code sat in the PS/2 buffer forever.
  Neither could have been caught: every key test reports through `printf("%X")`,
  which printed nothing, so `t_key`/`t_scan` both looked like "no key arrived"
  either way. Fixed: `pic_unmask(1)`, a real IRQ-1 arm calling `ps2_kbd_irq()`, and
  a 64-entry ring in `ps2.c` so keys pressed between frames survive.
  **IRQ 1 now fires 6× per 3 keys (press+break).**
- **`ps2_kbd_poll()` must not fall back to reading the controller directly.** That
  fallback was added while IRQ 1 was masked. Once unmasked it is actively wrong:
  the handler drains the controller in a loop, so a byte can briefly be in *both*
  the ring and the output buffer, and the fallback hands the same keystroke out
  twice. Held for a few tens of ms (QEMU's autorepeat delay) that reads as
  **StrangeShell printing two characters per keypress**. `ps2_kbd_irq()` is now the
  sole owner of the controller.
- **`exec hello.self` prints `self: loaded, running` then garbage** instead of
  the expected text. The `.self` itself disassembles correctly; the fault is on
  the kernel side. The kernel logs every `puts` to COM1 as
  `puts 0xADDR [hex bytes]` — use that as ground truth. Set
  `#define SELF_TRACE 0` in `kernel/exec/self.c` to silence. Run `make check`.
- `thread_tick()` never preempts; `waitq_wake_one()` has no DEAD check.
- `theme_count()` returns a hardcoded `3` instead of `ARRAY_SIZE(g_all)`.
- `desktop.c` taskbar: rects assigned inside a draw loop that stops at 8
  entries, so later windows keep stale rects. `F_TASK_SHELL`/`F_TASK_SETTINGS`
  never get focus coordinates. `CTX_DELETE` has no handler.
- `ps2.c:125` masks the middle mouse button (`flags & 0x03`).
- `net.c` is single-connection and `net_tcp_connect()` returns 0, not a handle.

**Do NOT "fix" `REG_RDT = idx` in `e1000_recv()`.** RDT is the *last* descriptor
the card may consume (inclusive), so after taking `idx` the correct value is
`g_rx_next - 1` — which is what the code already writes. Boot-verified both ways:
`idx` → `arp=ok rx=3`; `g_rx_next` → `arp=fail rx=1` (RDH==RDT, RX dead). Same as
Linux `e1000_clean_rx_ring`. See `net.c:275-284`.

### Dynamic linking (slot 43, SysTable size `0x168`)

`kernel/lib/dynload/` loads a SET of `ET_DYN` ELFs per `.self`, resolves
`DT_NEEDED` between them, and relocates them in dependency order. `t_dyn.self`
carries a real two-library chain — **program → `libdyn_demo.so` →
`libdyn_base.so` → program** — and prints **`t_dyn:ALL PASS`** (26 checks) at
**ring 3 and ring 0** through the identical `SYS->dyn_bind()`.

**The format.** Still **96 bytes** — the 40 reserved bytes of v1 became
`dyn_off/dyn_size/dyn_entry/exp_off/exp_size` rather than growing the header,
because `SELF_HDR_SIZE` is baked into every `.self`. `packself.py` writes v2.

`dyn_off`/`dyn_size` point at a **library table** (`SELFIB`), not at a library;
the library ELFs follow it. Each entry is bounded by the *next* entry's offset.
One library became a set because a set is what `DT_NEEDED` means — a library that
names a dependency needs that dependency to be loadable.

**The embedded set IS the search path.** No directory, no `LD_LIBRARY_PATH`: a
`.self` is one file. A `DT_NEEDED` naming anything outside the set is refused
**by name** at load time, and `packself.py` refuses the same set at pack time
(override with `--force-deps`, which exists so that refusal path is testable).

**Order comes from the libraries' own `DT_NEEDED` lists, not the command line.**
`libdyn_demo.so` is deliberately packed *before* `libdyn_base.so` on the command
line, so if the loader used the argument order the chain would not resolve.
Libraries are mapped in table order, then relocated in computed order.

**A program cannot be *linked* against its dynlib, and that is not a gap to work
around.** The loader runs after the program is placed at `load_base`, and the
program has no `.rela.plt` of its own to have had applied. So it reaches the
library by name — `SYS->dyn_bind("dyn_add")` — which is `dlsym(3)` minus the
handle, because a `.self` carries exactly one library. The linker's
`undefined symbol: dyn_add` error is the design working, not an obstacle.

**Which is why `packself.py` writes an export table.** A library's undefined
symbols must reach the program that carries it, or no program can hand a
library a callback — the commonest reason to load one. Every image gets one, with
or without a library, so there is one shape rather than two. The layout is in
`dynload.h` (`SELF_EXP_*`); it is a bespoke packed form, **not** an ELF
`.dynsym`, because packing it needs no ELF writer in Python and reading it needs
no ELF reader in the kernel.

**Still refused, loudly, at load time — not skipped:** TLS (`DT_TLSMODID`,
`DT_TLSDESC_PLT`, `DT_TLSBLOCK`), ifunc/`IRELATIVE`, text relocations, and
REL-form relocations (which do not exist on x86-64). Each would leave a reference
that resolves to nothing and faults at the *first call*, far from the load that
caused it. `packself.py` rejects TLS/ifunc/textrel at pack time too.

Supported: multiple `PT_LOAD` with **per-segment `p_flags`**, BSS zeroing,
`DT_SONAME` with a file-name fallback, `R_X86_64_GLOB_DAT`, `R_X86_64_JUMP_SLOT`,
`R_X86_64_RELATIVE`, `R_X86_64_64`, dependency-ordered relocation. No lazy
binding, no unload.

**`~/agents/strangeos/dynbad.zsh`** — **14 cases, all passing.** Each corrupts
exactly one field (or, for `bad_needdep`, packs an unsatisfiable library set with
`--force-deps`) and must be refused **with its specific reason**, with the desktop
still coming up. Asserting the *reason* matters: a loader that refused everything
would otherwise pass a "something was refused" test. It also retries a boot that
never happened, which happens about one run in eight.

**`mmap` is page granular now, not 2 MB units.** It was refusing to do what the
pager could already do. Three things came out of that one change:

- **`paging_set_range_flags()` exists because `paging_set_page_flags()` acts on
  ONE page and `s_mmap` used to call it ONCE for a whole mapping.** Only the first
  page of a multi-page range ever got its flags. Invisible at 2 MB granularity,
  because every mapping had exactly one page in it.
- **That bug was hiding a second one.** A library was mapped `PROT_READ|PROT_WRITE`
  with no `PROT_EXEC`, so it came out **NX** — and it only worked because the flags
  were never applied past page one, so the text kept the identity map's flags and
  stayed executable *by accident*. Fixing the range bug made the NX bit real, and
  the first call into a library took `#PF` with I/D set, i.e. "instruction fetch
  from a supervisor page", which points at permissions and not at dynamic linking
  at all. `map_library()` now honours each `PT_LOAD`'s own `p_flags`.
- **An explicit `MAP_FIXED` address must be page aligned and is refused if it is
  not.** Silently rounding it would hand a loader an address it did not ask for.

**Seven bugs in this that each looked like something else. Read these before
touching the loader.**

- **`ELF_R_SYM` is the ELF64 formula, not the ELF32 one.** `r_info` splits
  32/32 — symbol in the **high** half. The ELF32 4-bit shift reads symbol 1 as 0,
  and *nothing else looks wrong*: every relocation still gets the right type, so
  the only symptom is `unresolved` for a symbol the library plainly references.
- **`.dynsym` can be longer than `.dynstr`.** Bounding the symbol-count walk by
  `DT_STRSZ` is false — eight symbols with one-character names are 192 bytes of
  `.dynsym` and 16 of `.dynstr`. `libdyn_demo.so` has `DT_STRSZ=68`, which permits
  **three** entries; it has **eight**, so the library's own exports were cut off
  after `dyn_ping` and `dyn_bind()` returned 0 for the rest while the program
  still resolved. **The bound is the mapped span**, nothing else.
- **`copy_user_str()` returns the LENGTH, not a boolean.** `if (rc != 0) return 0`
  reads correctly and rejects every name that is not empty — i.e. every name.
- **`ptr_ok()` must accept the dynlib window.** A library calling `SYS->puts`
  with the address of a string in its own `.rodata` passes a valid pointer that
  is in neither the image window nor the stack window, so **every syscall from
  inside a library** was rejected as a bad pointer. It looks exactly like a wild
  pointer and is nothing of the kind. `dyn_range()` publishes the span; `ptr_ok()`
  and `ptr_ok_range()` accept it, and `map_range_sane()` **refuses** mappings that
  overlap it — otherwise a program mmaps straight over a library and gets no
  error, it just starts executing zeros. Publish the span **after** the mmap
  succeeds, or the first library refuses to load itself.
- **The symbol resolver must skip `SHN_UNDEF`, and this only bites with a
  dependency.** An undefined symbol is the thing being resolved; its `st_value` is
  0, so returning `base + 0` hands back the library's own load address. With ONE
  library the program's exports are searched first and win, so the bogus hit never
  happens. Add `libdyn_demo` importing from `libdyn_base` and the search reaches
  `libdyn_demo`'s own table, finds its own undefined `dyn_base_mul` there first,
  and returns `0x42000000`. The call jumped to the start of the mapping — the ELF
  header — and faulted, looking like a permissions problem again.
- **`lib_named()` had its own hand-written string compare, and its bound excluded
  the last byte of `.dynstr`.** So a name ending exactly at the end of the string
  never compared its terminator and never matched. `libdyn_base.so`'s own name is
  the last thing in its `.dynstr` — precisely that case — so every dependency
  lookup said `no library named: libdyn_base.so` with the library sitting right
  there in the table with a matching `DT_SONAME`. It now uses `dyn_name_eq()`,
  which is bounded and already exercised by every symbol lookup.
- **A library's extent is bounded by the NEXT entry's offset**, not by
  `dyn_off + dyn_size`. The latter is the end of the *table*; the libraries follow
  it, so every entry got zero bytes and the load failed with "library smaller than
  an ELF header", which points at the library rather than at the arithmetic.
- **Table magics are compared as ASCII, not as a hex constant.** The constant was
  `0x5058454C46455353`, which decodes to `"SSFLEXPP"`, not the `"SELFEXP"` its
  comment claimed. Nothing caught it: the only test is that `packself.py` and the
  loader agree with each other, and they did. Comparing against a literal makes
  the comment and the check the same statement.

**`dyn_forget_all()` runs at the start of every program load, v1 included.**
Without it a v1 image inherits the previous program's export table, and its
`dyn_bind()` returns an image that may already have been overwritten.

### FIXED: the init_array refusal was an ABI mismatch, not bad data

`t_dyn.self` failed 15/15 with `while initialising: DT_INIT_ARRAY entry out of
window`, after `libdyn_init: constructor ran` had already printed. **Fixed in
`41be0d6`; 15/15 pass with no diagnostics.**

**The cause.** `run_init()` called into library code through a bare function
pointer. The kernel is compiled `--target=x86_64-pc-windows-msvc`, so it follows
the Microsoft x64 convention, in which **RDI and RSI are callee-saved**. A
`.self` and its libraries are compiled `--target=x86_64-unknown-none`, i.e.
SysV, where **RDI and RSI are caller-saved** and a callee may clobber them
freely. So the kernel was entitled to leave the loop bound in RDI across the
call and not reload it, because MS-ABI promises RDI survives. SysV does not
promise that.

The constructor returned with RDI holding `0x42401fff`, `dec` never reached zero,
and the loop ran a **second** iteration -- reading the qword *after* the
init_array slot, which is `DT_SONAME`'s tag `0x0e`, and refusing it as out of
window. That is the `0x0e` that was chased for hours.

**Why every post-mortem looked clean.** The data was always correct; only a
*register* was wrong, and no amount of memory dumping can see a register. The
mapped library, the loader's own `LoadedLib` record, the relocation, the
presence bitmask and `run_init`'s machine code were all measured directly in a
failing boot and all of them were right.

**The fix** is one attribute: `typedef void (SELF_SYSV_ABI *initfn)(void)`,
where `SELF_SYSV_ABI` is `__attribute__((sysv_abi))`. Declaring the callee
SysV makes clang allocate the bound to a register SysV preserves. Verified in
isolation -- a bare call parks the bound in `%esi` and the target in `%edi`
(both SysV-clobbered); the same loop declared SysV parks them in `%ebx` and
`%r14`.

This is the exact inverse of `SELF_MS_ABI` in `userland/lib/libstrange.h`, which
exists because there the *callee* (a syscall handler in the kernel) is MS-ABI.
Here the callee is SysV, so the attribute has to be the other one. **Any future
call from kernel code into a `.self` or a library needs the same treatment.**

### Software 3D: `libsw3d.so` + `sw3d.self`, and slot 44 `gfx_upload`

`sw3d.self` renders a shaded, z-buffered, backface-culled cube **1920x1080** on
the real framebuffer. The rasterizer is a real freestanding `ET_DYN` `.so`,
packed into the `.self` and reached **by name** through `SYS->dyn_bind()`.
`sw3d:ALL PASS`, 13 checks, **0 faults**, desktop up.

**This is the small half of "GPU driver -> 3D pipeline", and it was chosen on
size.** VirGL needs a PCI bus enumerator (none exists -- config-space reads are
duplicated in `hda.c` and `net.c`), BAR mapping, MSI/MSI-X (zero support), a
virtio transport, the virtio-gpu 2D command set, *and then* the virgl 3D command
protocol. There is **no virtio code anywhere in the tree**. That is ~2500 lines
of new kernel plus guest stack. This is ~450 lines and reuses the linker.

**A ring 3 program cannot be handed the framebuffer.** The first version of this
added a `gfx_fbinfo` syscall returning `{base, stride, w, h}` and had the
rasterizer write straight into it. It is impossible: the framebuffer is physical
memory at **`0xc0000000`** and the user window ends at **`0x50000000`**, so the
very first pixel store faults -- measured, `cr2=0xc0000000`, `err=0x7`, a fault
storm the kernel dutifully stepped over one instruction at a time. The syscall
therefore **copies**: `gfx_upload(src, w, h, stride)` validates the whole
`w*h*4` source with `ptr_ok_range` and copies row by row into the work buffer.
Row by row, because the pitches differ -- GOP pads rows, and a `memcpy` of the
whole block shears on any real mode.

**`ptr_ok_range()` did not know about `mmap`.** It checked the image, stack and
dynlib windows, so a program could `mmap` a buffer, fill it, and be **refused**
when it handed it back -- `gfx_upload` returned 0 rows for a buffer the kernel
itself had just handed out. `t_map` never caught it, because it only checked
that `mmap` returned something and never that the pointer was usable afterwards.
Fixed with `g_vma[]` (`SELF_VMA_MAX 64`), merged on touch, split on partial
`munmap`. A bump-pointer range would have been simpler and **wrong**, because
`MAP_FIXED` can place a mapping anywhere in the window, including below the bump
base.

**`gfx_upload` does not present.** Same contract as every other gfx primitive:
draw, then `gfx_present()`. Presenting inside the upload stomped the console's
own frame, and during the boot autorun the console is what the log is drawn in.

**`prog_exit()` is not optional, and this is the one that produces scary logs.**
`_start` is entered by `iretq`, not `call`, so **there is no return address on
its stack** -- a `ret` off the end pops whatever is below RSP (`self.c:81` says
this). `sw3d` did exactly that and the garbage return address landed **back on
`_start`**: the whole program ran a second time with a stale `g_mmap_next` that
had walked into the dynlib window, so both `mmap`s returned `(void*)-1`, the
"two mappings are distinct" check failed, and rendering with `-1` pointers
produced a 491-fault storm. `t_dyn` and `t_map` are the **only** probes that
call `prog_exit`, which is exactly why they were the only clean controls --
`t_puts`, `t_dims`, `hello` and `t_gfx` all still fall off the end and never
reach the desktop. **Verified pre-existing**: `git stash` to `a979401`, rebuild,
and `t_puts`/`hello` behave identically.

**Two ways to read this wrong, both of which cost time here.**
- **userland `printf` has no width or padding.** `%-44s` printed literally and
  *swallowed the argument*, so every verdict line came out blank. A test that
  cannot fail is not a test. Only `%d %u %x %p %s %c %%`.
- **The kernel's per-char trace prints up to TWO bytes**: `puts 0x.. [6f 6b ]` is
  `"ok"`. Reading only the first byte made a working program look broken --
  every `%s` looked empty and three real bugs got "fixed" that were never there.


### PCI enumeration (`kernel/lib/pci/`), and what a virtio GPU needs

There was **no PCI bus enumerator** in the tree -- `hda.c` and `net.c` each
carried their own copy of a 6-line `pci_read`/`pci_write` that probe **bus 0
only** and assume **BAR0 is 32-bit**. Both happen to be true of the two devices
they drive today. Neither is a property of the hardware, and virtio-pci cannot
be driven by "poke slot N for vendor 0x1050": it puts its whole control surface
in a capability reached by walking the capability list, and its BAR may be
64-bit.

`pci_scan()` **follows bridges** instead of probing all 256 buses -- 256*32*8 =
65536 port cycles before finding anything, versus a few hundred to reach the
same devices by following secondary-bus pointers. Bridges are read at 0x19
(PCI-to-PCI) and 0x1A (CardBus), recursion is depth-capped at 8 because a
firmware reporting a bridge pointing at itself turns it into unbounded
recursion on the most critical path in the boot, and `PCI_MAX_DEVS` overflow is
**reported, not truncated** -- a truncated device list is indistinguishable from
a machine with fewer devices.

**The bug this immediately caught, in the new code:** `record()` sized each BAR
*before* reading its programmed value, then took the base out of `d->bar_addr`
-- which had been zeroed with the record and never written. Every BAR came back
`00000000`, **including the e1000's BAR0, which `net.c` reads directly and
which demonstrably works.** A scan that finds the right six devices and reports
their bases as zero is worse than no scan: it looks authoritative and every
consumer fails. Read the programmed value first, probe the size second, restore
third.

**64-bit BARs are a register pair**, low half then high half. Read as two
independent 32-bit BARs they give a window four gigabytes too small, and for a
virtio BAR above 4 GB that window does not contain the device. The high half is
tagged `PCI_BAR_F_CONSUMED` so it is never printed or used as a BAR of its own.
BAR type comes from the low nibble (bit 0 I/O, bit 2 clear = 64-bit, bit 1 clear
= 32-bit), and the size probe must **mask** the low bits before inverting --
all-ones read back as `0xFFFFFF0C` means "these 4 bits are not mine", and
unmasked you compute 4 bytes instead of 0x10000000.

**Verified against real hardware, not just compiled.** The banner prints at boot:

```
pci: 06 device(s)
  b00:00:00  8086:1237  class 0600
  b00:01:01  8086:7010  class 0101  BAR04=0000c040/io
  b00:02:00  1234:1111  class 0300  BAR00=c0000000/64  BAR02=c1060000/64
  b00:03:00  8086:100e  class 0200  BAR00=c1040000/64
```

`1234:1111` is QEMU's stdvga and its **BAR00 is `0xc0000000`** -- the same
address the `gfx_fbinfo` fault was hitting, so the scan independently confirms
where the framebuffer comes from. Attaching `-device virtio-rng-pci` makes a
**seventh** device appear, `1af4:1005`, with an I/O BAR *and* a 64-bit memory
BAR, and the guest still boots. Without the banner you cannot tell "no virtio
attached to this QEMU" from "my scan cannot see it" -- and the second one is our
bug, not the harness's.

**`virtio-gpu-pci` crashes this QEMU; use `virtio-vga`.** Measured, all four:

| device | result |
|---|---|
| `virtio-gpu-pci` (KVM) | **KVM internal error**, RIP in the virtio MMIO BAR |
| `virtio-gpu-pci` (TCG) | no KVM error, guest never reaches the scan |
| `virtio-gpu-pci,disable-legacy=on` | KVM internal error |
| **`virtio-vga`** (KVM) | **works** -- 6 devices, `1af4:1050` class `0300`, desktop up |

**VirGL IS available -- the blocker was `-display none`, not a missing
virglrenderer.** Measured, and this cost a wrong conclusion once:

```
qemu-system-x86_64: -device virtio-vga-gl: The display backend does not have
OpenGL support enabled
```

That reads like "this QEMU has no virgl". It does not: `libvirglrenderer.so.1`
is installed at `/usr/lib/`, and the real cause is that **`-display none` has no
OpenGL backend at all**. `-display egl-headless,gl=on` gives GL *without*
opening a window, so the serial log and the headless harness both still work:

```
SELFDEV="-device virtio-vga-gl" SELFDISPLAY="egl-headless,gl=on" ./autorun.zsh t_dyn
```

With that, the guest boots clean -- `1af4:1050` class `0300`, `t_dyn` **0 faults,
ALL PASS, desktop up**. `autorun.zsh` gained **`SELFDISPLAY`** to override
`-display none`, alongside `SELFDEV` for extra devices. The GL variants all fail
under `-display none`, so this is the one combination that works:

| device | `-display none` | `-display egl-headless,gl=on` |
|---|---|---|
| `virtio-vga` | works (2D) | works (2D) |
| `virtio-vga-gl` | **refused, no GL** | **works -- virgl** |
| `virtio-gpu-pci` | **KVM internal error** | (untested) |
| `virtio-gpu-gl-pci` | refused, no GL | untested |

**Facts that must not be guessed** (spec v1.2, Linux and QEMU sources, all in
`~/agents/strangeos/virtio-spec/`):

- **`queue_desc` / `queue_driver` / `queue_device` are three INDEPENDENT 64-bit
  physical addresses.** There is no contiguous layout and nothing to compute.
  The "derive the used ring from queue_desc" arithmetic is **legacy-only** --
  spec v2.7.2's 4096-byte Queue Align does not apply to modern. QEMU's
  `virtio_queue_set_rings()` assigns all three verbatim. Write low half then
  high half (`out32(0x20,lo); out32(0x24,hi);`).
- **virtio-gpu has exactly TWO virtqueues: `controlq` (index 0) and `cursorq`
  (index 1).** There is no 3D queue and no per-scanout queue -- 3D work rides
  `controlq` as `VIRTIO_GPU_CMD_SUBMIT_3D` (0x0207) carrying a virgl command
  stream. **`controlq` is 256 entries when virgl is enabled and 64 when it is
  not** (`q_virtio-gpu-base.c:241`), so the queue size must be READ, never
  assumed.
- **`virtio-gpu-pci` and `virtio-vga` are modern-only** --
  `virtio_pci_force_virtio_1()`, so no legacy BAR0 interface, no transitional
  device ID, revision ID 1. A legacy fallback does not exist for a GPU.
- **Region offsets differ between `virtio-gpu-pci` and `virtio-vga`**, and move
  again with `page-per-vq`. `virtio-vga` re-lays the regions out from the *end*
  of its BAR. **Read `cap.offset` and `cap.length` from each capability; never
  hard-code.** That is the entire point of the modern interface.
- Common config is 56 bytes (`sizeof(struct virtio_pci_common_cfg) == 0x38`) and
  Linux `BUILD_BUG_ON`s every field offset -- `drivers/virtio/virtio_pci_modern_dev.c`'s
  `check_offsets()` is the hand-checked ABI contract, worth reading before
  writing the accessor.
- QEMU advertises `event_idx=on` and `indirect_desc=on` **by default** for
  virtio-gpu, so bit 29 (RING_EVENT_IDX) and bit 28 (INDIRECT_DESC) will be
  offered. Allocate the two `EVENT_IDX` words unconditionally: spec size is
  `6 + 2qsz` for avail and `6 + 8qsz` for used, and QEMU only maps
  `4 + 2qsz (+2)`.
### virtio-pci transport (`kernel/lib/virtio/`), talking to a real virgl device

The transport works end to end against `virtio-vga-gl`: device found, vendor
capability walked, **BAR placed and mapped by us**, reset, features negotiated,
**`VIRGL=yes`**, `num_queues=2`.

```
virtio: gpu found, id=1050
virtio: caps common bar=02 off=00001000 len=00000800
virtio: notify bar=02 off=00003000 mult=00000004
virtio: devcfg bar=02 off=00002000
virtio: mmio placed at e0000000 size=00004000
virtio: features lo=30000013 hi=00000001
virtio: VIRGL=yes INDIRECT_DESC=yes EVENT_IDX=yes
```

**Two of those numbers are why nothing here is hard-coded.** `common` is at
BAR2+**0x1000**, not +0x0000, and `notify_off_multiplier` is **4**, not 0x1000 --
`virtio-vga` lays its regions out from the **end** of its BAR and runs
page-per-vq off. Every offset comes out of `cap.offset`/`cap.length`.

**A modern virtio-pci device has no legacy path at all.** QEMU calls
`virtio_pci_force_virtio_1()` for both `virtio-gpu-pci` and `virtio-vga`, so there
is no BAR0 interface and no transitional device ID.

**Three things had to happen before the device answered, and none faulted:**

- **Assign the BAR.** It arrives at 0. A modern virtio-pci driver places it
  itself; there is no firmware willing to guess.
- **Map it.** Programming the BAR is not enough -- nothing in the page tables
  covered the new address, and a read of an absent mapping returns **zero
  rather than faulting**. `paging_map_page` per 4 KB, `PTE_PCD|PTE_PWT` so it is
  uncached.
- **Set `COMMAND.MemorySpaceEnable`.** A device with it clear does not decode its
  BARs at all, and the read comes back off the open bus as zero. That is the
  expensive one: "status 0, num_queues 0" reads exactly like "the device rejected
  my feature set" and points at the negotiation code instead of the command
  register. `hda.c` and `net.c` both do `cmd |= 0x06` for the same reason; neither
  comment says why.

**The BAR3 problem, which cost most of the session.** The device reports BAR2 as
a 32-bit prefetchable memory BAR (`0x0000000c`, type bits `0b10`) yet routes its
registers at **BAR2 OR (BAR3 << 32)**, and BAR3 arrives holding `0x00000008`. The
address we programmed therefore came out as **`0x8_E0000000` -- 32 GB** -- and
nothing was routed there. Clearing BAR3 makes the device answer immediately,
reporting `device_feature = 0x30000013`. Only cleared when it holds no address of
its own.

**The BAR type field is TWO bits, not one.** `bits 2:1`: `00` 64-bit, `01` below
1 MB, `10` 32-bit, `11` reserved. Testing only bit 1 read every 32-bit
prefetchable memory BAR as the low half of a 64-bit pair -- which swallowed the
genuinely separate next BAR as a "high half", produced a base of `0x8_0000_0000`,
and skipped a real BAR entirely. **And the debug that hid it printed BAR addresses
as 32 bits**, so a 64-bit base always looked plausible. Three separate bugs in
this area all had the same signature: a plausible-looking 32-bit number.

**Two inverted booleans, in different files.** `pci_find_capability`'s
header-type guard returned 0 for exactly the devices that *have* a capability
list. `pci_find_mmio_hole`'s `if (!(bf & PCI_BAR_F_IO)) continue;` skips the
memory BARs -- which are precisely the ones being looked for -- and so reported
the framebuffer's own address as free. The hole search could also never succeed:
`UINT64 next = a;` initialised `next` to the position that had just *clashed*
while the loop below is guarded by `!next`, so the body never ran.

**A diagnostic can be the thing that is wrong.** Chasing this, the trace itself
was buggy: `bar & 5` was used as a clamp, which is a bitwise AND, so `2 & 5 == 0`
and the trace read `bar_addr[0]` -- the framebuffer -- while claiming to read
index 2. That produced a table of values that looked like a struct-layout
disagreement between translation units and sent the investigation after phantom
type mismatches for several iterations. A diagnostic that lies is worse than no
diagnostic.

**Those three blank banner lines are now resolved** -- see "virtqueue + the first
virtio-gpu round trip" below. They were never in the transport.

**`pci_mem_window()` reads NONE** -- the i440fx bridge's `PCI_MEM_BASE/LIMIT` at
0x60/0x64 are unprogrammed by this firmware, so the address is chosen above the
framebuffer instead. On a machine where they *are* programmed, a BAR placed
outside that window will not be routed: the same class of silent failure as
everything else above.



### virtqueue + the first virtio-gpu round trip

`kernel/lib/virtio/virtqueue.{c,h}` and `virtio_gpu.h`. `controlq` is set up and
`GET_DISPLAY_INFO` completes, with the host writing a real response:

```
virtio: init ok, status=0f num_queues=02
virtio: features lo=30000013 hi=00000001
virtio: VIRGL=yes INDIRECT_DESC=yes EVENT_IDX=yes
virtio: controlq rc=00 size=0256 desc=01980000
virtio: submitted head=0000
virtio: used ring done=01 wrote=0408 resp_type=00001101
virtio: scanout0 1280x0800 enabled=01
virtio: gpu scanouts=01 capsets=02
virtio: CONTROLQ ROUND TRIP OK
```

`status=0f` is `ACKNOWLEDGE | DRIVER | FEATURES_OK | DRIVER_OK`.
**`controlq size=0256` is the virgl case** -- QEMU offers 256 entries with virgl
enabled and 64 without, which is why the size is read and never assumed.
`num_queues=02` is `controlq` + `cursorq`; there is no 3D queue, and 3D rides
`controlq` as `SUBMIT_3D`. `wrote=0408` is exactly
`sizeof(GpuRespDisplayInfo)`, and `resp_type=1101` is `RESP_OK_DISPLAY_INFO`.

**The three ring addresses are independent, and each part gets its own frame.**
`pmem_alloc_frame()` returns memory that is already identity-mapped, so the same
value is the CPU address *and* the bus address, which is exactly what a
descriptor wants. One frame each for the descriptor table, the available ring and
the used ring; the parts are contiguous with nothing.

**The ring sizes are the SPEC's, which include the two `EVENT_IDX` words**
(`6 + 2qsz` and `6 + 8qsz`). QEMU only maps `4 + 2qsz (+2 if bit 29)`, so the
spec size is slightly larger -- allocate it unconditionally; it costs 4 bytes.
Bit 29 *is* advertised here, and with it negotiated `avail->flags` must be 0 and
the device reads `used_event` instead. Interrupts are off:
`queue_msix_vector` is `VIRTIO_MSI_NO_VECTOR`, so the device raises none and
`virtq_poll()` just spins on `used->idx`.

**The response descriptor must be LAST and is the only device-write one.** Spec
2.6.4.2 requires device-writable descriptors to follow device-readable ones, and
Linux relies on it by reading the response straight out of the final entry.
Getting the order wrong does not fault -- the device fills the wrong buffer.

**`ATTACH_BACKING` puts its `nr_entries x virtio_gpu_mem_entry` array in a
SEPARATE descriptor**, not appended to the command (spec 5.7.6.8). Each entry is
16 bytes: `addr` is a **guest-physical** address, one per 4 KB page, `padding`
zero. That is the pattern to follow for `SUBMIT_3D` too: cmd, then the data
buffer, then the response.

**`resource_id` 0 is invalid** -- QEMU rejects it on create and it doubles as the
"disable scanout" sentinel. Linux allocates from 1.

**The "unresolved printing bug" was never in the transport.** Three banner lines
printed blank and it was recorded here as an open question. It was **25 missing
`fbcon_puts(nb)` calls**: every `pci_hex(nb, ...)` / `pci_dec(nb, ...)` formats
into `nb` and needs a following `fbcon_puts(nb)` to show it, and a run of
scripted edits had dropped them. `grep -n 'pci_hex(nb,' kernel/kernel.c` and
check that each line is followed by its print. Worth grepping for after any
scripted edit of that file.

**And the attempted fix made it worse for a moment.** The banner was switched to
`virtio_cc_r32` on the theory that the 8/16-bit reads were broken. They were not
-- and `virtio_cc_r32` at offset `0x12` is a **misaligned** 32-bit access, so the
shift pulled out `QUEUE_SELECT` rather than `NUM_QUEUES` and reported
`num_queues=15`. With the missing prints restored, the spec-correct widths give
`num_queues=02` and `status=0f`. **Use the accessor that matches the field's
width; do not paper over a printing bug by changing the access width.**



### A live virgl 3D context: `CTX_CREATE`, `RESOURCE_CREATE_3D`, `SUBMIT_3D`

`kernel/lib/virtio/virtio_gpu.{c,h}`. All four controlq commands complete
against real virgl hardware:

```
virtio: controlq rc=00 size=0256 desc=01980000
virtio: displayinfo rc=00 wrote=0408 resp_type=00001101
virtio: scanout0 1280x0800 enabled=01
virtio: CONTROLQ ROUND TRIP OK
virtio: ctx_create rc=00 resp=00001100
virtio: res3d     rc=00 resp=00001100
virtio: submit_3d rc=00 resp=00001100
virtio: VIRGL 3D CONTEXT OK
```

`0x1100` is `RESP_OK_NODATA` -- the whole 24-byte header and nothing else, which
is what every command without a payload replies with. **`ctx_create` succeeding
is the real milestone**: it makes QEMU create an actual virglrenderer context on
the host, so it proves the host GPU stack initialises, not merely that a ring
moved some bytes. `submit_3d` then hands virglrenderer a command stream and gets
`OK_NODATA` back, which means the stream was decoded rather than rejected
outright. The 3D resource is an offscreen 256x256 with **no scanout attached**,
deliberately: it must not disturb the desktop the probe is also verifying.

**The command structs come from QEMU's own uapi header, not from the prose.**
`~/agents/strangeos/virtio-spec/gl_virtio_gpu.h` is `include/standard-headers/
linux/virtio_gpu.h` and has every definition with its real field order. Sizes
that matter: `virtio_gpu_ctrl_hdr` 24, `ctx_create` 96 (the `debug_name[64]` is
part of it), `resource_create_3d` 68, `cmd_submit` 32, `transfer_host_3d` 72.
`context_init` low 8 bits are the capset id when `F_CONTEXT_INIT` is negotiated;
**zero means "the device picks"**, which is what to send -- QEMU answers it with
a virgl context.

**`gpu_exec()` exists so the chain order cannot be got wrong per call site.**
cmd, then the optional payload (`SUBMIT_3D`'s command stream, `ATTACH_BACKING`'s
mem-entry array), then the device-write response **last**. It also zeroes the
response buffer first, which is not tidiness: a command the device *rejects*
returns an error type and typically writes no payload, so without it the caller
reads the previous command's leftovers and finds a plausible-looking value.

**It returns 0 for a command the device REJECTED.** An error response is still a
response, so `gpu_exec` reports transport success and the caller must check
`*out_type`. Folding the two together would make "the device said no" and "the
device never answered" indistinguishable, which is the one distinction worth
keeping here.

**Two bugs in this that both looked like a device that changed its mind.**

- **`kernel_stall()` takes MICROSECONDS.** `virtq_poll` called it as if it were
  milliseconds, so a 2000-iteration poll budget was **2 ms** rather than 2 s. The
  symptom was beautiful and completely misleading: `displayinfo` and
  `ctx_create` timed out, then `res3d` and `submit_3d` both succeeded. That
  reads exactly like the device rejecting the first two commands and accepting
  the next two -- and it was only the ordering that gave it away. The host
  initialises its GPU stack on the *first* command, so the early ones are the
  slow ones. Budget 5 s and move on.
- **A ring that never reclaims dies at `size/n` submissions.** `free_head` only
  advanced, so `controlq`'s 256 descriptors were gone after about 85 commands --
  well inside a session. It now rewinds to the completed chain's head, which is
  only sound because `gpu_exec` submits one chain and waits for it before
  submitting the next. That precondition is stated at the call site; a driver
  that batched submissions would need per-chain lengths instead.

**Do not use `hello.self` to check that the desktop came up.** It falls off the
end of `_start` without calling `prog_exit()` -- a documented pre-existing case --
so the log ends at `second line` and never reaches `launching desktop...`.
`t_dyn` and `t_map` call `prog_exit()` and are the right probes.

**Testing any of this: `make gpu`, and `make run-gpu` to watch it.** Two targets,
both verified, both taking `GPUDEV` and `GPUDISPLAY`:

```zsh
make gpu                                   # headless, asserts, prints everything
make gpu GPULOG=/tmp/opencode/g.log        # anywhere you like
make run-gpu                               # interactive, serial on stdio
make run-gpu GPUDISPLAY='gtk,grab-on-hover=on,show-menubar=off,zoom-to-fit=off'
```

**`make gpu` captures QEMU's stderr, and that is the part that matters.** It
kills the VM the moment `launching desktop` appears, prints every `virtio:` line
*and* everything virglrenderer said, then asserts `VIRGL=yes`, `VIRGL 3D CONTEXT
OK` and the desktop. Without the `2>&1` the guest's view is all you get, and as
established above the guest's view is systematically misleading. A green `make
gpu` today still prints two virglrenderer complaints under the PASS line -- that
is the CLEAR still being rejected, and the target is not wrong to pass because it
asserts the three things it names, not "the GPU drew something".

**No `-vga std` on either GPU recipe.** `virtio-vga` claims the primary VGA role
and the guest's GOP framebuffer comes from it; std VGA alongside it puts two
candidates for `0xc0000000` in one machine. The non-GPU `run`/`run-nr` keep
`-vga std` and should.

**Capture a boot with `make run SERIAL=file:/path.log`, not `-serial stdio`.**
QEMU never truncates a terminal, so a session you Ctrl-C out of and re-run leaves
the old boot's output directly above the new one. That reads exactly like a
ghost session: ring-3 `puts` trace, then **two** `BdsDxe: loading` lines and
**two** `StrangeOS boot` banners, which one machine cannot produce. Count the
banners before believing any capture. A clean single run is exactly one of each,
zero `autorun: begin` markers and zero `puts 0x0000000040...` lines -- and the
user window is `0x40000000..0x41000000`, so **a ring-3 address anywhere in a log
proves a program ran *after* a boot, never before one.** That alone rules out the
"a ghost session runs before the real boot" reading.

### disk.img is PARTITIONED now -- and three bugs were hiding in that

The whole system used to be one bare FAT32 volume with no partition table, so the
OS's files and the firmware's loader were the same filesystem. It is now:

```
P1  ESP     LBA 2048,  16 MB, FAT16   EFI/BOOT/BOOTX64.EFI, SHELLX64.EFI
P2  STRANGE LBA 34816, 47 MB, FAT32  the .self programs, TRASHBIN
fat32: mbr partition 2 at LBA 34816
fat32: root entries=22
```

That split is what makes an installer possible: the OS's files stop living in the
same filesystem as the thing that boots it.

**`mkfs.fat --offset` ZEROES LBA 0, so filesystems come FIRST and the table
LAST.** The other way round the table is silently destroyed, OVMF sees no
partitions, treats the disk as a bare filesystem, looks for `EFI/` at LBA 0 and
says `BdsDxe: failed to load Boot0002 ... Not Found` with no hint that a
partition table was involved.

**mtools needs `@@`, and the offset is in BYTES.** `-i disk.img@1048576` is read
as a *filename*: `Can't open disk.img@1048576`. It needs `disk.img@@1048576`. In
a makefile `$$(( ))` supplies one `@`, so the recipe must say
`disk.img@@$$(( LBA * 512 ))`. Sector 2048 is byte offset 1048576.

**Every tool that stages files into the image must now name the partition.** A
plain `mcopy -i disk.img` addresses the MBR, finds no filesystem there and dies
with `Cannot initialize '::'`. `make -s print-disk-layout` is the single source
of truth for the geometry; `autorun.zsh` reads it rather than hardcoding.

**Two driver bugs this exposed, both invisible on a superfloppy.**

- **`looks_like_fat()` could not tell FAT32 from FAT16.** It tested BPB offset
  `0x24`, which is `RootClus` on FAT32 but `FATSz16` on FAT16 -- and `FATSz16` is
  non-zero on any real FAT16 volume. So the FAT16 ESP passed the test, was
  mounted as root, and produced `mounted root_cluster=538988627`: a bytes-per-FAT
  read through a FAT32 layout. It now requires `RootEntCnt`, `TotSec16` and
  `FATSz16` all zero with `FATSz32` non-zero, and `fat32_locate()` skips the ESP
  by MBR type `0xEF` and by GPT GUID `C12A7328-F81F-11D2-BA4B-00A0C93EC93B`.
- **`read_cluster()` called `ata_read()` directly, bypassing `read_sector()`.**
  `cluster_to_lba()` returns a partition-relative LBA and `read_sector()` is the
  one place that adds `base_lba`, so every cluster read landed at the wrong place
  on disk. Symptom: `fat32: root entries=0` on a correctly mounted, correctly
  located volume whose root plainly held 22 files. **The general lesson: a bypass
  of the single function that centralises an adjustment is invisible on the only
  layout anyone tested** -- with `base_lba` always 0 the two calls were literally
  identical.

**The ESP is FAT16 on purpose.** FAT32 needs 65525 clusters minimum, ~34 MB at one
sector per cluster; an ESP that size is absurd, and OVMF reads FAT16 fine.

**And the stale-log trap fired again.** After the layout was fixed a boot still
reported `superfloppy, volume at LBA 0` -- it was a log from the previous run,
because `autorun.zsh` had died at `mcopy` *before QEMU started* and left the old
`autorun.log` in place. `rm -f autorun.log` first, then believe it.

### The driver ABI: a `.self` at ring 0 that registers capabilities

`kernel/lib/driver/driver.{c,h}`, `userland/lib/strangedrv.h`, SysTable slot 45
(`0x170`..`0x1A0`, size now `0x1A8`), dispatch cases 45..51.

A driver is an ordinary `.self`. No separate build, no new image format, no new
loader -- the same loader that starts `sw3d.self` starts a driver, and the same
dynamic linker brings in whatever libraries it packed. It calls `drv_fill()` and
hands back a `StrangeDrv`: a name, a capability mask, and up to four function
pointers.

**The design point is that the driver does not decide what it is allowed to do.**
The kernel stores `allowed = claimed & policy`, never `claimed`. A driver that
lies in its `caps` field gains nothing and loses the functions it claimed and did
not get, and the boot table prints BOTH numbers so the reduction is visible
rather than something you have to subtract in your head. IRQ and DMA are not in
the default policy on purpose: those are per-device decisions, added explicitly,
where somebody can see them.

**Registration is refused at ring 3, with a reason on the serial log** -- not a
bare 0, because a program that got 0 back would go looking for a full registry
instead of finding out it is sandboxed. `drv_list` is deliberately NOT gated:
reading which drivers are loaded is not a privilege, and a shell that cannot see
them is a shell you take on trust. probe/start/stop/ioctl ARE gated, so a ring 3
program cannot drive somebody else's hardware.

**A driver that claims a function it did not provide loses that capability at
registration**, rather than becoming a jump to NULL much later from somewhere
else.

`DriverSlot` holds a pointer to the DRIVER'S OWN struct, not a copy. The function
pointers address code inside a `.self`, and `.self` images all load at the same
`load_base` and are REUSED by the next program -- a copied struct would outlive
the code and leave the registry pointing into whatever the next image put there.

**Three bugs in this, all of which looked like a driver problem.**

- **`drv_fill` had no dispatch case.** The pointer was published correctly, the
  trampoline existed, the `int` arrived, and `default: break` silently did
  nothing. The driver's magic and version stayed zero, so `drv_register` refused
  it for "bad magic" -- the kernel blaming the driver for the kernel forgetting
  to route the call. `SELF_N_SLOTS` is derived from `sizeof(SysTable)` so the
  trampoline was there; the ARM was there; nothing enforced that they match.
- **`self_pub_fill()` copies `g_pub`, not `g_sys`.** Adding slots to `g_sys`
  without checking where the program-visible table is built from publishes
  garbage.
- **`t_app3d` was in `PROGS` and so packed WITHOUT `libsw3d.so`.** The generic
  `%.self: %.elf tools/packself.py` rule matches first, and the `app` helper's
  lib-aware behaviour only applies when you invoke `make app` directly. It built,
  ran, and every `dyn_bind` returned 0. Being in PROGS is not the same as having
  a rule: a program that carries a library needs its own explicit rule, like
  `sw3d.self` and `angle.self` have.

SysTable offsets: `drv_register` `0x170`, `drv_fill` `0x1A0`, size `0x1A8`. Get
them from a `_Static_assert` with a deliberately wrong value and read what the
compiler says the expression evaluates to. Do not guess them -- the pointer slots
are not a stride you can eyeball.

Verified: `t_drv` ALL PASS at ring 3 -- registration refused with the reason
printed, `drv_list` working and empty, `drv_fill` setting magic/version/policy,
over-claiming IRQ and DMA correctly reduced, a bad-magic table refused.
t_dyn, t_map, angle, sw3d, t_app3d ALL PASS with 0 faults and the desktop up;
dynbad.zsh 14/14.

**NOT verified: a driver actually registering at ring 0.** The three-confirmation
gate needs a human -- headless it times out and falls back to sandboxed, which is
the intended behaviour. `autorun.zsh` also always re-stages `AUTORUN.SELF`, so a
program placed there by hand is replaced before boot. Testing the ring-0 half
needs a `SELFNOUNCE=1` style knob to skip that re-stage.

### The StrangeOS mark, and the installer GUI

`kernel/gui/logo.{c,h}`, `kernel/apps/installer/installer_gui.{c,h}`,
`kernel/apps/app.h` (`default_w`/`default_h`), `kernel/gui/wm.c`.

**The mark is an APERTURE -- a disc, a ring knocked out of it, a square core.**
It replaced four filled 6x6 squares in a 2x2 arrangement on the Start button
(Microsoft's mark, drawn deliberately) and a filled disc with a 3x3 grid of holes
on the Ubuntu taskbar (Ubuntu's mark, same reason). Theming a shell after a
desktop does not license keeping that desktop's logo in it.

**The first attempt was a blocky "S" on a 5x5 grid and it was wrong.** A bold S at
four-pixel cells merges into a "2": the middle bar and the right stem become one
block. Only a screenshot showed it -- the code was exactly what it said. **A logo
is a thing you have to look at.** `shotlogo.zsh` and `instgui.zsh` exist for that.

Both entry points take a **background colour** because the knockout is painted,
not alpha-blended: `gfx_fill_circle` has no alpha, and a ring blended over a
wallpaper the caller cannot see changes colour depending on what is behind it.

**The knockout order is the whole trick and is easy to get backwards.** Painting
the gap disc first and the mark disc over it at full radius covers it completely
-- the result was a solid disc with a hairline outline, which reads as a rendering
bug. The knockout goes on top of the thing it knocks out.

**The installer is a window now.** `installer_run()` keeps the first-boot gate
(record absent, and no `AUTORUN.SELF`) and then just calls `installer_gui_arm()`;
`desktop_run()` takes-and-clears the flag on its first frame and opens it. The
console `pick_target()` UI is gone rather than kept as a fallback: a fallback
nobody can reach is a second copy of the install decision that will drift.

`App` grew optional `default_w`/`default_h`; 0 means unchanged, so every existing
app behaves as before. Clamped to the screen afterwards.

**Five bugs in the installer GUI, four of which only a screenshot could find.**

- **The list height bound subtracted an absolute screen `y` from a content
  *height* (`ch - y`).** It worked at exactly one window size -- the wm's old
  1000x700 default had enough slack that the clamp never fired. The moment the
  app asked for a 460px window, `ch - y` went negative, the clamp fired every
  frame, and the partition list collapsed to its 40px floor with no rows and no
  error anywhere. **A layout bound that only holds at one size is not a layout.**
- **`mbs()` divided by 1024*1024 per step but advanced the unit by one letter**,
  so every partition printed `44 KB` for a 44 MB disk.
- **Enter CLOSED the window instead of installing** unless the row had first been
  confirmed with Tab, while the hint strip said "Enter install" the whole time.
  There is no confirmation step now: APPEND writes `/INSTALL.REC` into the ESP and
  touches nothing on the target.
- **The `danger` flag on `button()` drew the same thing in both branches**, so
  "Create partitions" -- the one that erases things -- looked exactly like
  "Close". Destructive now gets the accent, which everything affirmative uses, so
  the destructive button is the odd one out.
- **Fixed 132px buttons overflowed "Create partitions".** Width now comes from
  the label.

**A test that stages state into the wrong image proves nothing.** The
already-installed case was first written as a copy of `instgui.zsh` with the SKIP
guard deleted. `instgui.zsh` makes its own `mktemp` image copy, so the modified
copy booted a disk that had never been installed to and "proved" the installer
reopens on every boot. The kernel was right the whole time -- `fsb_find` returned
0 (found) once instrumented. `STAGE_REC=1` stages the record **after** the copy.

Verified end to end by `instgui.zsh`, which asserts on the **image read back off
the disk**, not on a log line saying the write succeeded:

```
installer: first boot, GUI will open on the desktop
root_lba=86016 / root_scheme=mbr / root_fat32=yes / cleared=no
PASS: INSTALL.REC written to the ESP
```

Both directions: first boot opens the window and Enter installs; `STAGE_REC=1`
leaves it shut. The ESP row is visible, greyed, hollow-badged, and says *the
firmware boots from this partition* -- the safety rule from the console installer
made visible instead of implicit. Regressions after the `wm.c` size change:
t_dyn, t_map, angle, sw3d, t_app3d, t_drv ALL PASS, 0 faults, desktop up; dynbad
14/14.

**The `installed=` field is Unix seconds and the header used to claim
`ISO8601-ish`.** The code comment was right and had been all along; the doc was
the thing that was wrong. Fixed the doc.

### `SYS->delay(ms)` (slot 52, SysTable size now `0x1B0`), and angle.self

**A `.self` had no way to wait.** The only way to write "do something every 16 ms"
was to poll `read_key()` in a tight loop, which spins the CPU and -- the part
that matters -- **cannot bound a wait**. `delay(ms)` is milliseconds, not
microseconds like `kernel_stall()`: every `.self` that wants to wait wants to wait
on a human or a frame timescale, and microseconds is only the right unit because
the kernel's own helper happens to use it. Capped at 5000 so a typo is a pause
and not a machine that looks hung.

`st_poll_key(k, ms)` in libstrange.h is the shape almost every interactive program
wants: look for input for up to N ms, carry on either way.

**angle.self did not crash. It left before you could touch it, and the second
bug meant you could not have quit anyway.**

- **`if (++idle > 90)` counted poll ITERATIONS as a timeout.** `read_key()` on an
  empty queue returns instantly, so 90 of those is a few milliseconds of
  spinning. The live loop dropped a person straight back to the desktop with the
  corridor still on screen and nothing faulted. **Counting iterations to implement
  a timeout is not a timeout** -- it is however long a thousand calls happened to
  take. Now `idle_ms`, via `st_poll_key`.
- **`case 'q': case 'Q':` was inside a `ScanCode` switch.** `'q'` is 0x71 and the
  PS/2 ScanCode for Q is 0x10, so the quit key could never match. This is the
  same mistake as testing `UnicodeChar` for the arrows, in the opposite
  direction: two fields for two kinds of key, mixed up both ways. The kernel
  translates arrows to 0x01..0x0A and ESC to 0x17 *before* a `.self` sees them;
  letters keep their raw scancode and must be read by `UnicodeChar`.

**And the reason neither was caught: the only evidence was "it did not fault".**
A live loop that ignores the keyboard entirely satisfies that perfectly -- no
keys means no movement means no crash. `angle.self` now prints
`angle:live frames=N x=.. z=.. exit=..` on the way out, and `angtest.zsh` sends
real keys into the loop and asserts the player MOVED. Start is x=0, so a non-zero
x is proof the turn keys were read; headless draws exactly one frame, so
frames>1 is only reachable with keys.

```
angle:live frames=45 x=1.0 z=-25.6
PASS: live loop took keys -- frames=45, player moved to x=1.0
```

Both directions: keys drive it and `Q` quits; no keys leaves after exactly
4000 ms with ALL PASS and the desktop up. Regressions after the table grew:
t_dyn, t_map, angle, sw3d, t_app3d, t_drv ALL PASS, 0 faults, desktop up;
dynbad 14/14.

**`f1()` exists because `put_fixed()` writes into a caller's buffer and cannot be
used twice inside one `printf`** -- both arguments would be the same pointer.
Four rotating static buffers.

### StrangeFS -- `kernel/fs/sfs.{c,h}`, and the HOST TEST that makes it possible

**The ESP stays FAT. That is not a preference.** OVMF is the firmware and it
reads `/EFI/BOOT/BOOTX64.EFI` off the ESP itself; a filesystem the firmware
cannot read is a machine that does not boot. StrangeFS is the DATA partition,
written to whatever raw GPT or MBR partition it is pointed at.

**Inode-based, not another FAT32.** Three things it does that FAT32 structurally
cannot: **holes** (an unwritten range reads as zero and costs nothing -- FAT32 has
no "first cluster", so an unwritten range has no representation to fudge), a real
**rename** (FAT32 has no rename primitive at all, which is why the editor app
does copy-then-delete and loses the file if it dies between), and **names up to
255 bytes** with no 8.3 constraint. Block size 4096 (one page, 8 sectors), so a
block I/O never straddles.

**Three rules, all of which are load-bearing.**

1. **Block 0 is never a valid block.** So 0 is the universal "no block" and every
   inode pointer field needs no validity bit. The superblock *is* at block 0, so
   it gets its own raw I/O path rather than weakening the rule for everyone --
   carving block 0 out for one structure undoes it for every caller.
2. **A directory entry never spans a block boundary.** Costs wasted tail space in
   every directory block and buys: an entry is always wholly inside one 4096-byte
   buffer, so lookup/insert/remove need no code that reassembles a record from two
   reads.
3. **Metadata is read-modify-write of ONE block, to completion.** No cache lives
   across a call. Costs an extra I/O, buys not having a cache to be wrong about.

### `~/agents/strangeos/sfstest/` -- compile sfs.c NATIVELY against a RAM disk

**This is the single most useful thing in this section.** A filesystem bug found
by booting is found once. One found here can be bisected, and it runs in **one
second instead of eleven**. ASan + UBSan are on.

**Five bugs in the first twenty minutes, four of them memory errors that would
have been silent on a real disk:**

- **`sb_store`/`sb_load` read and wrote `SfsSuper` (136 bytes) as a 4096-byte
  block.** 3960 bytes of stack read past the end, on every mount and every
  format. ASan caught it in under a minute of compiling.
- **`SfsInode` is 108 bytes and the on-disk stride is 128.** `sfs_inode_put` copied
  `SFS_INODE_SIZE` bytes from a 108-byte stack struct. Now `_Static_assert`s both
  shapes against the stride, permanently.
- **`sfs_inode_put` refused inode 1** because the check was `ino < SFS_FIRST_INO`.
  Inode 1 is the ROOT. Every volume was being formatted with no root directory.
  The reserved range is inode 0 only; `ino_alloc` still starts at 2.
- **`dir_find` indexed the CALLER's string with the DISK's length** --
  `name[nlen] == 0` before comparing `nlen` bytes. Looking up `"docs"` in a
  directory holding a longer name read past a 5-byte string literal. Now it
  stops on a NUL in *either* side, which answers the same question without ever
  going past the shorter of the two.
- **`sfs_list` read its directory block out of `g_blk`, then called
  `sfs_inode_get` to stat each entry -- which overwrites `g_blk`.** Entry two was
  read from the inode table. Directories listed empty or one entry long depending
  on the inode table's contents, while lookup worked perfectly. The directory
  walkers now have `g_dirblk`, their own buffer.

**And the bug only a size bound catches:** removing an entry shortens a directory
but does not erase the bytes it used. Both walkers stopped at the block boundary
and not at `in.size`, so **a lookup for a name you had just deleted kept
succeeding forever** -- stale entries past the end of the directory.

**Two tests were passing vacuously and are the reason this is worth writing down.**

- "shrinking returns blocks" ran against a file that had been grown to 100000
  bytes -- but a *sparse* grow allocates nothing, so it still owned one block and
  had nothing to give back. The assertion passed on a file that could not possibly
  satisfy it. It now truncates a file that really owns 20 KB.
- "the copy has the same contents" copied a file that had been **created but never
  written**, then compared two empty buffers with `memcmp(a, b, 0) == 0`. True.
  It now writes to the source and asserts the copy is not empty.

**Status: 64/64 on the host test, clean under ASan and UBSan.** Boot-verified only
as far as "adding it does not regress anything" (t_dyn and angle still ALL PASS,
0 faults, desktop up) -- **it is not yet wired to anything.** No installer target,
no `fat32_locate` replacement, no app migration.

`rtc_epoch()` added (`kernel/lib/rtc/rtc.c`) because a volume serial needs a
number and `rtc_format_*()` only produces strings nothing can sort.

### Settings is TABBED, `allow_kernel_apps` gates `exec --full`, and About is real

`kernel/lib/sysconfig/sysconf.{c,h}`, `kernel/apps/settings/settings.c`,
SysTable unchanged. **NOT verified on screen -- see the note at the end.**

**`sysconf` persists to `/SYSCONF.CFG`, and the defaults live in CODE.** A missing
file is not an empty configuration, it is "use the defaults", and the defaults are
in the table where they can be read. That matters for the security one: "absent"
must mean "off" and never "uninitialised". Loading fills the defaults
unconditionally and the file can only *narrow* them, so a truncated file still
yields a complete configuration.

**Only KNOWN keys are accepted from the file.** Appending lines to create
settings would mean the config file can create capabilities, and it is the least
trustworthy input in the system.

**`allow_kernel_apps` is OFF by default and gates `exec --full`**, with a message
naming the setting that would change it. `AUTORUN.FULL` is **exempt, and the
reason is worth stating because the obvious objection is "then it is security
theatre":** it is a file on the ESP, and the ESP is on the same disk as the
settings file. By the time the kernel reads it, whoever could write that disk has
already won. A switch stored there cannot be the thing that stops them. What it
*does* stop is a person at a prompt who did not mean to type `exec --full`.

**Settings has three tabs** -- Personalization, System, About -- and it is
clickable. The tab strip, the theme rows and the toggle rows all record their
rects during `draw()` and the mouse handler reads those back; a hit test that
derives its own coordinates is a hit test that ends up 4px from the thing it
tests, which shows up as "the click feels wrong" and nothing a test can catch.

**A click on a theme row applies it immediately.** Select-then-Enter is the
keyboard convention forced onto a mouse.

**About shows things that were MEASURED, not strings that were typed in:**
resolution from `gfx_width/height`, disk from the ATA device the kernel actually
found, driver count from the registry, plus the `allow_kernel_apps` state. A
version string nobody updates is worse than no version string.

**Right-click is now Settings > Personalization / System / About**, and "About
StrangeOS" opens the About tab instead of a "Coming soon" placeholder -- which is
what `settings_want_tab()` exists for. Opening Settings and hoping the user finds
the tab is why every desktop ends up with a separate About window.

### THE TEST GAP THAT CAUSED THE TRIPLE FAULT

**Every automated check in this tree stopped at `launching desktop...`.** Not one
opened a window, clicked anything, or moved a mouse. That is why a kernel whose
`wm.c` read `app->open` at +24 and `app->mouse` at +56 -- against app objects
compiled the day before at +16 -- passed every single test and still gave the user
a blank StrangeShell and a #GP on drag.

`~/agents/strangeos/guismoke.zsh` exists for this: it opens a window, drags it by
the title bar, and asserts on SCREENSHOTS rather than on the serial log, because
the failure mode is visual and the shell draws to the framebuffer not COM1.
Verifies with ink measurement (fraction of non-background pixels in a crop) so
"opened a window" and "opened a window and drew something" are different claims.

```
desktop ink: 51.641%   shell ink: 33.0957%
exceptions: 0
PASS: a window opened, drew, and moved with no fault
```

**`setshot.zsh` (Settings tabs + the `exec --full` refusal) is written and BROKEN.**
It could not navigate to StrangeShell: the desktop's initial focus is
`F_TASK_START`, so Enter opens the START MENU, and three attempts landed in Polls,
then Mail, then nothing. The screenshot step also stopped writing files and the
stale PNGs made every attempt look like it had run. **`exec --full`'s refusal is
therefore UNVERIFIED.** The code is small and the message is in the binary; that
is not the same as having seen it happen.

### A SECOND PROGRAM COULD NOT mmap -- two bugs, and the mmap flag constants were one

`angle.self` ran fine once. Run it (or anything that mmaps) a **second time in the
same boot** and the second program failed at its first `mmap` with `(void*)-1`, then
wrote through it: `#PF err=0x15`, a fault storm, "EXCDISPATCH reached", and a
kernel that had to kill the program. The user hit this from a cold boot and it
looked like a crash.

**Bug 1: THE mmap FLAG CONSTANTS WERE NEVER THE SAME ON BOTH SIDES.**
The kernel has `MAP_PRIVATE 0x02` / `MAP_ANONYMOUS 0x20` in `kernel/exec/self.h`.
`angle.c` had its OWN private copy with `MAP_PRIVATE 1` / `MAP_ANONYMOUS 2` -- and
2 is `MAP_PRIVATE`'s bit, not anonymous. So `MAP_PRIVATE|MAP_ANONYMOUS` computed to
3, the kernel's `flags & MAP_ANONYMOUS` came out zero, and **every mmap from a
program taking its constants from the wrong header was refused as "not
anonymous"**, silently, with `(void*)-1` as the entire error report.

Two copies of a constant that crosses a syscall boundary, disagreeing. Now they
live only in `lib/libstrange.h` and match the kernel exactly, with a comment
saying so. `t_map.c`, `sw3d.c` and `t_app3d.c` all had the right values already;
only `angle.c` was wrong, which is why this was invisible until a *second* run.

**Bug 2: THE ARENA WAS NEVER RESET, AND TEARDOWN DID NOT RELEASE.**
`s_mmap_init()` ran once in `self_init()` and never again, so `g_mmap_next` -- a bump
pointer -- carried run one's high-water mark into run two. Then, even after
resetting the pointer, the second program asks for exactly the addresses the first
one used, and `paging_make_user()` fails on a range that already has user pages in
it.

Three separate fixes, and the order of the last two is the trap:
- `s_mmap_init()` is called from the load path, alongside `dyn_forget_all()`.
- `mmap_release_all()` unmaps every recorded VMA and is called at teardown.
- **And it is called from the HANDOFF path, before `return self_run(next)`** --
  because that return skips the teardown entirely. Releasing first, then running
  the successor, is the only order that works; the other way round reclaims the
  same addresses into an arena about to be handed out again.

**NOT FIXED: the second program in a handoff chain still gets `(void*)-1`.**
Verified with `t_mmap2`, which mmaps two 8.3 MB buffers and then hands off to
`t_map`: run 1 passes all five checks, run 2 fails its first mmap. The release call
is in place and `vma_add()` is called, so the remaining suspect is
`paging_unmap_page()` not actually dropping the user mapping -- the fast path in
`paging_make_user()` returns -2 on any absent parent entry, and a 4 KB mapping
forces a split, so re-mapping over a split table needs the general loop to be
idempotent in a way it may not be. **That is the next thing to read, and it is
`kernel/mem/paging.c:875`.**

Note that a *single* program run is unaffected, and `angle.self` still passes --
which is what the user actually needed. `t_mmap2.self` exists as the probe.

### `.sth` -- the window theme format (DESIGN ONLY, no parser)

`kernel/lib/theme/theme_sth.h`. **A THEME IS NOT A COLOUR PALETTE.** A palette is
a set of colours; a theme is a set of decisions about how a window is BUILT --
border thickness, gaps, shadow, blur, opacity, animation, and what it looks like
unfocused. Colours are the smallest part and the part everybody agrees on.

**`type` is the window chrome, and it is one key:** `win11` (centred title bar,
square corners, shadow, acrylic), `ubuntu` (left title bar, rounded corners, warm
accent), `mac` (traffic lights top-left, no border, heavy shadow, blur). It changes
the GEOMETRY -- where the title bar sits, whether there is a border, corner size,
button side, default shadow and blur. Every other key is an override on top of the
type's defaults, so `type=mac` then one key is a whole theme.

**Sections, not flat:** `[general]`, `[decoration]`, `[window]`, `[rule]`,
`[animation]`. `[rule]` entries are `matcher=... key=value` with first-match-wins.

**Alpha is allowed** (`#rrggbbaa`) because shadows and opacity are meaningless
without it, and a theme that cannot say "this border is half there" is a theme with
a lie in it.

**NOT here, deliberately:** keybinds (a theme is a look and geometry, not a set of
keys -- mixing them is how a theme file becomes a file nobody dares edit),
per-monitor rules, image assets, scripting, conditionals beyond first-match-wins.

Bezier curves are CSS cubic-bezier control points (`bezier=ease_out 0.16 1 0.3 1`).
Unknown keys are an ERROR, not a skip -- a typo in a window theme is a theme that
does not describe windows. A full macOS-style theme is 41 lines.

### A `VIRGL_CCMD_CLEAR` is WRITTEN AND THE HOST REJECTS IT -- read this first

`kernel/kernel.c` builds and submits a real four-command stream (68 bytes):
`PIPE_RESOURCE_CREATE`, `BIND_OBJECT`, `SET_FRAMEBUFFER_STATE`, `CLEAR` to
opaque red. It is submitted correctly and the guest's view is perfect:

```
virtio: res3d      rc=00 resp=00001100
virtio: clear stream bytes=0068 rc=00 resp=00001100
virtio: VIRGL 3D CONTEXT OK
virtio: res_flush  rc=00 resp=00001100
```

**And virglrenderer refuses it.** On QEMU's stderr:

```
vrend_resource_create, Illegal resource parameters, error: Got height=256, depth=1, expect (1,1)
context 1 failed to dispatch PIPE_RESOURCE_CREATE: 22
vrend_decode_ctx_submit_cmd: context error reported 1 "stros3" Illegal command buffer 393520
```

**`virgl_hw.h` is unobtainable from this sandbox, so the `VGL_*` operands are
guesses and guesses are why it fails.** Verified this session:
`gitlab.freedesktop.org` (both `/raw/` and `/api/v4/`), `salsa.debian.org`,
`gitlab.archlinux.org` and `archive.softwareheritage.org` all serve an **Anubis
anti-bot challenge** instead of the file; `cgit.freedesktop.org` 503s and then
times out; no GitHub mirror carries it. The installed package is
`virglrenderer 1.3.0-2` and `pacman -Ql` shows it ships **only**
`/usr/include/virgl/virglrenderer.h` -- the renderer API (create context, create
surface, submit buffer), **none of the command-stream encoding**. This is not
Debian: there is no `apt`.

**Do not spend the session re-searching for that header.** Get
`include/virgl_hw.h` some other way (a machine that can reach freedesktop, or an
Arch source tarball) and the values are a one-place edit: every unverified
constant is in the block marked `UNVERIFIED virgl wire constants` in
`virtio_gpu.h`, and nothing else has to change.

**Two findings from this that are worth more than the CLEAR.**

- **`RESOURCE_CREATE_3D` returns `RESP_OK_NODATA` even when virglrenderer
  refuses to create the resource.** This was proved by bisect: with the command
  stream emptied to zero bytes the `Illegal resource parameters` line is *still*
  there, so it comes from `RESOURCE_CREATE_3D`, not from the virgl stream. The
  resource does not exist and every later command naming it operates on nothing,
  while the guest log reads `res3d rc=00 resp=00001100` the whole time. **Set
  `array_size` to 1, not 0** -- 0 is rejected -- but even 1 does not clear it.
- **So `OK_NODATA` proves the stream was *parsed*, and nothing else.** It does
  not mean a resource was created, a framebuffer bound or a pixel written. The
  only evidence any of that happened is QEMU's stderr, and the only evidence a
  pixel changed is reading the target back. The stderr is the whole reason the
  last few hours were not blind: `-display egl-headless,gl=on ... 2>file` is what
  turns a wrong encoding into a sentence instead of a shrug.

**Two more traps in this that cost a build each.**

- **The kernel must not contain the C type `float`.** One `float` parameter
  pulls in the MSVC helper sentinel and the link fails with
  `undefined symbol: _fltused`. The CLEAR colour is written as raw IEEE-754 bit
  patterns (`VGL_F32_ONE 0x3f800000`) for that reason, which is also the honest
  encoding: it is a wire format, not arithmetic.
- **`GpuCmdResourceFlush` and `GpuCmdSetScanout` were both missing their
  `GpuHdr`.** They claimed 48 bytes and were 24. Nothing caught it because
  neither had ever been sent. Compare against
  `~/agents/strangeos/virtio-spec/gl_virtio_gpu.h` (QEMU's own
  `include/standard-headers/linux/virtio_gpu.h`, which *is* fetchable) before
  adding a struct, not after.

**The build check that hid both of those.** `make ... | grep -E 'kernel\.c|virtio'
| grep -E 'error'` reported nothing while `lld-link` was failing, because the
link error names neither pattern in the first grep's eyes in the way assumed, and
`disk.img` was then left holding the *previous* build -- which booted, printed a
plausible banner and was 100% stale. Verify the artifact, not the log:

```zsh
make 2>&1 | tail -5 | grep -i error
strings -a StrangeOS.efi | grep -c 'clear stream bytes'        # must be 1
mcopy -i disk.img ::/EFI/BOOT/BOOTX64.EFI /tmp/x.efi -o && strings -a /tmp/x.efi | grep -c 'clear stream bytes'
```



### `angle.self` -- a corridor you walk out of, and the matrix bug it found

`angle.self` turns 90 degrees and walks to an exit that shows a title screen.
First thing built on libsw3d's **camera and world-space quads** rather than its
hardcoded spinning cube: `sw3d_camera_set`, `sw3d_target_set`,
`sw3d_quad_world`, `sw3d_plane_z`, `sw3d_plane_y`. All reached by `dyn_bind`.
`angle:ALL PASS`, 0 faults, desktop up.

**The projection was applied in the WRONG ORDER the whole time.** `mat4_apply()`
is **row-vector** (`v * M`), so a point is transformed *left to right* and the
projection must be **rightmost**. It was leftmost:

```c
g_viewproj = mat4_mul(proj, ... T ...);               /* = P * T * Ry * Rx  WRONG */
Mat4 mvp    = mat4_mul(proj, mat4_mul(view, model)); /* same bug */
```

so `w = -z_world` and the view translation never reached it. Two silent
consequences: every cube vertex at `z=+1` got a **negative `w`** and was thrown
away as "behind the camera", so **half the cube was never drawn**; and what
survived was depth-tested against a `w` unrelated to distance from the eye, so
the depth buffer compared the wrong quantity. Correct order is
`((T * Ry) * Rx) * P`. **The cube went from 6240 to 84866 lit pixels when this
was fixed** -- a 13.6x jump, because half of it had always been missing.

**"N pixels lit" cannot catch this.** It counts non-black pixels, and a
wrong-but-nonempty render satisfies it exactly as well as a right one. Every test
here that only counts *is drawing* needs a companion that checks *what*:
`angle.self` counts pixels matching the **exit panel's colour** (bright and warm)
rather than merely non-black. The first version checked "not blank" and passed
with 333905 pixels of **side wall**, player nose-first against it.

**Three more bugs this found, all in the new code:**

- **`sw3d_quad_world` drew only ONE of a quad's two triangles.** The projection
  loop was bounded by `nv < 3` into a 3-element array, so `nv == 3` was true
  for every input and the four-corner fan beneath it was **unreachable**. One
  triangle covers half a quad, which is not obviously wrong on a spinning cube;
  it surfaced as a missing exit panel at the end of a corridor.
- **Colour was cast to `u32` unclamped.** A shade over 1.0 does not saturate, it
  shifts bits out of red and into green, so an over-bright surface turns the
  wrong colour. And a negative float cast to unsigned is undefined.
- **A floor is not a plane of constant z.** The level drew its floor as
  `sw3d_plane_z(-3, 0, 3, 4, z)` -- a quad at constant `z` spanning the full
  height of the room, i.e. a cross-wall every 4 metres, one of which landed
  **exactly coplanar with the exit panel**. Equal depth is rejected by
  `tri_raster` (`if (iz <= zb[idx]) continue;`), so the floor always won and the
  exit was never drawn at all: **0 pixels** of it. Hence `sw3d_plane_y`.

**Near-plane clipping is not optional here.** A floor quad runs the length of the
room and the eye is 1.65 above it, so as soon as you walk past any part of one,
its corners straddle `w == 0`. Rejecting a straddling triangle makes the floor
vanish underfoot; accepting it divides by a `w` that changes sign and paints a
stretched wedge across half the screen. `clip_near()` is Sutherland-Hodgman
against one plane, turning the quad into a 3- or 4-gon.

**No backface culling, deliberately.** Culling needs correct winding, and
getting the winding wrong on a room you are standing inside makes a wall
invisible from the only place you ever view it. The depth buffer makes draw order
irrelevant, so not culling is both simpler and harder to get wrong.

**An interactive program cannot be boot-verified, and that is not a small thing.**
The harness has no keyboard, so "walk to the exit" blocks forever and the log
looks exactly like success. So movement is factored into `turn()` and `walk()`, a
**scripted path** drives those same functions, and every step prints. A human
gets live control on top. The live loop **bails out after 90 idle frames**: the
first version spun to a 4000-frame limit at about half a second a frame, the
harness killed the VM mid-wait, and the desktop never came up. A key resets the
counter, so a human keeps it alive and a boot without a keyboard leaves promptly.

**userland `printf` has no `%f`.** Only `%d %u %x %p %s %c %%`. Every `%.1f`
printed the literal text, so the position readouts were blank -- which is exactly
how the turn came out **backwards** and went unnoticed: the log said nothing, the
walk just stopped against a wall. `put_fixed()` scales to tenths and prints by
hand. With the width-specifier trap below: *a test that prints nothing is a test
that cannot fail.*


---

### How this was diagnosed, and the traps it left behind

**Read this before theorising about a similar bug. The obvious theories are all
dead, because the values have been measured directly and they are right.**

The obvious way to diagnose this is to print things, and **that does not work**:
the bug vanishes whenever a diagnostic is added to the failing branch. Instead,
boot the failing build and read the GUEST'S MEMORY through QEMU's monitor, which
needs no code change and therefore works on a build that genuinely reproduces.
`~/agents/strangeos/monboot.zsh` does this (it keeps the VM alive instead of
killing it at the desktop) and `~/agents/strangeos/peek_lib.zsh` is sourced by it
to locate the kernel's own base and decode the loader's state. Measured, in one
boot, from the FAILING run:

- **The mapped library is correct.** At `bias + 0x3E78` (libdyn_init.so's
  `.init_array`, bias `0x42400000`) sits `0x0000000042401020` — correctly
  RELR-relocated, and a valid pointer inside the user window.
- **`DT_INIT_ARRAY` = `0x3E78`, `DT_INIT_ARRAYSZ` = `8`** in the library's
  dynamic section, so `n == 1`.
- **The loader's own record is correct.** `static LoadedLib L[8]` lives at
  runtime `0xBD1F8000 + 0x12F6AB0`. `L[2]` holds `bias=0x42400000`,
  `span=0x4078`, `T.init_array=0x3E78`, `T.init_array_sz=8`,
  `T.present=0x020000380A900FE4` — bits 25 and 27 both set, i.e. both
  `DT_INIT_ARRAY` and `DT_INIT_ARRAYSZ` recorded present.
- **It ran ONCE**: `g_loaded == 3`. `L[3..7]` are all zero.
- **`g_err` really does hold** `'while initialising: DT_INIT_ARRAY entry out of
  window'`, so the message is not stale or overwritten by the caller.
- **`run_init`'s machine code is correct**, disassembled out of live guest
  memory: `T.present` at `+0xb0`, `T.init` at `+0x60`, `T.init_array` at `+0x68`,
  `T.init_array_sz` at `+0x70`, `n = sz>>3 = 1`, the entry loaded by
  `mov (%rbx,%rax,1),%rax` with `rax = bias + init_array`, and the window test's
  branch polarity correct (valid values fall through to `call *%rax`; only
  out-of-range values reach the refusal).

Every one of those says the loader had no reason to refuse. It refused anyway.
**All of it is post-mortem, which is the only gap left** — which is why the live
work now uses gdb: break on the window test and on the refusal path and read the
registers at the decision, and set a watchpoint on `0x42403E78` to get the
write *history* of that slot rather than its final value.

**The most useful single fact remains that it is deterministic in BOTH
directions** — and note the corollary, which cost hours: **instrumentation
cannot capture the failing values.** Every attempt to print them returns the
PASSING values. Do not re-add diagnostics expecting new data.

**A trap when reading guest memory.** The kernel base is *not* fixed and must be
found per boot; and the addresses in `kernel.map` for `.data`/`.bss` are **not**
RVAs — `g_err` at map address `0x1412f58d0` is RVA `0x12F58D0`, a 19 MB offset,
because `.data` has a virtual size of `0x1292740`. Adding the map address to the
base instead of subtracting the preferred base lands ~19 MB out and returns a
page of zeros, which looks exactly like an all-zero data structure.

**THE MOST USEFUL SINGLE FACT: it is deterministic in both directions.**

| build | result |
|---|---|
| no diagnostics | **0 / 15 pass** |
| a ~40-instruction string-formatting block in the failing branch | **12 / 12 pass** |

Same logic, same optimisation level, differing only by dead code in a branch
that is not taken. That is undefined behaviour, and it means **instrumentation
cannot be used to capture the failing values** — every attempt to print them
flips the outcome. Do not spend an hour re-adding prints expecting different
data; that has been done several times. It also reproduces from a **pristine
`git worktree`**, so it is not a stale-artifact problem in one working tree.

Ruled out, each by measurement:

- **pmem frame reuse.** `pmem_free_frame()` has no caller anywhere in the tree,
  so the free list is always empty and `pmem_alloc_frame()` only bumps.
- **Stale image / racing VM.** The embedded library extracted from `t_dyn.self`
  md5s identically to the on-disk `.so`, and `autorun.zsh` kills only the VM it
  started.
- **`mkrelr.py`.** Correct — verified by round-tripping its output through a
  decoder written independently of the encoder.
- **Guest memory size.** 1G does not boot; it makes a negative test that should
  be *refused* report the library as *loaded*. That mimicked this bug and is
  not it. `SELFMEM` stays at 4G with a warning.
- **Strict aliasing.** `-fno-strict-aliasing` on `dynload.c`: still 8 / 8 fail.
- **Optimisation level.** `-O1` on `dynload.c`: still 6 / 6 fail.

Structural changes that landed and are correct regardless (all in
`kernel/lib/dynload/dynload.c`):

- **`PT_DYNAMIC` is now decoded ONCE**, into a zeroed `DynTags` record with a
  **presence bitmask** (`decode_dynamic`). There used to be four independent
  walks — `read_dyn_tables`, the `DT_INIT*` loop, the `DT_RELR` loop, and
  `apply_relocs`' tag switch — which had nothing forcing them to agree. glibc
  caches pointers into `l_info[]` and musl's `decode_vec()` re-zeroes on every
  call; both do this deliberately.
- **`load_u64()`** reads eight bytes through a `void *` rather than casting to
  `UINT64 *`. glibc documents that licence in `elf/dynamic-link.h`: casting a
  computed address to a pointer-to-a-type asserts alignment, and the compiler is
  entitled to drop alignment tests and use word instructions.
- **`LoadedLib` is `static`**, not a local array. No production loader keeps a
  per-object record array in a local frame.
- **`find_dynamic()` takes the program header table read from the FILE.** It was
  doing `bias + eh->e_phoff`, adding a load bias to a *file* offset — masked
  only because these libraries' first `PT_LOAD` has `p_offset == p_vaddr`.
- **`fail_prefix()`** prepends context instead of overwriting, because the caller
  flattening `run_init`'s three refusals into one message is why this took so
  long to diagnose. Fix that regardless.
- **`DT_RELA` and `DT_RELR` are stored as VADDRs, not rebased**, because their
  use sites bounds-check them against the library's span. Getting this backwards
  when the single decode landed moved the failure from "initialising" to
  "relocating".

**A lesson worth keeping:** while removing a diagnostic, a scripted edit cut the
`load_u64()` call and left `UINT64 v;` read with no initialising store. The
compiler said so (`-Wuninitialized`) and it was fixed immediately — but that is
*exactly* the shape of this bug, and it is the first thing to look for in any
future occurrence: a variable read before it is definitely written.

### Parallel work: one worktree per agent

**The repo is under git** (branch `main`, one commit). Agents working at the
same time must NOT share one directory: `disk.img` and `ovmf/OVMF_VARS.fd` are
both written by the RUNNING VM, so two boots on one image interleave their
writes and both come out wrong — and a corrupted image is indistinguishable from
a code bug, which is exactly how a working build got blamed for a failure
earlier. `git worktree` gives each worker its own directory, image, NVRAM and
branch, so there is nothing left to collide.

```zsh
cd ~/agents/strangeos
./wt.zsh new probe      # worktree on branch 'probe', built (58 s)
./wt.zsh list
./wt.zsh merge probe    # merge a worker's branch back into main
./wt.zsh rm probe
```

Worktrees live in `~/agents/strangeos/wt/` — deliberately OUTSIDE the repo, so a
stray `git add -A` in the main tree can never sweep one in. A fresh worktree has
no `disk.img` until it runs `make`, which is what creates it; booting without
that fails for a reason that has nothing to do with the code under test.

**Two things about subagents that were got wrong and are worth knowing:** they
**do** have a working `shell` tool, and they **can** build and boot. An agent
once reported it could not execute commands because it probed `tools.shell`
*inside code-mode*, where the tool proxy returns `typeof === "function"` for any
name it is asked about, and then read the resulting `ReferenceError` as proof of
absence without trying the real top-level tool. Test before assuming.

### The test harnesses were 45 seconds per case, and it was the harness

`autorun.zsh` ran `(timeout -s KILL 45 qemu ...)`. **QEMU here is headless and
never exits**, so every test waited the full 45 seconds no matter what it had
already printed. `dynbad.zsh` is 14 cases, so ~10.5 minutes; a full session ran
over an hour. The kernel prints everything worth seeing long before that, and
`launching desktop...` is the last milestone.

- **`autorun.zsh` polls the serial log and kills the VM the moment the boot is
  provably finished.** 45s -> 11s per case.
- **The poll forks nothing.** It used to run `grep -q` per iteration; the forks
  cost about 4 seconds of the 11. It reads with `$(<file)` and matches with zsh
  pattern operators.
- **No global `pkill`.** It killed every QEMU on the machine, which is *why* the
  cases could not be run in parallel, and it is AGENTS.md's own self-matching
  trap — it killed the shell issuing it, twice, while writing this.
- **`dynbad.zsh -j N`** runs cases concurrently, each with a private
  `disk.img` and OVMF NVRAM copy, because both are written by the running VM.

**14 cases: 630s -> 26s (24x).** Single case 45s -> 11s.

Three ways that went wrong first, all of which *looked* like the speed-up working:

- `while (( $(jobs -p | wc -l) >= JOBS ))` is **not a throttle**. The command
  substitution runs in a subshell with no jobs of its own, so the count was
  always zero and all 14 VMs launched at once. Wall clock was *identical* to a
  throttled run and CPU sat at ~150%. Replaced with an explicit PID list.
- Counting results with `pass=$((pass+1))` inside a background job reported
  **"0 passed, 0 failed" immediately after fourteen passes** — a background job
  cannot modify its parent's variables. Verdicts go to a file now. A tally that
  always says zero is worse than no tally: it looks like a result.
- Cutting guest RAM to 1G "worked" (fewer stalls) and was **silently corrupting
  the run**, as above.

**The ceiling is that the guest is timer-bound, not CPU-bound.** A single boot is
~6s of CPU across ~11s of wall clock, so eight parallel boots saturate at about
four cores and more parallelism buys nothing. `~/agents/strangeos/boottime.zsh`
prints the log with elapsed seconds. The largest single item is a hardcoded
`kernel_stall(2000000)` in `kernel.c:222` — two seconds of every boot, about 20%,
spent sleeping before `ExitBootServices`. It is not removable as it stands:
`ebs_commit()` has no retry, so if EBS fails the kernel halts, and that stall is
the only margin. The right change is to shorten the stall *and* give
`ebs_commit()` a retry loop, which is both faster and more robust than either
alone. That is kernel work and was deliberately not done under a "make the
harness faster" heading.

### The makefile has no header dependency tracking

Editing a `.h` does **not** rebuild the `.c` files that include it. A fix in a
header can appear to do nothing at all. `touch` the `.c`, or `make clean`.
This cost real time: the `ELF_R_SYM` fix was in `dynload.h`, `make` reported
success, and the behaviour was unchanged.

### Ring 0's exit depended on `rbx` surviving the program

**`t_dyn` is the first ring 0 program that trips this, and it is a
pre-existing bug**, not something the dynlib work introduced.

`self_returned_ring0` loaded the kernel stack from `g_self_kern_rsp` and then
jumped to `self_call_ring0_epilogue`, whose **first instruction is
`mov rsp, rbx`** — making the load dead code and leaving the exit dependent on
`rbx`. `rbx` looks safe: it is callee-saved in SysV and the program hands it
back. **At ring 0 a `.self` calls the kernel handlers directly**, so every
`SYS->puts` is a real MS-ABI call, and **MS-ABI treats `rbx` as volatile**.

Two fixes, both needed:
- `self_call_ring0_epilogue` was split so `self_returned_ring0` jumps **past**
  `mov rsp, rbx` to `self_call_ring0_restore`, which pops without touching `rsp`.
- **`self_call_ring0` now publishes `g_self_kern_rsp`.** It previously did not —
  only the ring 3 entry did — so the ring-0 exit was reading a stale global, or
  0 if no ring 3 program had run this boot. Without the first fix this bug was
  invisible; without the second, fixing the first makes it *worse*.

The symptom is the worst kind: the program runs, prints its results, reports
`prog_exit called`, and the machine stops there. `t_exit` round-tripped by luck
because its `rbx` was untouched; `t_dyn` makes more kernel calls than any earlier
ring 0 program and one of them leaves `rbx` elsewhere.

## 5b. `.self` games (userland/)

Eighteen `.self` programs build into `disk.img`. Three are games, one is a
launcher.

| file | what it is |
|---|---|
| `pong.self` | vs the machine, or 2 players. Rally speeds up 4% per return. |
| `snake.self` | grid snake, walls fatal. Rainbow body, eat flash, death burst. |
| `tetris.self` | 7 tetrominoes, ghost piece, standard scoring. |
| `gamecenter.self` | menu: launches a game, shows best scores. |
| `hello.self`, `t_*.self` | probes for the harness. |

**`gamecenter.self` really launches.** `SYS->spawn_next(path)` is a hand-off, not
a spawn: it records the name and returns, and `self_run()` runs the successor
once the current program has returned. It cannot be a nested call — every
`.self` loads at the same `load_base` and uses the same stack window, so a
child running inline would map its text and bss over the caller's, on top of
the stack it is standing on. Depth-limited to 4 (`SELF_HANDOFF_MAX`).

**Keyboard scancodes.** `kernel/hw/kbd.c` translates PS/2 set-1 arrows to
`extended_to_uefi` values *before* a `.self` sees them, and reports ESC as
`0x17`:

```
Up 0x01  Down 0x02  Right 0x03  Left 0x04  Home 0x05  End 0x06
PgUp 0x07  PgDn 0x08  Insert 0x09  Delete 0x0A   ESC 0x17
```

The raw codes (`0x48`/`0x4B`/`0x4D`/`0x50`) never reach a `.self`. Testing for
those silently killed the arrow keys, and testing `0x01` for "escape" made every
arrow key quit the game. Use the `SC_*` defines at the top of each game.

**Scores** live in `<tag>.hi` in the root directory — `st_score_load()` /
`st_score_save()` in `userland/lib/libstrange.c`. `st_score_save` keeps the
larger of the two, so a game can call it on exit without tracking a best.

**SysTable is now `0x168`** — appended `gfx_draw_circle`, `gfx_fill_ellipse`,
`gfx_fill_rounded_rect`, `spawn_next`. Both `SysTable`s assert the size and
every field offset. Append only; never reorder.

**ESC does not quit.** In all three games ESC opens the shared settings overlay
(`st_menu()` in `userland/lib/libstrange.c`); `Q` quits, and the overlay has its
own Quit row. A row is a `Setting` bound to an `int *` the game reads directly,
so a change lands on the next frame with no copy-out step — adding a setting is
one line in the game. Current options:

- **pong**: ball speed, paddle speed, difficulty (Easy..Brutal), mode. The
  `DIFF[]` table sets the bot's speed as a percentage of the ball's, its
  deliberate lead error in px, and how long it takes to notice a new angle.
- **snake**: steps/sec, solid vs wrap walls, rainbow body.
- **tetris**: gravity multiplier, start level, ghost piece on/off.

**Snake turns are queued, not applied on the keypress.** `turn_push()` takes a
direction, `turn_apply()` takes the *oldest* that is not a 180, once per step.
A 180 stays queued rather than being dropped. A single "last turn" int does not
work: a press either applied (wiping the pending one) or was refused (leaving
`dir` alone), so a deferred turn could never become legal — the slot was dead
code.

**Tetris draws all `ROWS + HID` rows.** The HID rows are real play space that
`fits()`, `lock_piece()` and the game-over test all count. They used to be
unpainted, so blocks could stack in rows the player could not see.

**Pong's court is deliberately plain**: one flat fill, centre dashes, two
paddles, one ball. Do not add a horizon, a mirror floor or a perspective grid —
that was built and then reverted; it read as a different game. "Mirror" refers
to how a bounce *feels*, not to a reflection layer.

The only light is `glow_disc()` around the ball plus the bounce flash ring.
There is no alpha, so `glow_disc()` **must clamp `t` to 255**: `mix()` uses
`(255 - t)` as the background's channel weight, so `t > 255` makes that negative
and the channels wrap into rainbow rings.

`BALL` is 7 and the wind trail is `TRAIL_PCT` = 60% of the ball's radius.
`TRAIL_GATE` is 3px, not 6 — at 60% of a 7px ball each trail dot is only a
couple of pixels across, so sampling every 6px left a dotted line rather than a
streak.

## 5c. GUI apps: Files + Editor (this session)

Two apps, sharing one browse layer.

**`kernel/apps/files/`** — file manager, and it is what the desktop's "This PC"
icon was a "Coming soon" placeholder for. Browse with arrows, `Enter` opens a
directory or hands the file to the Editor, `Bksp` goes up, `n` new file, `r`
rename, `Del` trashes. Rename is copy-then-delete: there is no rename primitive
in the FAT32 driver, and the copy lands before the source is removed so a
failure cannot lose the file.

**`kernel/apps/editor/`** — text editor. Flat buffer + a line index rebuilt by
one O(n) pass per edit (a rebuilt index cannot drift out of sync with the text;
a hand-patched one can). `Ctrl+O` is a real directory browser — arrows, `Enter`,
`Bksp` to go up, type-to-filter, `Tab` for typed-path entry. `Ctrl+S` save,
`Ctrl+N` new file. Paths understand `/`.

Keys: `Ctrl+Z`/`Ctrl+Y` undo/redo, `Ctrl+A` select all, `Ctrl+C`/`X`/`V`
clipboard, `Ctrl+F` find (type to search, `Enter` next, `Up` previous), and
Shift+arrows to extend a selection. Typing or deleting with a selection
replaces it.

**Undo is an operation log, not snapshots** -- each entry holds both the bytes an
edit removed *and* the bytes it inserted. Undo and redo are different
operations, not the same one twice; an entry that remembers only one side can
undo but not redo, and a "redo" that re-applies the inverse simply undid the
change a second time. Deleting a selection is recorded as ONE entry, or undo
would have to walk back through every character.

**Binary files are refused, by content not by extension.** A NUL byte is
definitive; otherwise more than 5% control characters in the first 4 KB. The
line index and the renderer both assume printable ASCII plus newline and tab, so
"opening" binary fills the window with mojibake and strands the cursor.
Verified against real files: `.self`, `.efi` and `disk.img` are all rejected;
C sources, Markdown and makefiles are all accepted.

**`kernel/lib/fsbrowse/`** — shared by both, deliberately. Path resolution and
case handling must agree between the app that *writes* files and the app that
*deletes* them.

**`kernel/hw/kbd.h` now exposes `kbd_mod_shift/ctrl/alt()`.** Shift, Ctrl and
Alt are consumed as modifiers and never produce a key event, so an app cannot
tell `Left` from `Shift+Left` by what it is handed -- and text selection needs
exactly that. Sample the state rather than inferring it from the produced
character.

### Ctrl combinations now work at all (kernel bug)

`kernel/hw/kbd.c` tracked `g_ctrl` and **never read it** — `use_shift = g_shift`
only. Every Ctrl+key was reported to the app as the bare letter, so **no app in
the tree could bind a shortcut**. Ctrl+letter now yields the PC control codes
1..26 (Ctrl+O = 15, Ctrl+S = 19, Ctrl+N = 14).

### FAT32 8.3 traps — all three cost real debugging time

1. **Names are upper-cased and comparisons must be case-insensitive.**
   `name_to_83()` folds a-z to A-Z, so `hello.txt` is physically `HELLO.TXT`.
   Matching case-sensitively means the entry is missed, the caller concludes the
   file does not exist, and the next write *truncates it* — because
   `fat32_delete()` is case-insensitive and does find it. That is the worst
   outcome: the app said "new file" over the top of a real one.
2. **A short name cannot begin with a dot.** `.TRASH` is stored as name=`""`,
   ext=`TRASH` and reads back as `TRASH`, so looking it up by the name you asked
   for misses every time. The trash directory is `TRASHBIN`.
3. **`FAT32_NAME_MAX` is 64, not 32** — so `Fat32Entry` is 76 bytes and
   `Fat32Entry e[64]` is a 4864-byte **stack** frame, which fails to link with
   `undefined symbol: __chkstk`. Use static or heap scratch for any listing
   buffer. (Same trap cost a rebuild in the editor itself.)

### Other things worth not re-learning

- **`Window.state` is `kzalloc(4096)`** (`gui/wm.c`). A line index alone is
  64 KB, so the buffer and index must be allocated in `open()` and freed in
  `close()` — `wm_close()` does call `app->close`, so that is leak-free.
- **`launching desktop...` is printed before the desktop thread reads keys.**
  Send the first keystroke a second or two later or it is silently dropped and
  working navigation looks broken.
- **`zsh` expands every word on a `local` line before assigning any of them**, so
  `local n=$1 d="...$n..."` reads `n` while unset — fatal under `setopt no_unset`.

### Testing without a human

`./edtest.zsh` boots headless, drives the GUI over the QEMU monitor, and asserts
against **the file that comes back off `disk.img`** — that exercises the key
handler, the buffer, the line index and `fat32_write_file` together, rather than
just proving some pixels changed. `~/agents/strangeos/showeditor.zsh` and
`filesdemo.zsh` produce the screenshots. Note `edtest.zsh` does not run `make`,
so it deletes its own target file first; without that it silently tests
accumulation across runs.

### Mouse support

`wm.c` already delivers `WM_MOUSE_HOVER/PRESS/RELEASE/LEAVE` to `App.mouse` in
**window-relative** coordinates, so an app only has to convert a pixel back into
its own model.

**Editor:** click to place the cursor, drag to select, double-click to select a
word, click the gutter to select a whole line. The renderer and the hit-test
share one `ed_geom()` helper -- deriving the character grid twice, once for
drawing and once for clicking, is how a click ends up one row off and it only
shows up as "the click feels wrong".

**Files:** click to select, double-click to open, and the footer hint strip is
clickable (`Enter open / Bksp up / n new / r rename / Del trash` as five cells).

### Saving, naming, and creating files

`Ctrl+S` on a buffer with **no name opens the browser** instead of printing
"no filename". That is the point: Save on an unnamed buffer *is* how you create
a file, so you no longer have to name it before typing. `Ctrl+Shift+S` is Save As
on a buffer that already has one. `Ctrl+R` reloads from disk and **refuses if the
buffer is dirty**, rather than discarding work silently.

### StrangeShell

Prompt is `strange>` plus the working directory, abbreviated past 12 characters
by keeping the tail (`strange>..ong/path`) so a deep path cannot push the input
off the right edge. `PgUp`/`PgDn` scroll the output, which used to be impossible:
the view was pinned to `g_n_lines - max_visible`, so anything above the window
was unreachable. Scrolling back sets a "pinned" flag so fresh output does not
snatch the view while you are reading; running a command or pressing `PgDn` to
the bottom clears it. `Up`/`Down` remain history, which is why scrollback took
`PgUp`/`PgDn` rather than the arrows.

`summon` takes optional content and an optional keyword:
`summon notes.txt hello world` and `summon file notes.txt hello world` are the
same thing, and `summon dir projects` still makes a directory. It now refuses to
clobber an existing entry instead of silently truncating it.

### Still missing (deliberately, not overlooked)

- **Recycle Bin icon is still a placeholder.** Deletes are recoverable (they go
  to `TRASHBIN` with the bytes intact) but there is no UI to list or restore.
- **Directory delete and rename are refused** with a status message rather than
  half-implemented.
- **Taskbar Search is a placeholder** — no way to find a file by name from the
  desktop. (`Ctrl+F` searches inside the open buffer; that is not the same.)
- **StrangeShell has no `help <cmd>`** -- only the category listing. Per-command
  usage strings need a third field on ~90 table entries and were not written.
- **No Tab completion and no inline hints** in the shell.
- **Pipe and redirect precedence is still wrong.** `ss_run_command` handles
  redirect *before* pipe, so `cmd > f | cmd2` swallows the pipe into the
  filename. `find_top_pipe` is quote-aware for `"` but not for `'`.
- **Editor selection indicators** are the inverse-video highlight only; there is
  no caret-vs-selection distinction and no occurrence highlighting for `Ctrl+F`
  beyond the one match it selects.
- **No video, and no audio.** HDA has never had a codec respond; video would
  need a demuxer, a codec and a video driver. Not started, and it is by far the
  largest item on the list.

## 5d. SSE in the kernel, and a C compiler that runs inside it

### The FPU and SSE are now on, and the kernel keeps them per thread

`kernel/cpu/cpu.c:cpu_fpu_init()` sets four bits, and they are not
interchangeable:

| bit | why |
|---|---|
| `CR0.EM` (2) **cleared** | "FPU not present". Without this every SSE instruction takes `#NM` before it produces a value. |
| `CR0.MP` (1) set | the coprocessor is monitored, so an x87 task switch waits for the instruction. |
| `CR0.NE` (5) set | native SSE exceptions (`#XF` rather than `#NM`). |
| `CR4.OSFXSR` (9) set | **`FXSAVE`/`FXRSTOR` work at all**, and SSE is usable at CPL 3. |

`CR4.OSFXSR` is the one that is easy to miss: without it `FXSAVE` raises
`#UD`, so "SSE is enabled" and "the FPU state can be saved" are two separate
permissions and only the first one is obvious.

**Turning the bits on is the easy half. The CPU does not save XMM registers
across a context switch** -- they belong to the thread, not to the machine --
so a ring 3 program that used SSE and got preempted came back holding another
thread's registers. `kernel/sched/thread.c` therefore gives every thread a
512-byte FXSAVE area (`g_fpu_pool`, 64-byte aligned) and moves it across in
`switch_to_fpu()`, which wraps the assembly `switch_to`:

```c
static void switch_to_fpu(Thread *prev, Thread *next) {
    fpu_save((void *)prev->fpu_area);
    switch_to(prev, next);
    fpu_restore((void *)next->fpu_area);
}
```

The save/restore is in C rather than in `thread_switch.asm` **on purpose**:
the assembly would need to know the offset of the FXSAVE area inside the
`Thread` struct, and a struct layout change would then silently corrupt
every thread's saved state. C reads the pointer out of the struct, so there
is nothing to keep in sync.

**`FXRSTOR` loads the control registers too, so the area has to be
initialised.** A zeroed area restores an x87 control word of zero (every
exception unmasked) and an MXCSR of zero (every SIMD exception unmasked),
and the next SSE instruction takes an exception nobody asked for.
`fpu_area_init()` writes the CPU's own defaults: FCW `0x037F`, MXCSR `0x1F80`.

Verified: `userland/t_sse.c` (built with `-msse2` on purpose) does
double-precision arithmetic at ring 3 and prints `t_sse:val=3.5` /
`t_sse:ok`, with `cpu: fpu/sse enabled (CR0.MP|NE, CR4.OSFXSR)` in the boot
log and the desktop still coming up.

**What is NOT proven:** the ABI-level case. XMM6-XMM15 are callee-saved in
the SysV ABI, so a value held there across a call must survive a context
switch -- and proving that needs TWO ring 3 programs using SSE at once, and
the SysTable has no thread API. The per-thread FXSAVE is the standard
mechanism and is in place; the test for it is not.

### The compiler: chibicc, a libc of our own, and an assembler of our own

`userland/cc/` builds `cc.self`, a C compiler that **runs inside StrangeOS**:
it reads a `.c` file off the disk and writes a `.self` that StrangeOS can
execute.

The front end is **chibicc** (vendored at `chibicc/`, MIT, 8,916 lines),
because the brief was a *plain standard C* compiler -- no GCC optimisers, no
x86 extensions. chibicc is exactly that: standard C11, no optimiser, no
target extensions.

**chibicc's own driver is not used.** That driver is a HOST program: it
preprocesses, then shells out to `as` and `ld`. There is no `as` and no `ld`
inside StrangeOS, so the assembly goes to our own assembler, which produces
the flat image the `.self` loader wants directly. No ELF, no link step.

The pipeline:

```
C source
  -> tokenize + preprocess   chibicc/tokenize.c, preprocess.c
  -> parse                   chibicc/parse.c
  -> AT&T assembly text      chibicc/codegen.c
  -> machine code            userland/cc/asm.c
  -> a .self image           userland/cc/cc.c
```

### Three things that had to be true before any of it worked

**1. The libc is ours, and it is not `libstrange`.** `userland/cc/cclib.c`
implements stdio/stdlib/string/ctype over the `.self` file syscalls, with a
real printf (flags, width, precision, `hh h l ll z j`) because chibicc's
diagnostics need `%lx`. The headers are in `userland/cc/include/` and are
staged into the image as `CCINC/`, which is the compiler's default include
path.

**2. The SysTable moved out of `libstrange.h` into `userland/lib/sysapi.h`.**
The compiler's libc has its own `fgetc(FILE*)` and `libstrange.h` declares
`fgetc(int)` -- the same name, two different things, and a program that
included both would not compile. The ABI (the `SysTable` struct, the offset
asserts, `SYS`, the `ST_*` codes) now lives in `sysapi.h`; `libstrange.h`
includes it and keeps the app libc. One definition of the ABI, still.

**3. The kernel publishes a SECOND syscall table, in SysV.** This is the
part that is not obvious.

The kernel is built `--target=x86_64-pc-windows-msvc`, so its functions take
the first four arguments in `RCX, RDX, R8, R9` and expect 32 bytes of
shadow space. A C compiler generates **SysV** code, where the first argument
goes in `RDI`. chibicc understands only `__attribute__((packed))` and
`((aligned))`, so it cannot be told to emit MS-ABI calls, and teaching its
code generator two ABIs is a much bigger job than publishing the same
operations a second time.

So `kernel/exec/self.c` publishes a `StrangeCc` table at
**`0x50000200`** -- one page above the ordinary table, on the same
read-only user-readable page -- whose entries point at **stubs in the
trampoline page** that shuffle the four registers and go through the
ordinary gate:

```
49 89 D0   mov r8, rdx      arg3: SysV RDX -> MS R8
49 89 C9   mov r9, rcx      arg4: SysV RCX -> MS R9
48 89 F2   mov rdx, rsi     arg2: SysV RSI -> MS RDX
48 89 F9   mov rcx, rdi     arg1: SysV RDI -> MS RCX
E9 rel32   jmp <the slot's int 0xCD>
```

**The stub is SEVENTEEN bytes and the displacement is at offset 13.** Both
numbers are load-bearing. They were both wrong the first time: the template
was declared as 19 bytes (the initialiser was 17) and the displacement was
patched at offset 15, so the jump landed `0x213000` bytes off -- on a
plausible-looking kernel address. The symptom was a program that jumped into
the middle of nowhere on its **first** syscall, which looks exactly like
memory corruption and is not.

The CPU computes the target as (address of the next instruction) + rel32,
and the next instruction is one past the 5-byte `jmp`, so `next` is `s + 17`.

**The hand-written bytes are GNU `as`'s bytes.** `89` is "MOV r/m64, r64",
so the register field is the SOURCE and the r/m field is the DESTINATION,
and `REX.R` extends the source. Three of the four were wrong when they were
written by hand; the only reliable way to get them is to assemble the same
instructions and copy the bytes.

**The slot numbers are the DISPATCH indices, and they are not the case
numbers you remember.** `prog_exit` is slot **33** ((0x110-0x08)/8), not 44
-- 44 is `gfx_upload`. Every entry of the table is a pointer, so getting one
of them wrong sends the program into a completely different syscall.
```

**It is a JMP and not a CALL, and that is load-bearing.** The handler works
out which syscall was called from the return address the CPU pushes for the
`INT`, which is the address just after the `int` *inside the ordinary
trampoline*. A `CALL` would push a return address of its own and the handler
would compute the slot from that instead -- so the program would make a
different syscall than it asked for, silently.

The order of the four `mov`s is also load-bearing: `R9` is read before `RCX`
is overwritten, and `R8` before `RDX` is.

`userland/cc/include/strange.h` is what a compiled program includes:
`cc_puts("...")`, `cc_exit(0)`, `cc_open`, `cc_read`, `cc_write`,
`cc_width`, `cc_height`, `cc_present`.

### Traps in this area

- **Floating point is refused in the COMPILER'S OUTPUT, not in the
  compiler.** `chibicc/tokenize.c` is patched (guarded by
  `CHIBICC_HAS_FLOAT`) so a float constant is an error with a reason
  instead of a value the target cannot hold. The compiler itself IS built
  with `-msse2`, because chibicc's parser has functions that RETURN a
  double and that needs an SSE register to return it in.
- **`-nostdlibinc` is not optional** for the compiler's build. The host's
  `/usr/include` must not be reachable: a header that silently comes from
  the host is a header that will not be there at run time.
- **The `.self` header is 96 bytes and is written by hand** in `cc.c`. It
  must match `kernel/exec/self.h`'s `SelfHeaderV2` field for field and
  `userland/tools/packself.py`'s `struct.pack` exactly. `bss_off` is the
  length of the image (the bss follows it in memory and is zeroed by the
  loader, not stored in the file).
- **The syscall table page is inside the pmem pool's address range.**
  `0x50000000` is protected read-only, which is what keeps the pool from
  handing that frame out -- so the SysV table was put on the SAME page
  rather than on a new one, because a new page would have to be carved out
  of the pool explicitly.
- **The compiler is a `.self` like any other**, so it is subject to the
  same rules: no `float` in the kernel, ring 3 by default, and it must
  exit with `SYS->prog_exit()` rather than falling off the end of
  `_start`.
- **The fifth syscall argument is read ONLY where it is used.** It lives at
  `prog_rsp + 40` (8 bytes of return address plus 32 bytes of MS-ABI
  outgoing-argument shadow space) -- but a SysV caller has no shadow space,
  so for it that address is not the fifth argument, and for a program whose
  stack is near the top of its window, reading it anyway is the kernel
  reading an unmapped page. It is a macro now, used in the seven slots that
  take five arguments, and nowhere else.
- **A ring 3 fault report prints the KERNEL's registers, not the
  program's.** `dbg_dump_regs()` dumps whatever is running when it is
  called, and on this path that is the kernel. The program's registers are
  in the frame the CPU pushed, and they are the ones that say what the
  program was actually doing -- which pointer it was calling, what it had in
  RDI, how deep its stack was. Every ring 3 fault looked identical until
  that was printed.

### The Editor is Zed-shaped now, and three of its bugs were found by looking

`kernel/apps/editor/` was rewritten into Zed's layout: a file tab strip, a
breadcrumb, a project tree on the left, the code in the middle, a real
terminal panel at the bottom, and a status bar. The language is detected from
the file name (`edlex_lang_for()`: `.c`/`.h` -> C, `.cpp` -> C++, `.py` ->
Python, `.asm`/`.s` -> assembly, `.sh` -> shell, `makefile` -> make, `.md` ->
markdown, anything else -> plain text) and the lexer highlights accordingly.

Three bugs, all found by measuring rather than by reading:

- **Nothing in the Editor scrolled with the wheel.** The window manager has
  always delivered scroll notches (`wm_handle_wheel`) and the browser and the
  file manager both handle them; the Editor had no `wheel` callback at all.
  There is now one, and it picks the zone: **the zone under the pointer**, or
  -- when the pointer is over something with nothing to scroll -- **the zone
  that has the keyboard**. `App.wheel` is handed the notch and nothing else,
  so the mouse handler has to remember where the pointer was; the browser does
  the same thing.
- **Tapping a folder did not close it.** Only a DOUBLE click toggled a
  directory, so a single tap selected the row and left the folder open. A
  single tap now toggles it -- and a double tap does *not* toggle twice,
  because the first press of the double click already did. Toggling twice is
  the same bug in a different hat: the folder opens and instantly closes.
- **A folder's contents opened at the END of the tree.** `ft_expand_node()`
  appended the children to the node table, but the table is in WALK ORDER --
  a directory's children are the nodes that follow it -- so appending is only
  correct for a directory at the very end. Expanding a folder in the middle put
  its contents after every other node, and the projection drew them at the
  bottom. The children are now moved into place, and the parent indices that
  the move invalidates are fixed up with them: a node's parent is an INDEX,
  and shifting the block moves the parents too.

**The code face is smaller, because more of the file is the point.** The cell
is `(FONT_ADV + spacing) * scale`; at scale 2 it was 18 pixels and a 1080p
window held about thirty-five lines, at scale 1 it is 9 and it holds about
seventy. The quick menu can still scale up and down.

**`edtest.zsh` was failing one of six -- for three reasons, ALL of them in the
test.** The disk is partitioned now, so a plain `mcopy -i`/`mdel -i` addresses
the MBR and finds no filesystem; FAT32 stores names upper-cased, so
`::edittest.txt` never matched `EDITTEST.TXT`; and the "case-insensitive
reopen" forced UPPER case, which is exactly the name the disk already has, so
it proved nothing about case at all. The deletion failing silently was the
worst of them: it left the previous run's file in place, and the test then
measured the accumulation instead of the editor. Now 7/7, with a genuinely
mixed-case reopen.

### Input latency: measured, not argued

**A keypress reaches the application in 31 microseconds.** That is measured,
not estimated: the keyboard's IRQ stamps the TSC when the byte goes into the
ring (`kernel/hw/ps2.c:kbd_stamp_now`) and the desktop stamps it again when it
takes the byte out, and the difference is printed to the serial on the first
key:

```
kbd: first key took 31 us
```

The path is short because every stage of it is already event-driven: the
controller raises IRQ 1, the handler drains the controller into a 64-entry
ring, and the desktop reads that ring in a tight poll. There is no timer
anywhere in it.

**Two things were making it slower than it needed to be, and both are fixed:**

- **The desktop read the keyboard AFTER it drew.** The redraw is a
  full-screen software blit and takes about a quarter of a second, so a
  keypress that arrived during one waited for it: the same key took 38 us
  when the desktop was idle and 257 ms when it arrived during a redraw. The
  input is fast and the RESPONSE to it was not, and those are not the same
  thing. The key is now read -- and the application TOLD about it -- before
  anything is drawn.
- **A 5 ms busy stall when there was no mouse.** `kernel_stall()` spins on the
  TSC, so the CPU burned exactly the same cycles with or without it, and the
  keyboard was not looked at again for five whole milliseconds. The tight poll
  costs the same and answers in microseconds.

**Software-generated input goes through the same path, and is as fast.**
`SYS->input_inject(scancode)` (SysTable slot 55) pushes a SET 1 scancode into
the SAME ring the keyboard's IRQ fills, so a synthesised keystroke and a real
one travel the same road: the same queueing, the same translation to a
UnicodeChar, the same dispatch to the focused window, the same latency. That
is deliberate -- a test that drives a different path is testing a different
program, and the parts that break are exactly the parts a shortcut skips.

The reference point: Linux's uinput lands at 1 ms, which is the input core's
event-stamping granularity and not a physical limit. Since we own both ends
here, there is nothing forcing us to copy it.

**What is NOT fixed:** the frame time. The desktop's full redraw is about a
quarter of a second in a software renderer, so the *visible* effect of a
keypress is still a frame behind even though the application is told about it
in microseconds. That is the renderer's clock, not the input's.

### The virgl encoding is VERIFIED now, and three real bugs were behind it

**`virgl_hw.h` was NOT unobtainable.** It is not in `virgl_hw.h` -- the
command opcodes are in **`src/virgl_protocol.h`**, and the upstream source is
fetchable from **Debian's source pool**, which serves plain files:

```
http://deb.debian.org/debian/pool/main/v/virglrenderer/virglrenderer_1.3.0.orig.tar.bz2
```

Debian's pool is not behind the anti-bot challenge that the freedesktop git
hosts answer with, and 1.3.0 is exactly the version installed here
(virglrenderer 1.3.0-2). The tarball also vendors Mesa's pipe headers and
the RENDERER's decoders, and **the decoders are the authority on operand
order** -- `src/vrend/vrend_decode.c` reads the operands in exactly the order
the renderer expects them.

**What the guesses got wrong** (all of it is now in
`kernel/lib/virtio/virtio_gpu.h`, with the source cited per number):

- PIPE_RESOURCE_CREATE's depth, array size, level count and sample count are
  **four separate dwords**. The guess packed them into the last one, so every
  operand after it was shifted by one -- which is why the host said "Got
  height=256, depth=1, expect (1,1)".
- The texture target is PIPE_TEXTURE_2D = **2**, not 1 (1 is 1D).
- VIRGL_FORMAT_B8G8R8X8_UNORM is **2**, not 4.
- BIND_OBJECT takes ONE operand, and it only accepts a blend, a DSA, a
  rasteriser or a vertex-elements object. **A surface cannot be bound with
  it** -- the framebuffer is attached by SET_FRAMEBUFFER_STATE, which names
  the surface.
- SET_FRAMEBUFFER_STATE is two operands plus one per colour buffer.
- CLEAR's depth is a **double** (two dwords) and its colour is one RGBA value
  in four dwords.

**And three bugs in our own code, each of which looked like something else:**

1. **The PCI BAR type field was parsed INVERTED.** The spec says bits 2:1:
   `00` 32-bit, `01` below 1MB, `10` **64-bit**; the code tested `== 0`, so
   every real 64-bit BAR was taken for a 32-bit one. Its high half was never
   programmed, so the device stayed where the firmware had put it -- 48 TB
   for the virtio GPU -- and the driver then mapped an address the device
   was not listening on. **A read of a device register that is not there
   returns ZERO rather than faulting**, so the device looked like one that
   had rejected the feature set. Nothing was ever read from the hardware.
2. **The MMIO was never mapped, and never marked uncached.** Programming the
   BAR is not enough; the address has to be in the page tables, and it has
   to be uncached, because a cached device register is worse than no device
   register at all.
3. **A device the firmware placed above 4 GB cannot be mapped where it
   is** -- the page tables stop at 4 GB -- so it has to be re-placed in the
   low 4 GB, where its low half is ours to choose.

After all three: `virtio: init ok, status=0f num_queues=02`, `VIRGL=yes`,
`CONTROLQ ROUND TRIP OK`, `VIRGL 3D CONTEXT OK`, and the host stopped
complaining about the resource.

**The full stream for a CLEAR on an offscreen target**, now that the
encoding is known:

```
PIPE_RESOURCE_CREATE    (48)  an UNTYPED blob: target, format, bind, w, h,
                                  depth, array, level, samples, flags, blob id
PIPE_RESOURCE_SET_TYPE  (49)  give it a type: handle, format, bind, w, h,
                                  usage, mod lo, mod hi, planes, stride
CREATE_OBJECT           (1)   a SURFACE wrapping it: handle, res handle,
                                  format, level, layers
SET_FRAMEBUFFER_STATE   (5)   nr_cbufs, zsurf handle, surface handle
CLEAR                   (7)   buffers, RGBA (4 dwords), depth (a double, 2),
                                  stencil
```

**Still open, and now narrowed to one thing:** the render TARGET.

- A resource invented by a virgl command is an UNTYPED BLOB: no client
  handle, so nothing can name it afterwards. That was "Illegal resource 1".
- A resource created by the HOST (RESOURCE_CREATE_2D -- a 24-byte command
  with a DIFFERENT layout from the 3D one) is in the renderer's typed table
  under the handle we chose, and the host accepts it.
- **But a host-created resource has no GL TEXTURE**: `vrend_resource_create`
  sets `storage_bits = VREND_STORAGE_GUEST_MEMORY`, and
  `vrend_decode_create_surface_common` refuses a resource whose
  `res->gl_id` is 0 -- which is exactly the check that prints "Illegal
  resource 1".

So a SURFACE -- and therefore a framebuffer -- can only wrap a texture with
GL storage, and that comes from the client's own dmabuf path (the
VIRGL_RESOURCE_FD_DMABUF branch of `vrend_renderer_pipe_resource_set_type`).
The alternative is to render into the SCANOUT, which is a GL texture the
host already owns.

That is the whole remaining question for GPU rendering, and it is a
*host-interaction* question rather than an encoding one: the encoding is now
known and verified.

## 6. Goals

- `.self`: user programs, ELF → flat `.text` + 96-byte header. Ring 3 by default,
  ring 0 behind three confirmations, same SysTable either way. `open`/`read`/
  `write`/`mkdir`/`unlink` exist; there is no growable heap (`HEAP_SIZE` is a
  fixed 8 MB, `kernel/mem/heap.c:64`) — use `mmap`.
- **Dynamic linking: a set of libraries, `DT_NEEDED`, dependency-ordered
  relocation, page-granular `mmap`.** All working. What is left, in the order
  worth doing it:
  1. **A linked program.** A `.self` still cannot be *linked* against its
     libraries — it reaches them by name through `dyn_bind`. Packing the
     program's own `.rela.dyn`/`.rela.plt` and applying them with the machinery
     that now exists would let a program call `dyn_add` directly. This is the
     single biggest usability gap left.
  2. **TLS.** `DT_TLSMODID`, a thread-local block, and an FS base for ring 3
     (`wrfsbase` needs `CR4.FSGSBASE`, which is not enabled; the `iretq`-frame
     trick works and is how some other kernels do it). Refused today on purpose:
     a silently-uninitialised thread-local surfaces somewhere else entirely.
  3. **Lazy binding**, as an opt-in rather than the default. It is a startup-time
     trade, not a missing feature — eager resolution is correct and every check
     above depends on it.
  4. **`munmap` should free the frames of a wholly-unmapped range.** It leaks by
     design today; a long-running program mmapping in a loop will run the pool
     down.
  5. **No unload.** A library's frames are never released, because nothing can
     prove nothing still points into the mapping.
- **Mysti** — a real browser. Wants HTML/CSS, maybe JS. Needs the net stack to
  survive concurrency and real WAN paths, which is where §5's open bugs bite.
  A real libvulkan.so is the case `dyn_bind` exists for.

## 7. Rules when working here

1. **Own your files.** Multiple agents work in parallel. Only edit files you
   were assigned; if you need a file someone else owns, report it instead.
2. **Never edit `BearSSL/` or `kernel/net/tls/bearssl/`.**
3. **Verify by booting.** A change is not done until the serial log still ends
   with `launching desktop...`.
4. **Prefer minimal diffs.** Working code beats elegant code.
5. **Report what you did and what you deliberately left alone, with `file:line`.**
6. If another agent's in-flight edit breaks your build, ignore it — that is not
   your bug. Only errors in files you own are yours.
7. Finish your session: report back and exit. Do not leave work half-done and
   do not start work you were not asked to do.