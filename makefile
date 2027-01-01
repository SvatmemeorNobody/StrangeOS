OVMF_CODE = ./ovmf/OVMF_CODE.fd


OVMF_VARS = ./ovmf/OVMF_VARS.fd
BEARSSL_SRC := $(shell find kernel/net/tls/bearssl/src -name '*.c')
BEARSSL_OBJ := $(BEARSSL_SRC:.c=.o)

NASM     = nasm
CLANG    = clang
LLD_LINK = lld-link

NASM_FLAGS = -f win64

CFLAGS = --target=x86_64-pc-windows-msvc \
         -ffreestanding \
         -fno-builtin \
         -fno-stack-protector \
         -fshort-wchar \
         -mno-red-zone \
         -mno-sse -mno-sse2 \
         -fno-asynchronous-unwind-tables \
         -fno-unwind-tables \
         -Wall -Wextra \
         -fno-omit-frame-pointer \
         -O2 \
         -Ikernel/lib/libc \
         -Ikernel

LDFLAGS = /entry:efi_start \
          /subsystem:efi_application \
          /NODEFAULTLIB \
          /FIXED:NO

OBJS = boot/boot.o \
       kernel/kernel.o \
       kernel/ebs.o \
       kernel/mem/heap.o \
       kernel/cpu/cpu.o \
       kernel/cpu/gdt.o \
       kernel/cpu/idt.o \
       kernel/cpu/isr.o \
       kernel/cpu/pit.o \
       kernel/cpu/pic.o \
       kernel/cpu/ioapic.o \
       kernel/acpi/acpi.o \
       kernel/hw/ps2.o \
       kernel/hw/ata.o \
       kernel/hw/ahci.o \
       kernel/hw/hda.o \
      kernel/hw/ac97.o \
      kernel/hw/hwdetect.o \
       kernel/lib/console/fbcon.o \
       kernel/lib/gop/gop.o \
       kernel/lib/font/font8x8.o \
       kernel/lib/gfx/gfx.o \
       kernel/lib/theme/theme.o \
       kernel/lib/theme/theme_sth.o \
       kernel/lib/rtc/rtc.o \
       kernel/lib/input/mouse.o \
       kernel/gui/icons.o \
       kernel/gui/logo.o \
       kernel/gui/logo_mysti.o \
       kernel/gui/cursor.o \
       kernel/gui/desktop.o \
       kernel/apps/app.o \
       kernel/fs/fat32.o \
       kernel/net/net.o \
       kernel/net/http.o \
       kernel/apps/strangeshell/strangeshell.o \
       kernel/apps/strangeshell/ss_cmds.o \
       kernel/apps/settings/settings.o \
      kernel/apps/updater/updater.o \
       kernel/hw/kbd.o \
       kernel/net/dhcp.o \
       kernel/net/netcfg.o \
       kernel/gui/wm.o \
       kernel/lib/libc/string.o \
       kernel/lib/clip/clip.o \
       kernel/sched/thread.o \
       kernel/sched/thread_switch.o \
       $(BEARSSL_OBJ) \
       kernel/net/tls/tls.o \
       kernel/mem/paging.o \
       kernel/exec/self.o \
       kernel/exec/lemu.o \
       kernel/exec/wemu.o \
       kernel/exec/run_stub.o \
       kernel/apps/layermgr/layermgr.o \
       kernel/apps/appempire/appempire.o \
       kernel/apps/selfwin/selfwin.o \
       kernel/apps/lemumgr/lemumgr.o \
       kernel/apps/editor/editor.o \
       kernel/apps/office/office.o \
       kernel/apps/editor/edlex.o \
       kernel/apps/editor/filetree.o \
       kernel/apps/editor/terminal.o \
       kernel/apps/editor/disasmview.o \
       kernel/apps/mysti/mysti.o \
       kernel/lib/img/img.o \
       kernel/lib/img/tinflate.o \
       kernel/apps/mysti/mysti_html.o \
       kernel/apps/mysti/mysti_css.o \
       kernel/apps/mysti/mysti_js.o \
       kernel/lib/disasm/disasm.o \
       kernel/lib/dbg/dbg.o \
       kernel/lib/dynload/dynload.o \
       kernel/lib/dbg/dbg_syms.o \
       kernel/lib/x11/x11.o \
       kernel/apps/files/files.o \
       kernel/lib/fsbrowse/fsbrowse.o \
      kernel/lib/superanim/superanim.o \
      kernel/lib/pci/pci.o \
      kernel/lib/virtio/virtio.o \
      kernel/lib/virtio/virtqueue.o \
      kernel/lib/virtio/virtio_gpu.o \
      kernel/lib/usb/usb.o \
      kernel/lib/usb/hid.o \
      kernel/fs/part.o \
      kernel/fs/sfs.o \
      kernel/lib/driver/driver.o \
      kernel/lib/sysconfig/sysconf.o \
      kernel/lib/i18n/i18n.o \
      kernel/apps/installer/installer.o \
      kernel/apps/installer/installer_gui.o \
       kernel/net/tls/trust_anchors.o \

SELF_STAMP  = userland/.self.stamp
SELF_SRCS   = $(wildcard userland/*.c) $(wildcard userland/lib/*.c) \
              $(wildcard userland/lib/*.h) $(wildcard userland/lib/*.ld) \
              userland/makefile userland/tools/packself.py

all: $(SELF_STAMP) disk.img

# Userland lives in its own makefile. The stamp forces the .self files to
# exist before disk.img copies them in, and rebuilds them when a source moves.
$(SELF_STAMP): $(SELF_SRCS)
	@$(MAKE) --no-print-directory -C userland
	@touch $@

boot/boot.o: boot/boot.asm
	$(NASM) $(NASM_FLAGS) $< -o $@

kernel/cpu/isr.o: kernel/cpu/isr.asm
	$(NASM) $(NASM_FLAGS) $< -o $@

# -MMD -MP writes a .d file listing the headers each object actually included,
# and make includes them below, so editing a header rebuilds everything that
# included it.
#
# This is not a nicety. Without it, adding two int fields to the middle of
# struct App left wm.o rebuilt against the new layout and every app object
# compiled the day before against the old one. wm.c then read app->open at +24
# where the apps had written it at +16, so opening StrangeShell called its DRAW
# function (a blank window) and dragging read app->mouse at +56, which is past
# the end of the old struct, and jumped to whatever bytes were there: a #GP at
# CPL 0 and a halt. `make` reported success the whole time and every automated
# test passed, because none of them ever opened a window.
kernel/%.o: kernel/%.c
	$(CLANG) $(CFLAGS) -MMD -MP -DSELF_TRACE=$(SELFTRACE) -DSCHED_VERBOSE=$(SCHED_VERBOSE) -c $< -o $@

# Link twice.
#
# The debugger's symbol table is derived from the link's own map file, so the
# table cannot be an ordinary object: it would depend on the link that depends
# on it. Instead link once to get a map, generate the table, link again with it,
# and regenerate. tools/mksyms.py pads the arrays to fixed sizes precisely so the
# second and third links agree on every address -- without that, adding the table
# would shift the data addresses past it and the result would be wrong in a way
# that looks plausible.
#
# The final regeneration writes a table that matches the shipped image; the
# iteration is run until the generated file stops changing, so it cannot settle
# into a state where the two disagree.
StrangeOS.efi: $(OBJS) tools/mksyms.py
	@prev=""; \
	for i in 1 2 3 4 5; do \
	  $(LLD_LINK) $(LDFLAGS) $(OBJS) -out:$@ -Map:kernel.map || exit 1; \
	  python3 tools/mksyms.py kernel.map $(DBG_SYMS) >/dev/null || exit 1; \
	  $(CLANG) $(CFLAGS) -c $(DBG_SYMS) -o $(DBG_SYMS:.c=.o) || exit 1; \
	  cur=$$(cksum < $(DBG_SYMS)); \
	  if [ "$$cur" = "$$prev" ]; then echo "symbols converged after $$i links"; break; fi; \
	  prev=$$cur; \
	done; \
	$(LLD_LINK) $(LDFLAGS) $(OBJS) $(DBG_SYMS:.c=.o) -out:$@ -Map:kernel.map

# The generic boot stub. Built separately from the kernel and shipped as the
# ESP's BOOTX64.EFI under MODULAR=1, so the OS can be updated by replacing
# KERNEL.SYS on the data volume without ever touching the boot partition.
loader.efi: boot/loader.c kernel/lib/efi.h
	$(CLANG) $(CFLAGS) -c boot/loader.c -o boot/loader.o
	$(LLD_LINK) $(LDFLAGS) boot/loader.o -out:$@

# Symbol table for the debugger, generated from kernel.map.
#
# `rip=0xbe50b008` on its own names nothing, and llvm-nm on StrangeOS.efi says
# "no symbols" because lld strips them out of a PE/COFF image. kernel.map comes
# from the same link via -Map, so mksyms.py turns it into a table the kernel
# carries and searches at run time.
#
# dbg.o waits on the generated file rather than on the map directly: the map is
# rewritten by every link even when no symbol moved, and depending on it would
# relink the whole kernel on every no-op make.
DBG_SYMS = kernel/lib/dbg/dbg_syms.c

# The bootstrap table exists only so the first link can resolve dbg_sym_* at all.
# It has no symbols in it, but it is padded to exactly the same size as the real
# one, so the addresses the kernel later corrects for are correct from the start.
$(DBG_SYMS):
	python3 tools/mksyms.py --bootstrap $@

kernel/lib/dbg/dbg_syms.o: $(DBG_SYMS)
	$(CLANG) $(CFLAGS) -c $< -o $@

# Standalone symbol dump for host-side use. The kernel regenerates this inside the
# link rule above; this target is just for looking at it without relinking.
.PHONY: symbols run run-usb gpu gptcheck
symbols:
	python3 tools/mksyms.py kernel.map $(DBG_SYMS)

kernel/net/tls/bearssl/%.o: kernel/net/tls/bearssl/%.c
	$(CLANG) $(CFLAGS) \
	         -U_WIN32 -U_WIN64 -U_MSC_VER \
	         -Ikernel/net/tls/bearssl/inc \
	         -Ikernel/net/tls/bearssl/src \
	         -Wno-unused-function -Wno-unused-parameter \
	         -c $< -o $@

kernel/net/tls/trust_anchors.o: kernel/net/tls/trust_anchors.c
	$(CLANG) $(CFLAGS) -MMD -MP \
	         -Ikernel/net/tls/bearssl/inc \
	         -Wno-unused-function -Wno-unused-parameter \
	         -c $< -o $@

kernel/sched/thread.o: kernel/sched/thread.c kernel/sched/thread.h
	$(CLANG) $(CFLAGS) -c $< -o $@

kernel/sched/thread_switch.o: kernel/sched/thread_switch.asm
	nasm -f win64 $< -o $@

kernel/exec/run_stub.o: kernel/exec/run_stub.asm
	$(NASM) $(NASM_FLAGS) $< -o $@

# ============================================================
# disk.img is a PARTITIONED disk, not a superfloppy.
#
#   P1  ESP     LBA 2048,  40 MB, FAT32   the firmware loader, AND the file the
#                                             installer writes to record where
#                                             the OS ended up (APPEND mode)
#   P2  STRANGE LBA 86016, 82 MB, FAT32  the OS's own volume: the .self programs
#
# WHY THE ESP IS FAT32 NOW, having been FAT16. The installer has to WRITE a boot
# record onto the ESP, and that means mounting it -- and the driver is FAT32
# only. FAT16 support in the driver is a much bigger job than making the ESP
# FAT32, and it has a hard arithmetic constraint:
#
#   FAT32 needs >= 65525 clusters. At one sector per cluster that is ~34 MB of
#   data area PER VOLUME, so two FAT32 volumes need more than 128 MB. A 64 MB
#   image cannot hold two of them no matter how it is laid out -- which is
#   exactly why the ESP had to be FAT16 and is now cannot be.
#
# Hence 128 MB -- and not more, because every harness that stages
# anything copies this file once per case and 256 MB of that filled the disk. Real ESPs are FAT32 and 100-500 MB, so this is more realistic
# than the 16 MB FAT16 thing it replaces, not less.
#
# The split is what lets an installer exist later: the OS's files stop living in
# the same filesystem as the thing that boots it, so "install" becomes "write a
# second copy and change what the loader points at" instead of "overwrite the
# only thing you have".
#
# TWO ORDERING RULES, both learned by getting them wrong:
#
#   1. mkfs.fat --offset ZEROES LBA 0. It must run BEFORE sfdisk, or it wipes
#      the partition table it is supposed to sit behind. Symptom when reversed:
#      the table is gone, OVMF sees no partitions, treats the disk as a bare
#      filesystem, looks for EFI/ at LBA 0, and says
#          BdsDxe: failed to load Boot0002 ... Not Found
#      with no hint that a partition table was destroyed.
#
#   2. mtools' -i offset is in BYTES, not sectors. `@@2048` is sector 4 and
#      finds nothing; it needs `@@$$((2048*512))`.
#
# The ESP is FAT16 on purpose. A FAT32 volume needs 65525 clusters minimum, which
# at one sector per cluster is ~34 MB -- an ESP that size is absurd, and real
# ones are FAT16 or small FAT32 all the time. OVMF reads FAT16 fine, and the
# kernel's fat32_locate() now skips ESPs rather than trying to mount one.
# ============================================================
# The per-syscall COM1 trace is off unless asked for. See the block in
# kernel/exec/self.c for why: userland's putc() calls SYS->puts() once per
# character, so a 3D program emits thousands of "puts 0x... [6f ]" lines that
# bury both the boot log and the program's own output.
#
# Two ways to turn it on, neither needing an edit in the driver:
#   create the file /TRACE.SELF on the data volume  (per-run)
#   make SELFTRACE=1                               (permanent)
SELFTRACE ?= 0
# Same story for the scheduler selftests: ~70 lines of "main"/"A"/"B"/"tick"
# by default, collapsed to two counts.  make SCHED_VERBOSE=1 for the interleave.
SCHED_VERBOSE ?= 0

ESP_LBA   = 2048
ESP_SIZE  = 81920        # 40 MB -> ~81000 clusters, comfortably over 65525
DATA_LBA  = 86016
DATA_SIZE = 168448       # 82 MB
SFS_LBA   = 254464       # starts right after the data partition ends
SFS_SIZE  = 32768        # 16 MB = 4096 StrangeFS blocks

# The host-side StrangeFS formatter. It links the SAME kernel/fs/sfs.c the guest
# mounts with, so a volume it writes is exercised kernel code, not a second
# implementation -- and naming the sources as prerequisites is deliberate: this
# makefile has no header dependency tracking, so an edit to sfs.h alone would
# otherwise leave a stale tool formatting volumes the kernel no longer expects.
HOSTCC ?= cc
tools/mkfs_sfs: tools/mkfs_sfs.c kernel/fs/sfs.c kernel/fs/sfs.h
	$(HOSTCC) -O2 -Wall -o $@ tools/mkfs_sfs.c kernel/fs/sfs.c

# One source of truth for the geometry, so the harness scripts that stage files
# into the image do not hardcode it. disk.img is PARTITIONED, so every mtools
# invocation needs `@@<byte offset of the DATA partition>` -- plain `-i disk.img`
# addresses the MBR, finds no filesystem there, and fails with
# "Cannot initialize '::'".
.PHONY: print-disk-layout
print-disk-layout:
	@echo "ESP=$(ESP_LBA)"
	@echo "DATA=$(DATA_LBA)"

disk.img: StrangeOS.efi $(SELF_STAMP) $(if $(MODULAR),loader.efi) tools/mkfs_sfs
	@rm -f disk.img
	@dd if=/dev/zero of=disk.img bs=1M count=160 status=none
	@mkfs.fat -F 32 -n ESP --offset $(ESP_LBA) disk.img > /dev/null
	@mkfs.fat -F 32 -n STRANGE --offset $(DATA_LBA) disk.img > /dev/null
	@tools/mkfs_sfs disk.img $(SFS_LBA) $(SFS_SIZE)
	@printf 'label: dos\nstart=%s, size=%s, type=0xEF\nstart=%s, size=%s, type=0x0C\nstart=%s, size=%s, type=0x83\n' \
		$(ESP_LBA) $(ESP_SIZE) $(DATA_LBA) $(DATA_SIZE) $(SFS_LBA) $(SFS_SIZE) \
		| sfdisk --no-reread --no-tell-kernel disk.img > /dev/null
	@mmd -i disk.img@@$$(( $(ESP_LBA) * 512 )) ::/EFI ::/EFI/BOOT
ifeq ($(MODULAR),1)
	@echo "  ESP   BOOTX64.EFI = generic loader stub (never changes)"
	@echo "  DATA  KERNEL.SYS  = the kernel, updatable via mcopy"
	@mcopy -i disk.img@@$$(( $(ESP_LBA) * 512 )) loader.efi ::/EFI/BOOT/BOOTX64.EFI
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) StrangeOS.efi ::/KERNEL.SYS
else
	@mcopy -i disk.img@@$$(( $(ESP_LBA) * 512 )) StrangeOS.efi ::/EFI/BOOT/BOOTX64.EFI
endif
	@mcopy -i disk.img@@$$(( $(ESP_LBA) * 512 )) ovmf/RELEASEX64_Shell.efi ::/EFI/BOOT/SHELLX64.EFI 2>/dev/null || true
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/TRASHBIN 2>/dev/null || true
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/CCINC 2>/dev/null || true
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/cc/include/*.h ::/CCINC
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/cc/test/hello.c ::/HELLO.C
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) STRANGEOS_TEST.PDF ::/TEST.PDF 2>/dev/null || true
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) DEMO.CSV ::/DEMO.CSV 2>/dev/null || true
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) DEMO.SLD ::/DEMO.SLD 2>/dev/null || true
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/THEMES 2>/dev/null || true
	@python3 tools/stac.py themes/paper_login_fold.sta --builtin paper_fold_login --duration 500 --frames 36
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) themes/midnight_mac.sth  ::/THEMES/MIDNIGHT.STH
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) themes/sunset_ubuntu.sth ::/THEMES/SUNSET.STH
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) themes/strangeos.sth ::/THEMES/STRANGEOS.STH
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) themes/paper_login_fold.sta ::/THEMES/PAPER_FOLD.STA
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/MYSTI 2>/dev/null || true
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_welcome.html ::/MYSTI/WELCOME.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_guide.html   ::/MYSTI/GUIDE.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_logo.html    ::/MYSTI/LOGO.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_css.html     ::/MYSTI/CSS.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_visual.html   ::/MYSTI/VISUAL.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_js_demo.html   ::/MYSTI/JSDEMO.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_boxes.html    ::/MYSTI/BOXES.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_css2.html    ::/MYSTI/CSS2.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_svg.html     ::/MYSTI/SVG.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_tetris.html   ::/MYSTI/TETRIS.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_css3.html   ::/MYSTI/CSS3.HTML
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_keys.html   ::/MYSTI/KEYS.HTML
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/HOME 2>/dev/null || true
	@mcopy -i disk.img@@$$(( $(DATA_LBA) * 512 )) userland/mysti_home/hi.html ::/HOME/HI.HTML
	@echo "  IMG  ::/MYSTI/WELCOME.HTML ::/MYSTI/GUIDE.HTML ::/MYSTI/CSS.HTML ::/MYSTI/VISUAL.HTML ::/MYSTI/BOXES.HTML ::/MYSTI/CSS2.HTML ::/MYSTI/LOGO.HTML ::/MYSTI/TETRIS.HTML"
	@echo "  IMG  bundled standalone .self apps skipped (use App Empire /KOVATI)"
	@echo "  IMG  virtual AppEmpire store (Kovati.ru/storage) -> /KOVATI"
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/KOVATI 2>/dev/null || true
	@if [ -d ~/strangeos/appempire/storage ]; then \
		for d in ~/strangeos/appempire/storage/*/; do \
			[ -d "$$d" ] || continue; \
			id=$$(basename "$$d"); \
			mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) "::/KOVATI/$$id" 2>/dev/null || true; \
			for f in "$$d"*; do \
				[ -f "$$f" ] || continue; \
				base=$$(basename "$$f"); \
				case "$$base" in \
					app.json)   dest=APP.JSON;; \
					README.txt) dest=README.TXT;; \
					*.BMP|*.bmp) dest=ICON.BMP;; \
					APP.SELF|*.self) dest=APP.SELF;; \
					*) dest=$$(echo "$$base" | tr 'a-z' 'A-Z' | cut -c1-8);; \
				esac; \
				mcopy -o -i disk.img@@$$(( $(DATA_LBA) * 512 )) "$$f" "::/KOVATI/$$id/$$dest" || exit 1; \
			done; \
		done; \
		mcopy -o -i disk.img@@$$(( $(DATA_LBA) * 512 )) ~/strangeos/appempire/storage/index.json "::/KOVATI/INDEX.JSON" 2>/dev/null || true; \
	fi
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/LAYERS 2>/dev/null || true
	@mmd -i disk.img@@$$(( $(DATA_LBA) * 512 )) ::/LAYERS/LEMU 2>/dev/null || true
	@if [ -f userland/test_elf.c ]; then \
		clang --target=x86_64-unknown-none -ffreestanding -fno-builtin -fno-stack-protector -mno-red-zone -mno-sse -mno-sse2 -fno-pic -fno-pie -O2 -Wall -Wextra -Iuserland/lib -c userland/test_elf.c -o /tmp/opencode/test_elf.o && \
		ld.lld -T userland/lib/strange.ld --oformat=elf64-x86-64 -o /tmp/opencode/test.elf /tmp/opencode/test_elf.o && \
		mcopy -o -i disk.img@@$$(( $(DATA_LBA) * 512 )) /tmp/opencode/test.elf ::/TEST.ELF && \
		mcopy -o -i disk.img@@$$(( $(DATA_LBA) * 512 )) /tmp/opencode/test.elf ::/LAYERS/LEMU/TEST.ELF && \
		echo "  IMG  ::/TEST.ELF ::/LAYERS/LEMU/TEST.ELF"; \
	fi
	@echo "  IMG  disk.img: P1 ESP LBA $(ESP_LBA) (FAT32), P2 data LBA $(DATA_LBA) (FAT32), P3 strangefs LBA $(SFS_LBA) (SFS)"

clean:
	rm -f $(OBJS) $(DBG_SYMS) $(DBG_SYMS:.c=.o) StrangeOS.efi disk.img kernel.map $(SELF_STAMP) tools/mkfs_sfs
	@$(MAKE) --no-print-directory -C userland clean

# GPT partition support, end to end: builds a GPT-partitioned disk with the same
# geometry as disk.img (ESP LBA 2048, data LBA 86016), boots it headless and
# asserts the GPT scan, the ESP-by-GUID skip, the UTF-16LE labels, the GPT mount
# path and the desktop. The GPT code in part.c/fat32.c had never run before this
# target existed and was five bugs deep. Takes ~25s.
gptcheck:
	@./tools/gptcheck.zsh

# Headless end-to-end check: boots QEMU with no display, drives it through the
# monitor and asserts on the COM1 log. `all` first so the .self files under
# test are the ones just built. Set STRICT=1 to also fail on KNOWN-FAIL.
check: all
	@./check.zsh $(if $(STRICT),--strict)

# Re-run the assertions against a serial log captured earlier. Nothing is
# booted, so this needs no QEMU:  make recheck LOG=/tmp/stos-check-XXXX/serial.log
recheck:
	@./check.zsh --log "$(LOG)"

# Where the guest's COM1 mirror goes. `stdio` is right for watching a boot, and
# wrong for keeping one: QEMU never truncates a terminal, so a session you
# Ctrl-C out of and re-run leaves the previous boot's output directly above the
# new one with nothing between them. That reads exactly like a ghost session --
# a ring-3 program's `puts` trace, then two `StrangeOS boot` banners and two
# `BdsDxe: loading` lines, which one machine cannot produce.
#
# Capture to a file instead and each run starts empty:
#     make run SERIAL=file:/tmp/opencode/boot.log
SERIAL     ?= stdio

# A re-run has to be distinguishable from a machine that booted twice. QEMU
# never truncates a terminal, so without this the previous session's output sits
# directly above the new boot and the two read as one log -- which is exactly
# how a "ghost session before the real boot" gets believed in.
#
# Only when the mirror is going to the terminal. Capturing to a file starts
# empty on its own and needs no help.
ifeq ($(SERIAL),stdio)
# printf carries only the escape sequences and echo carries the text. Putting the
# date inside the printf FORMAT string does not work: the shell does not expand
# `$(date)` inside single quotes, so printf is handed a literal `%H`, and dash's
# printf rejects it with "invalid format character" -- no header, and the recipe
# line dies. echo with double quotes expands normally and has no format string.
RUNHDR = @printf '\033[2J\033[H\033[1m'; echo '=== StrangeOS run at' "$$(date '+%H:%M:%S')" "$$(date '+%Y-%m-%d')" '==='; printf '\033[0m\n\n'
else
RUNHDR =
endif

# NOTE: audio is disabled. The Intel HDA driver finds no codec that ever answers,
# so there is no playback path (see kernel/kernel.c). To restore it, add to both
# recipes below:
#     -audiodev pa,id=snd0 -device intel-hda -device hda-output,audiodev=snd0
#
# Do NOT leave those lines commented out *inside* a recipe: the previous line ends
# in a backslash, so the shell joins them and `#` swallows the rest of the command
# -- which silently took out -usb and both -drive if=pflash lines, i.e. the whole
# OVMF firmware setup. That is exactly the bug this note replaces.
# -cpu host, on every recipe below: the kernel enables CR4.FSGSBASE so a .self
# can have a thread pointer for `__thread`, and QEMU's DEFAULT model (qemu64)
# TRAPS a write to that bit with #GP -- while the identical write leaving CR4
# alone succeeds, so the symptom is paging_init dying with CR4 reading
# unchanged. `-cpu host` passes the real CPU through, which has it. CPUID cannot
# be used to detect this: qemu64 and -cpu max both report leaf 0x80000001 EDX
# bit 0 as 0, and only one of them accepts the write. See paging.c.
run: all
	$(RUNHDR)
	@mkdir -p ~/strangeos/appempire/storage
	@echo "[VIRT] AppEmpire virtual store served from disk image (/KOVATI) - no host server needed"
	qemu-system-x86_64 \
		-enable-kvm \
		-cpu host \
		-m 4G \
		-vga std \
		-serial $(SERIAL) \
		-display gtk,grab-on-hover=on,show-menubar=off,zoom-to-fit=off \
		-audiodev pa,id=snd0 \
		-device intel-hda -device hda-output,audiodev=snd0 \
		-netdev user,id=net0 \
		-object filter-dump,id=f1,netdev=net0,file=/tmp/strangeos.pcap \
		-device e1000,netdev=net0 \
		-usb \
		-device usb-tablet \
		-drive if=pflash,format=raw,file=$(OVMF_CODE),readonly=on \
		-drive if=pflash,format=raw,file=$(OVMF_VARS) \
		-drive file=disk.img,format=raw,if=ide

run-usb: all
	$(RUNHDR)
	qemu-system-x86_64 \
		-enable_kvm \
		-cpu host \
		-m 4G \
		-vga std \
		-serial $(SERIAL) \
		-display gtk,grab-on-hover=on,show-menubar=off,zoom-to-fit=off \
		-netdev user,id=net0 \
		-object filter-dump,id=f1,netdev=net0,file=/tmp/strangeos.pcap \
		-device e1000,netdev=net0 \
		-usb \
		-device usb-kbd \
		-device usb-mouse \
		-drive if=pflash,format=raw,file=$(OVMF_CODE),readonly=on \
		-drive if=pflash,format=raw,file=$(OVMF_VARS) \
		-drive file=disk.img,format=raw,if=ide

run-nr: all
	$(RUNHDR)
	qemu-system-x86_64 \
		-enable-kvm \
		-cpu host \
		-m 4G \
		-no-reboot \
		-vga std \
		-serial $(SERIAL) \
		-display gtk,grab-on-hover=on,show-menubar=off,zoom-to-fit=off \
		-netdev user,id=net0 \
		-object filter-dump,id=f1,netdev=net0,file=/tmp/strangeos.pcap \
		-device e1000,netdev=net0 \
		-usb \
		-device usb-tablet \
		-drive if=pflash,format=raw,file=$(OVMF_CODE),readonly=on \
		-drive if=pflash,format=raw,file=$(OVMF_VARS) \
		-drive file=disk.img,format=raw,if=ide

# ============================================================
# Booting with a REAL virgl GPU instead of QEMU's stdvga.
#
# Three facts here were all measured, and each one reads like something else:
#
#   * GPUDEV must be virtio-vga, NOT virtio-gpu-pci. The latter takes this QEMU
#     down with a KVM internal error, RIP inside the virtio MMIO BAR. Measured
#     with KVM and without, and with disable-legacy=on: all three fail.
#
#   * The display backend MUST have OpenGL, and `gl=on` is a SEPARATE flag from
#     the backend. Neither half is optional and neither implies the other:
#         -display none            -> "does not have OpenGL support enabled"
#         -display gtk             -> the same error, with no hint that gl=on
#                                    is the missing piece
#     Both read exactly like "this QEMU has no virglrenderer", and it does have
#     one -- libvirglrenderer.so.1 is installed. So there are two correct
#     combinations and they are not interchangeable:
#
#         window:   -device virtio-vga-gl -display gtk,gl=on,...
#         headless: -device virtio-vga-gl -display egl-headless,gl=on
#
#     egl-headless gives GL *and* opens no window, which is why it is what the
#     `gpu` harness uses: the serial log and every headless check keep working.
#     `run-gpu` defaults to the gtk form because its whole job is a window.
#
#   * Both halves of that matter. Override the device to plain virtio-vga and you
#     get a 2D virtio GPU with no display constraint at all; keep the GL device
#     and you are committed to one of the two forms above. The guest tells you
#     which: the banner prints VIRGL=yes.
#
# ============================================================
# Why the defaults below are 2D + std + no gl=on. Read this before "fixing" it
# back to virtio-vga-gl.
#
# The mouse works under `make run` and does not under any virtio-GL recipe tried
# so far. What has been established:
#
#   * The guest side is not involved. ps2_mouse_poll() is POLLED off the i8042
#     status port -- IRQ 12 is never unmasked anywhere in the tree and never
#     needed to be. mouse.c integrates relative deltas with no screen-size
#     constant. desktop.c gates input only on mouse_init(). Keyboard working
#     while the mouse does not rules out window focus outright.
#   * `-device usb-tablet` is irrelevant. There is no USB stack in this kernel:
#     no uhci, no ehci, no xhci, nothing. The mouse has always been QEMU's PS/2
#     mouse on the i8042 aux port, which QEMU provides whether or not a tablet is
#     attached. The tablet coincided with a working mouse rather than causing it.
#   * Restoring `-vga std` did NOT bring the mouse back, with the GL device still
#     attached. That kills the "the display device changed" theory: stdvga was
#     primary in the failing run too.
#
# So exactly two differences remain between a working mouse and a dead one: the
# gl=on on the display backend, and the presence of an extra PCI device. The
# defaults below remove BOTH -- virtio-vga is the 2D device, and GPUWIN is
# character-for-character the display line `make run` uses. What is left is one
# extra PCI device, which is the thing under test.
#
# If the mouse works here, gl=on in QEMU's GTK backend was the cause and there is
# nothing to fix in this kernel. If it is still dead, the extra PCI device is
# implicated, which would be worth knowing and is a different investigation.
#
# virgl is not lost by any of this: `make gpu` runs it headlessly with
# egl-headless,gl=on and asserts VIRGL=yes and VIRGL 3D CONTEXT OK. The split is
# deliberate -- interact and test the 2D device, go headless for virgl.
# ============================================================
#
# NO `-vga std` on the GPU recipes. virtio-vga claims the primary VGA role and
# the guest gets its GOP framebuffer from it; adding std VGA alongside it puts
# two candidates for 0xc0000000 in the same machine.
# ============================================================

# 2D, not GL, on purpose. See the reasoning block below: the mouse works under
# `make run` and is dead in every virtio-GL configuration tried, and the one
# variable left that can be changed without touching the driver is the display
# backend.
GPUDEV      ?= virtio-vga
# DEFAULT IS `std`, and that is a deliberate fix, not a compromise.
#
# The mouse works under `make run` and does not under the GPU recipe, and the
# guest side is ruled out: ps2_mouse_poll() is polled off the i8042 (IRQ 12 is
# never unmasked anywhere and never needed to be), mouse.c integrates relative
# deltas with no screen-size constant, and desktop.c gates input only on
# mouse_init(). So the difference is on the QEMU side, and it is one of two
# things: the display device, or gl=on on the display backend.
#
# Rather than swap the display device out, KEEP IT. `-vga std` plus
# `-device virtio-vga-gl` is accepted by QEMU and both devices appear on the bus:
#
#     b00:02:00  1234:1111  class 0300  BAR00=c0000000/64   stdvga, primary
#     b00:03:00  1af4:1050  class 0300  BAR00=c1000000/64   virtio-vga-gl
#
# The guest still finds and drives the virtio GPU -- VIRGL=yes, CONTROLQ ROUND
# TRIP OK, VIRGL 3D CONTEXT OK, desktop up -- while its framebuffer, its window
# size and its PS/2 input are byte-for-byte the `run` configuration. The GPU
# device becomes purely additive instead of also perturbing the display path,
# which is what a test rig wants: one variable at a time.
#
# To go back to the GPU AS the primary display, which is the configuration where
# the mouse is dead:  make run-gpu GPUVGA=
GPUVGA      ?= std
# Two separate defaults, because the two targets want opposite things. Sharing
# one variable is what made `make run-gpu` open no window: it inherited the
# harness's headless backend.
# Character-for-character the display line `make run` uses. No gl=on -- that is
# deliberate, see the reasoning block above.
GPUWIN      ?= gtk,grab-on-hover=on,show-menubar=off,zoom-to-fit=off
GPUHEADLESS ?= egl-headless,gl=on
GPULOG      ?= /tmp/opencode/gpu.log

# Interactive boot with the GPU, IN A WINDOW. Serial goes to stdio, so the COM1
# mirror -- the thing every debug path in this tree writes to -- is on your
# terminal, and the desktop comes up in the QEMU window.
#
# `-usb -device usb-tablet` is NOT optional here and its absence cost a session.
# The `run` recipe has it and `run-gpu` originally did not, and the symptom is
# precisely "the desktop renders and then nothing you do to it does anything".
# Keep the two recipes' input setup identical; do not "simplify" this line away.
#
# `zoom-to-fit=on` for the same class of reason: the guest comes up 1920x1080
# under virtio-vga-gl but 1280x800 under stdvga, so a fixed-size window shows
# only part of the desktop. With grab-on-hover=on and zoom-to-fit=off the cursor
# walks off into the unscrolled region and looks frozen.
#
# If input is still dead after this, it is not the guest: `ps2_mouse_poll` is
# POLLED, not interrupt-driven, and it needs no IRQ 12 unmask (only pic_unmask(1)
# is ever called, for the keyboard). The guest-side path is resolution
# independent -- `mouse.c` integrates relative deltas and clamps against
# whatever mouse_clamp() was handed. Suspect window focus under the compositor
# before suspecting the kernel.
run-gpu: all
	$(RUNHDR)
	qemu-system-x86_64 \
		-enable-kvm \
		-cpu host \
		-m 4G \
		$(if $(GPUVGA),-vga $(GPUVGA)) \
		-device $(GPUDEV) \
		-display $(GPUWIN) \
		-serial $(SERIAL) \
		-netdev user,id=net0 \
		-device e1000,netdev=net0 \
		-usb \
		-device usb-tablet \
		-drive if=pflash,format=raw,file=$(OVMF_CODE),readonly=on \
		-drive if=pflash,format=raw,file=$(OVMF_VARS) \
		-drive file=disk.img,format=raw,if=ide

# Headless GPU boot: serial to $(GPULOG), QEMU killed the moment the boot is
# provably over, then the virtio-gpu result printed and asserted.
#
# QEMU's stderr is captured to $(GPULOG).err and that is NOT optional: a wrong
# virgl command encoding returns RESP_OK_NODATA to the guest and the only
# complaint anywhere is virglrenderer's, on stderr. Without the redirect a bad
# encoding is indistinguishable from a good one.
gpu: all
	@mkdir -p $(dir $(GPULOG))
	@rm -f $(GPULOG) $(GPULOG).err
	@qemu-system-x86_64 \
		-enable-kvm -cpu host -m 4G \
		-device $(GPUDEV) \
		-display $(GPUHEADLESS) \
		-serial file:$(GPULOG) \
		-netdev user,id=net0 \
		-device e1000,netdev=net0 \
		-drive if=pflash,format=raw,file=$(OVMF_CODE),readonly=on \
		-drive if=pflash,format=raw,file=$(OVMF_VARS) \
		-drive file=disk.img,format=raw,if=ide \
		>$(GPULOG).err 2>&1 & echo $$! > $(GPULOG).pid
	@i=0; while [ $$i -lt 120 ]; do \
		grep -q 'launching desktop' $(GPULOG) 2>/dev/null && break; \
		i=$$((i+1)); sleep 0.15; \
	done
	@sleep 0.5; kill -9 $$(cat $(GPULOG).pid) 2>/dev/null; rm -f $(GPULOG).pid
	@echo "--- virtio-gpu ---"
	@tr -d '\r' < $(GPULOG) | grep -E '^virtio: ' || echo "NO VIRTIO LINES"
	@echo "--- virglrenderer (QEMU stderr) ---"
	@cat $(GPULOG).err
	@echo "--- assert ---"
	@tr -d '\r' < $(GPULOG) | grep -q 'VIRGL=yes' \
		|| { echo "FAIL: virgl not negotiated"; exit 1; }
	@tr -d '\r' < $(GPULOG) | grep -q 'VIRGL 3D CONTEXT OK' \
		|| { echo "FAIL: no live virgl 3d context"; exit 1; }
	@tr -d '\r' < $(GPULOG) | grep -q 'launching desktop' \
		|| { echo "FAIL: desktop never came up"; exit 1; }
	@echo "PASS: virgl negotiated, 3d context live, desktop up.  log: $(GPULOG)"

# Persistent "installed" drive: keeps state across runs (unlike disk.img which
# `make` rebuilds). Boots with virgl for full quality and a real login screen.
SAVEIMG     ?= disk-run.img
SAVEVARS    ?= ovmf/OVMF_VARS_RUN.fd
SAVEDEV     ?= virtio-vga-gl
SAVEDISP    ?= gtk,gl=on,grab-on-hover=on,show-menubar=off,zoom-to-fit=off
SAVEDATA_LBA ?= 86016

run-save: all
	@echo "run-save: preparing fresh $(SAVEIMG) from disk.img"
	@cp disk.img $(SAVEIMG)
	@cp $(OVMF_VARS) $(SAVEVARS)
	@# Ensure login is configured on the saved data partition (full login screen).
	@printf 'login_user=Nik\nlogin_password=1010\n' > /tmp/strangeos_save_sysconf.cfg
	@mcopy -o -i "$(SAVEIMG)@@$$(( $(SAVEDATA_LBA) * 512 ))" /tmp/strangeos_save_sysconf.cfg ::/SYSCONF.CFG
	@echo "run-save: configured login (Nik/1010)"
	$(RUNHDR)
	qemu-system-x86_64 \
		-enable-kvm \
		-cpu host \
		-m 4G \
		-device $(SAVEDEV) \
		-display $(SAVEDISP) \
		-serial $(SERIAL) \
		-netdev user,id=net0 \
		-device e1000,netdev=net0 \
		-usb \
		-device usb-tablet \
		-drive if=pflash,format=raw,file=$(OVMF_CODE),readonly=on \
		-drive if=pflash,format=raw,file=$(SAVEVARS) \
		-drive file=$(SAVEIMG),format=raw,if=ide

# Header dependencies, generated by -MMD -MP above. The '-' prefix means a
# missing .d file (a clean tree, or an object built before this existed) is not
# an error. -MP adds phony targets for the headers so deleting one does not
# wedge make.
-include $(OBJS:.o=.d)

