# STATE — what is done, what is open

Read `AGENTS.md` first, then `COMM.md`. Last updated 2026-10-02.

## Baseline (must never regress)

```
StrangeOS boot → mmap: captured → paging: enabled → pmem: frame pool ready
→ pmem: selftest ok, 763821 frames, 2983MB from 0x1780000
→ self: syscall table read-only → === POST-EBS === → heap: ready
→ sched: ready → test complete → tick×30 / nap×5 → threads: alive
→ ata: detected → fat32: mounted → net: e1000 up → launching desktop...
```

`make check` = **59 passed, 0 failed, 2 known → RESULT: PASS**. Both KNOWN
rows are the `screen_spec` parser in `userland/tools/selfassert.py` (returns
1 value where it wants 6), so framebuffer *pixel content* is still unasserted.

## Ring 3: TSS loads and the gate installs; no `.self` has run at CPL 3 yet

**Boot-verified:**
```
gdt: self-contained table active
self: ltr 0x0028
self: ltr ok
self: TSS loaded (RSP0+IST1)
self: gates installed, vector 0x80 DPL 3 IST 0x01, user CS=0x001b SS=0x0023
...
launching desktop...
```

**`.self` still runs at ring 0** — that is the working, tested state. The ring 3
*plumbing* is now live; the ring 3 *execution path* has never been exercised.

Gating is via `g_ring3_ready` in `self.c`:
- 0 -> published table points straight at handlers, `self_call_ring0()`
- 1 -> table points at trampolines, `self_call()` does `iretq` into ring 3

`self_call_ring0` is the original entry, kept in `run_stub.asm`.

### The real cause of the `#GP` — two bugs, neither the firmware GDT

The long-standing note blaming the firmware GDT was **wrong**. The firmware
table was a red herring; two TSS bugs were the whole blocker, and both are fixed:

1. **`gdt.c:put_tss_desc16()` wrote bytes 8-11 as `base`, `base>>8`,
   `base>>16`, `base>>24`.** Those bytes are `base[63:32]`. For a sub-4 GB TSS
   the mistake is invisible in the low bytes and duplicates the low half into
   the high half. Now `base >> 32/40/48/56`.
2. **`SelfTss64` omitted the 8-byte reserved field at `0x1C`** that exists only
   in the 64-bit TSS (SDM Vol 3A Table 3-11, between `RSP2` and `IST1`). All
   three ISTs sat 8 bytes low, so `TSS.IST1` was 0. `sizeof` was still `0x68`
   either way — **which is why the `_Static_assert` on size never caught it.**
   There are now offset asserts on `rsp0`, `ist1`, `ist3`, `iomap_base` too.

An earlier, separate instance of the same class: the old `self.c`
`put_tss_desc()` stored `base[31:16]` as a 16-bit value at offset 4, spanning
bytes 4 **and 5** and clobbering the **access** byte with `base[31:24]` = 0 — a
non-present descriptor. That code is gone; `gdt.c` owns the layout.

### Self-contained GDT — done

`kernel/cpu/gdt.c` / `gdt.h`, fixed layout: null, kcode `0x08`, kdata `0x10`,
ucode `0x18`, udata `0x20`, TSS `0x28` (16 bytes, indices 5-6). Ring 3 selectors
`0x1B` / `0x23`.

**`gdt_init()` must stay before `cpu_init()`** in `kernel.c`. `idt.c` stamps
every gate with the live CS, so installing the GDT first is what makes all 256
gates name `GDT_SEL_KCODE`. That is the entire content of "relocate the IDT" —
no gate rewriting needed. `gdt_init()` also installs a provisional IDT so the
window between `lgdt` and the CS reload cannot double-fault.

### Still to do before a `.self` runs at ring 3

From an audit of the never-executed path (full detail in
`~/agents/strangeos/`):

- `self_syscall_dispatch` slot check is inverted (`self.c:438`, ~`cmpq
  $0x4ff00002, %r10; jae`) — **every ring 3 syscall is a silent no-op**
- `self_syscall_entry` restores RSP from the wrong slot (`run_stub.asm:201`,
  `mov r10, [rsp+64]` reads arg 4, not `prog_rsp` at `P+64`)
- `g_ring3_ready = 1` never re-publishes the syscall table
- `self_user_kill` frame base off by 40; `spawn_next`/`audio_play` pass `prog`
  instead of `a1`; `load_base` bound allows mapping onto the trampoline pages;
  unbounded reads past the user window in `s_puts`/`copy_user_str`
- the PMM pool (`0x1780000`, 2983 MB) covers the user window `0x40000000` —
  reserve it before the pool is used

### Beware

Printing a live stack frame through `fbcon_dbg` corrupted the very locals being
dumped, producing false readings. Read breadcrumbs from statics, never locals.

**Bigger trap, and it cost six iterations:** never combine `pkill` and the
`qemu-system-x86_64 ...` invocation in one shell command. The bracket trick stops
the regex matching itself, but the command string still contains a literal
`qemu-system-x86_64`, so `pkill` kills its own shell — the log is never removed
and QEMU never starts, and you read the *previous* run's capture without
noticing. Check `stat -c%y` on the log before trusting it. See `AGENTS.md` §3.

## Do not "fix" `REG_RDT = idx`

RDT is the *last* descriptor the card may consume (inclusive). After taking
`idx`, correct RDT is `g_rx_next - 1`, which is what the code writes. Verified
both ways: `RDT=idx` → `arp=ok rx=3`; `RDT=g_rx_next` → `arp=fail rx=1`.
Matches Linux `e1000_clean_rx_ring`. Comment at `net.c:275-284`.

## Also corrected

`kbd_read_key()` is **non-blocking** (`kbd.c:62-63`). `SYS->read_key` already
is `poll_key`. What freezes the OS is a *userland* busy-loop like
`wait_key()`, not the syscall.

## Fixed this session

- **The PMM was dormant, and every bug in it was masked by one more.** Four
  separate faults stacked up, and the outermost one made the pool *look* armed:
  1. `ebs_capture_mmap()` was never called. It goes through `gST->BootServices`,
     which `ebs_commit()` invalidates, so it has to run before EBS — it now runs
     immediately before `paging_init()` (`kernel.c`).
  2. `#define EFI_CONVENTIONAL_MEMORY 7` — that's `EfiLoaderCode`. It is **1**,
     so the pool filtered for the wrong memory type even with a valid map.
  3. The kernel is loaded at **physical 0** (`linker.ld` sets `. = 0`), and
     `pmem_init()` set `g_frame_next` to the base of the largest region — i.e.
     the kernel's own image, `.bss`, the 8 MB heap arena, the boot stack and the
     framebuffer. Now floored at `PMEM_FLOOR` (16 MB).
  4. **The real one:** the map was walked with `sizeof(MemDesc)` = 40, but the
     firmware emitted **48-byte** descriptors. At stride 40 every second `Type`
     field lands on `0x00` or `0x0F` — neither a valid `EFI_MEMORY_TYPE` — and
     the walk returns repeats of entry 0. That garbage is what "found" a
     4803-page conventional region at `0xbd2c2000`, which **contains CR3
     (`0xbdcd1000`)**: the pool was pointing straight at the kernel's page
     tables. Diagnosed by dumping the raw buffer as hex and decoding it by hand;
     at stride 48 the whole map decodes to real types and addresses.
     `MMAP_DESC_SIZE` + `mmap_entry()` now centralise this.

  Post-EBS this machine's memory is overwhelmingly `EfiLoaderCode`, not
  conventional, so `pmem_init()` treats conventional + loader code + loader data
  as reclaimable and skips anything overlapping `PMEM_FLOOR` or the page tables.
  That yields **763,821 frames (2983 MB) from `0x1780000`**, ending just below
  the page tables.

  `pmem_selftest()` runs at every boot and checks the three things that actually
  catch this class of bug: the pool does not overlap the page tables, 512
  sequential allocations are distinct and read back correctly, and the last
  frame of the pool is writable.

  **Caveat worth knowing:** `PMEM_FLOOR` is a conservative constant, not a
  measurement. It's fine here because the selected region starts at 24.5 MB, but
  the correct fix is an `__kernel_end` symbol emitted by `linker.ld`.

- **The heap was never a bump allocator** — earlier notes in this file and
  `AGENTS.md` said so. `heap.c` is a real first-fit allocator: free list threaded
  through block payloads, coalescing on free, magic numbers, poison-based
  double-free detection, `kcalloc`/`krealloc`/`kzalloc` and stats. Those notes
  were stale and have been corrected.

- **`hda_init()` claimed success after failing.** It printed `hda: codec up`
  having just logged three failed sanity checks, which sent the next reader
  hunting for a playback bug that does not exist. It now returns 0 and prints
  `hda: no codec responded, audio unavailable`. Audio itself is still parked:
  every codec verb times out and `hda_play`/`hda_tone` are stubs. Reference
  material was in `/tmp/opencode/AUDIO_RESEARCH.md` and `qtest3.py`; both were
  lost when `/tmp` was wiped.

- **FAT32 long-name reassembly** (`fat32.c:107` `build_lfn_name`). It walked LFN
  fragments in *physical* order, but FAT stores them reversed. Correct only for
  names ≤13 chars (one fragment), which is every file on the image until
  `gamecenter.self` — 15 chars, two fragments — came out as **`lf`** and could
  not be opened. Now places each fragment at `(seq-1)*13`, validates the
  checksum against the 8.3 entry, and rejects an incomplete or stale run
  instead of emitting a truncated name. Verified off-target against 8 name
  lengths plus corrupt-checksum and missing-fragment cases.
- **`.self` arrow keys were dead, and Up quit the game.** The games tested
  `ScanCode == 0x48/0x4B/0x4D/0x50` (raw PS/2 set-1) and `0x01` for escape, but
  `kbd.c` translates arrows to `0x01..0x04` before a `.self` sees them and
  reports ESC as `0x17`. So no arrow ever matched, and Up matched "escape".
- **Tetris used `SHAPE[cur + 1]` on a 7-row table.** `cur` is 0-based, so the
  last piece indexed one row past the end; the garbage bitmask made `fits()`
  return 1 forever, which turned a space-bar hard drop into an unbounded `py++`
  and wedged the machine. Piece ids are now 1..7 used directly, and the shape
  table is built by rotating a single base mask at startup instead of twelve
  hand-written hex masks per piece.
- **Tetris rotation was nonsense** — a single key tested for both "rotate CCW"
  and "soft drop", and `z` was the documented binding with no handler.
- **Snake's body was never a linked list** — only the head was marked, so the
  snake was one cell long visually regardless of length. Now an explicit ring
  of coordinates, head first.
- **Snake's reversal guard was arithmetic on the wrong variables** — it compared
  `(dx + 2) % 4` where `dx` is a unit step (`-1/0/1`), not a direction index,
  so the guard never fired correctly.
- **`check.zsh`** carved log slices by position, so one program emitting two
  blocks shifted every later slice onto the wrong program. Now keyed by the
  `self: run [NAME]` banner.
- Tetris scoring was a flat 100/line regardless of how many rows cleared.
  Now standard (100/300/500/800 × level) plus combo and back-to-back bonuses,
  with the per-clear values shown on screen.

- **Pong's ball was glued to whichever paddle it last touched** — the real
  reason the ricochet felt broken, and it predates this session. Both call
  sites did `b_vx = -b_vx`, and *then* `return_ball()` rebuilt `b_vx` with
  `(b_vx < 0 ? 1 : -1) * vx` — flipping the sign a second time. The ball
  reversed straight back into the paddle and oscillated there: measured on a
  real boot, **0.77 contacts per frame**, `b_x` pinned at `PADDLE_W`, rally
  climbing ~640/sec into the tens of thousands, neither side ever scoring. The
  ball was never travelling, so no amount of angle tuning would have looked
  right. `return_ball(face_centre, dir)` now takes the exit direction
  explicitly and cannot be double-negated.
- **Pong's paddle test was endpoint-only**, so at `SPEED_MAX` the ball covers
  60px per frame against a 14px paddle and jumped clean over it — scoring
  instead of ricocheting. Now tests the swept box (`rects_hit`).
- **Pong's ricochet angle was computed as a velocity, then reinterpreted as an
  angle magnitude** and clamped to `b_speed - 60`, so how far the ball travelled
  depended on where it struck. The contact offset now maps to a slope ratio and
  each velocity component is derived from `b_speed` directly, so the on-screen
  speed is truthful. Measured 8° at centre → 48° at the edge, magnitude exact
  to <0.5% from 520 to 1537 units/s.
- **Tetris soft drop and hard drop awarded points.** Mashing space on an empty
  board farmed score, and the number disagreed with the only thing worth
  anything. Both now award nothing; only line clears score. Hard drop also
  leaves `combo`/`b2b` to `lock_piece()`, so a hard drop that clears lines
  still advances the chain.

## Still open

- **Snake had one apple**, which made the game a commute — you were always
  heading for one specific square. Now `NFOOD` = 2, in different colours, and
  only the eaten one respawns.
- **Pong's trail was three dim circles at fixed offsets**, which looked like a
  trail at exactly one speed and collapsed into a clump as the ball got
  quicker. Replaced with a recorded path: `TRAIL_N` samples with whiteness and
  radius tapering toward the tail. Sampling is gated on `TRAIL_GATE` px of
  movement rather than per frame, because at the ~800fps this runs at under TCG
  the ball moves 1-2px per frame and a per-frame trail was only ~22px long, so
  its length depended entirely on frame rate. There is no alpha in the syscall
  table, so "semi transparent" is `mix()` toward the background colour.
- Pong is faster to start (`SPEED` 520 -> 680) and gains **+8%** per return
  instead of +4%. +4% compounded to only +28% over six returns, which was not
  enough to read as the ball accelerating.

- `t_file.c` exists but is not in `check.zsh`'s program list, so
  `open`/`read`/`write`/`close`/`seek`/`mkdir`/`unlink` have never executed
  through the harness. (`st_score_save()`/`st_score_load()` now exercise
  `open`/`write`/`close`/`read` on every game exit, and were verified on a real
  boot — `PONG.HI` appeared on the image with the right contents.)
- `check.zsh` needs its time budget raised: 10 programs × full-screen fills
  exceeds `MAX_SECONDS`, so QEMU is killed mid-run and every later assertion
  fails on an empty log. Not a kernel or game fault.
- `thread_tick()` never preempts; `waitq_wake_one()` has no DEAD check
- `theme_count()` hardcodes `3` instead of `ARRAY_SIZE(g_all)`
- `desktop.c` taskbar: rects assigned inside a loop capped at 8 → stale rects;
  `F_TASK_SHELL`/`F_TASK_SETTINGS` never get focus coords; `CTX_DELETE` unhandled
- `ps2.c:125` masks the middle mouse button
- `net.c` single `TcpConn`; `net_tcp_connect()` returns 0 not a handle
- `.self` still has no way to grow: `SYS->malloc` hands out kernel heap only, and
  there is no page-granting call. (The kernel heap itself is fine — see below.)
- `pmem_free_frame()` is still a no-op, so the PMM is a bump allocator: there is
  no free list or bitmap behind it. Nothing consumes frames yet, so this costs
  nothing today, but anything that frees a frame needs it replaced.

## Build facts

- BearSSL has its own compile rule (`makefile:101-107`). Works. Leave alone.
- `make StrangeOS.efi` alone does NOT refresh the copy inside `disk.img`.
  Stage with `mcopy -o -i disk.img StrangeOS.efi ::/EFI/BOOT/BOOTX64.EFI`.
- Scratch work and boot logs go in `~/agents/strangeos/` -- outside the repo,
  but durable: `/tmp` gets wiped, and it once destroyed the ring 3 audit and
  handoff outright.
