CLANG = clang
LD    = ld.lld

CFLAGS = --target=x86_64-unknown-none \
         -ffreestanding -fno-builtin -fno-stack-protector \
         -mno-red-zone -mno-sse -mno-sse2 \
         -fno-pic -fno-pie \
         -O2 -Wall -Wextra

# Every .self built here. `hello` is the original hand-tested program; the
# t_* entries are the harness's own probes and each exercises a different part
# of the syscall table (see ../../check.zsh for what each one asserts).
#
#   hello   - the original: printf, puts, gfx_*, read_key
#   t_puts  - a single SYS->puts() of a known literal, for byte-exactness
#   t_dims  - gfx_width/gfx_height printed as decimal, plus SYS->version
#   t_key   - one SYS->read_key() of an extended scancode, reported back
#   t_scan  - one SYS->read_key() of a printable ASCII character, reported back
#   t_gfx   - a full-screen fill plus a known string, so the harness can
#             screendump the framebuffer and compare it pixel for pixel
#
# The root makefile copies userland/*.self into disk.img with a glob, so new
# programs are picked up without touching the top-level makefile.
PROGS = hello t_puts t_dims t_key t_scan t_gfx t_audio t_exit t_net t_pf pong snake tetris gamecenter notepad keyraw t_map t_dyn sw3d angle t_app3d t_drv t_mmap2 asm imgview t_link t_tls t_sse t_inject t_sysv zeta

# mysti is NOT in this list. It is a stale 598-line ring-3 subset of the kernel's own
# browser (kernel/apps/mysti/mysti.c, 4422 lines): same #included parser, no CSS,
# no layout, no chrome, no networking -- its own header says so. And it does not build:
# it calls kzalloc/kfree/krealloc, which are kernel memory functions that do not
# exist in userland, so it has not linked since the kernel's allocator got them.
#
# It stayed invisible because nothing invalidated the userland stamp for a long
# time, and the first thing that did -- adding t_link.c -- surfaced it as a build
# break that looked like the new file's fault. Left here, commented out rather than
# deleted, so restoring it is one line when someone wants the renderer as a .self
# again. The kernel app is the browser; this is a second copy of its parser.
#
# NOTE: the root makefile stages userland/*.self into disk.img with a glob, so
# removing it from PROGS also removes mysti.self from the image.

all: $(addsuffix .self, $(PROGS))

%.o: %.c lib/libstrange.h
	$(CLANG) $(CFLAGS) -Ilib -c $< -o $@

libstrange.o: lib/libstrange.c lib/libstrange.h
	$(CLANG) $(CFLAGS) -Ilib -c $< -o $@

# ---- SSE at ring 3 ----------------------------------------------------------
#
# t_sse is the probe that proves the FPU and SSE work for a .self program. It
# is built with SSE ENABLED on purpose -- CFLAGS above says -mno-sse, which is
# right for every other program here (they have no floats and the kernel keeps
# no FPU state), and wrong for this one, whose entire purpose is to do
# double-precision arithmetic.
#
# The later flags win, so -msse2 -msse override the -mno-sse -mno-sse2 above.
t_sse.o: t_sse.c lib/libstrange.h
	$(CLANG) $(CFLAGS) -msse2 -msse -Ilib -c $< -o $@

# zeta uses doubles heavily (Riemann zeta numerical scan).
zeta.o: zeta.c lib/libstrange.h
	$(CLANG) $(CFLAGS) -msse2 -msse -Ilib -c $< -o $@

%.elf: %.o libstrange.o lib/strange.ld
	$(LD) -T lib/strange.ld --oformat=elf64-x86-64 -o $@ $*.o libstrange.o

%.self: %.elf tools/packself.py
	python3 tools/packself.py $< $@

# mysti.self #includes the kernel's HTML parser rather than linking a second
# copy of it: a parser that can drift between the app and the program is not one
# parser. That file lives outside this directory and outside SELF_SRCS in the
# root makefile, so it is named explicitly here -- otherwise editing the parser
# rebuilds the kernel app and leaves mysti.self holding the old one.
mysti.o: mysti.c lib/libstrange.h ../kernel/apps/mysti/mysti_html.c \
        ../kernel/apps/mysti/mysti_css.c \
        ../kernel/apps/mysti/mysti_html.h ../kernel/apps/mysti/mysti_css.h \
        ../kernel/lib/font/font8x8.c

# imgview.c carries the 8x8 font as an @@FONT@@ marker, spliced from the kernel's
# own table by tools/genfont.py. Named as a prerequisite so editing the font
# rebuilds the program -- this makefile tracks no header dependencies, and a
# regenerated table nobody depends on is a table that goes stale silently.
imgview.c: ../kernel/lib/font/font8x8.c tools/genfont.py
	python3 tools/genfont.py ../kernel/lib/font/font8x8.c $@

# ---- a shared object, and a .self that carries one -------------------
#
# This is the first thing in the tree that is not one flat blob. libdyn_demo.so
# is built -fPIC -shared, so it has a PLT, a GOT and relocations the LINKER
# cannot resolve -- because where the object ends up is not known until load
# time. The loader in kernel/lib/dynload maps it and applies them, and t_dyn
# calls into it through SYS->dyn_bind().
#
# The demo library deliberately imports host_note(), which lives in t_dyn's own
# .text. That cross-object reference is the point: it is an undefined symbol at
# link time, so the object cannot work until something resolves it, which is
# exactly the machinery being tested. A library that only called its own
# functions would pass even if the loader did nothing at all.
#
# -fPIC is NOT in CFLAGS above, deliberately. Every other program is -fno-pic -
# -fno-pie, because they are copied to a fixed address and a PIC stub would
# reach through the GOT for no reason. A dynlib is the one case that needs it.
DYN_CFLAGS = --target=x86_64-unknown-none \
             -ffreestanding -fno-builtin -fno-stack-protector \
             -mno-red-zone -mno-sse -mno-sse2 \
             -fPIC \
             -O2 -Wall -Wextra

# The dependency, built FIRST so libdyn_demo.so can be linked against it and end
# up with a real DT_NEEDED entry. -Wl,-soname gives it the name its dependent will
# look for; without one the loader falls back to the file name, which works but
# would not exercise the SONAME path.
libdyn_base.so: libdyn_base.c
	$(CLANG) $(DYN_CFLAGS) -shared -nostdlib -Wl,-soname,libdyn_base.so \
	    -o $@ $<

# Linked against libdyn_base.so, so this object has undefined symbols that only
# exist once the dependency is loaded. Listing it BEFORE its dependency in the
# packself command line below is deliberate: the loader must compute the
# relocation order from the DT_NEEDED lists, not from the order given here.
libdyn_demo.so: libdyn_demo.c libdyn_base.so
	$(CLANG) $(DYN_CFLAGS) -shared -nostdlib -Wl,-soname,libdyn_demo.so \
	    -o $@ $< libdyn_base.so

# A library with a real DT_INIT_ARRAY and, in the RELR variant, a real DT_RELR
# table. It is the test for the two features that have nothing to do with each
# other except that both are things a real library has and a loader silently
# ignores if it does not handle them.
libdyn_init.so: libdyn_init.c
	$(CLANG) $(DYN_CFLAGS) -shared -nostdlib -Wl,-soname,libdyn_init.so \
	    -o $@ $<

# Same library with its R_X86_64_RELATIVE relocations moved into a DT_RELR table.
#
# lld 22.1.8 predates -z pack-relative-relocs and rejects the flag outright, so
# nothing here can LINK one. mkrelr.py therefore rewrites the finished library's
# dynamic section, which is the same transformation the linker flag performs: the
# code, segments, permissions, symbols and DT_NEEDED are all still the linker's,
# and only the relocation table changes. See the tool for what it refuses.
libdyn_init_relr.so: libdyn_init.so tools/mkrelr.py
	python3 tools/mkrelr.py $< $@

t_dyn.self: t_dyn.elf tools/packself.py libdyn_demo.so libdyn_base.so libdyn_init_relr.so
	python3 tools/packself.py $< $@ libdyn_demo.so libdyn_base.so libdyn_init_relr.so

# ---- a program that is LINKED against its libraries ------------------------
#
# The third build shape, and the one that was missing. A shared object is -fPIC
# and self-contained. A flat blob is -fno-pic and self-contained. A program that
# CALLS into a library is -fPIC and NOT self-contained: its own .rela.plt holds
# R_X86_64_JUMP_SLOT relocations that mean nothing until the loader has applied
# them, and it cannot even be LINKED without a dynamic section.
#
# So three things are different and all three are required:
#
#   -fPIC          DYN_CFLAGS, not CFLAGS. A non-PIC object linked against a
#                 shared library gets copy relocations and a PLT it cannot use.
#   lib/dyn.ld     not lib/strange.ld, which discards .rela*/.got*/.plt*. A
#                 program built with it has no relocation to apply, which is
#                 why "the linker refuses to link a program against a library"
#                 was the design and not an obstacle.
#   --self         packself embeds t_link's OWN ELF as library-table entry 0,
#                 flagged, and the loader relocates the program in place. Without
#                 it the .rela.plt that the link just created is never applied and
#                 the first dyn_add() call jumps to address 0.
#
# The libraries are listed dependency-FIRST on purpose: relocation order is
# computed from DT_NEEDED at load time, so the order here must not matter, and
# t_dyn already proves it does not.
t_link.o: t_link.c lib/libstrange.h
	$(CLANG) $(DYN_CFLAGS) -Ilib -c $< -o $@

t_link.elf: t_link.o libstrange.o lib/dyn.ld libdyn_demo.so libdyn_base.so
	$(LD) -T lib/dyn.ld --oformat=elf64-x86-64 -o $@ t_link.o libstrange.o \
	    libdyn_demo.so libdyn_base.so

t_link.self: t_link.elf tools/packself.py libdyn_demo.so libdyn_base.so
	python3 tools/packself.py $< $@ --self libdyn_demo.so libdyn_base.so

# ---- thread-local storage -------------------------------------------------
#
# Built with the ordinary CFLAGS, so -fno-pic, so clang emits R_X86_64_TPOFF32
# and nothing else. That is the whole reason this does NOT use DYN_CFLAGS: -fPIC
# would make every __thread access general-dynamic, needing __tls_get_addr and a
# DTV, which the loader refuses by relocation type.
#
# Still needs lib/dyn.ld and --self, for reasons that have nothing to do with PIC:
#
#   dyn.ld  strange.ld discards .rela*, so a program built with it has no TPOFF
#           relocation to apply and the access silently resolves to %fs:0.
#   --self  the loader sizes the thread block from PT_TLS, and only an embedded
#           program ELF carries a PT_TLS. packself.py refuses a __thread program
#           packed without --self rather than let it read the wrong address.
#
# And it needs no libraries at all, which is the point: the self entry is bounded
# by the next entry, or by the end of the file when there is none.
t_tls.elf: t_tls.o libstrange.o lib/dyn.ld
	$(LD) -T lib/dyn.ld --oformat=elf64-x86-64 -o $@ t_tls.o libstrange.o

t_tls.self: t_tls.elf tools/packself.py
	python3 tools/packself.py $< $@ --self

# ---- a software 3D rasterizer, and a .self that carries it ------------
#
# libsw3d.so is a freestanding ET_DYN ELF: no libc, no syscalls, just
# arithmetic on a framebuffer pointer the program hands it. sw3d.self reaches
# it BY NAME through SYS->dyn_bind() rather than linking against it -- the
# loader runs after the program is placed, so there is no .rela.plt to apply,
# and asking by name is the honest interface for that.
libsw3d.so: libsw3d.c
	$(CLANG) $(DYN_CFLAGS) -shared -nostdlib -Wl,-soname,libsw3d.so \
	    -o $@ $<

sw3d.self: sw3d.elf tools/packself.py libsw3d.so
	python3 tools/packself.py $< $@ libsw3d.so

# Same library, different use: angle.self drives sw3d's camera and world-space
# quads instead of the spinning cube, so it walks a corridor. Carrying
# libsw3d.so is what makes it a test of the loader as well.
angle.self: angle.elf tools/packself.py libsw3d.so
	python3 tools/packself.py $< $@ libsw3d.so

# ============================================================
# The in-OS C compiler
#
# cc.self is a C compiler that runs INSIDE StrangeOS: it reads a .c file from
# the disk and writes a .self that StrangeOS can execute. The front end is
# chibicc (vendored in ../chibicc); the assembler and the driver are in cc/.
#
# chibicc's own driver is NOT used: that one is a HOST program which shells
# out to `as` and `ld`. There is no as and no ld inside StrangeOS, so the
# assembly goes to cc/asm.c instead, which produces the flat image the .self
# loader wants directly -- no ELF, no link step.
#
# -msse2: chibicc's parser evaluates floating-point constant expressions, and
# a function that RETURNS a double needs an SSE register to return it in.
# The target's usual -mno-sse cannot express that. The kernel now enables the
# FPU and SSE (CR0.EM cleared, CR4.OSFXSR set) and saves the SSE state per
# thread, so a program may use it.
#
# -nostdlibinc: the host's /usr/include must not be reachable. The compiler
# runs on StrangeOS, where the only headers that exist are the ones in
# cc/include. A header that silently comes from the host is a header that will
# not be there at run time.
CC_RES := $(shell $(CLANG) --target=x86_64-unknown-none -print-resource-dir)

CC_CFLAGS = --target=x86_64-unknown-none \
            -ffreestanding -fno-builtin -fno-stack-protector \
            -mno-red-zone \
            -fno-pic -fno-pie \
            -msse2 -msse \
            -O1 -Wall -Wextra \
            -nostdlibinc -isystem $(CC_RES)/include \
            -Icc/include -I../chibicc

CC_HDRS = $(wildcard cc/include/*.h) $(wildcard cc/include/sys/*.h) ../chibicc/chibicc.h

CC_OBJS = cc/cclib.o cc/cc.o cc/asm.o \
          cc/ch_tokenize.o cc/ch_parse.o cc/ch_type.o cc/ch_preprocess.o \
          cc/ch_hashmap.o cc/ch_strings.o cc/ch_unicode.o cc/ch_codegen.o

cc/%.o: cc/%.c $(CC_HDRS)
	$(CLANG) $(CC_CFLAGS) -c $< -o $@

cc/ch_%.o: ../chibicc/%.c ../chibicc/chibicc.h $(CC_HDRS)
	$(CLANG) $(CC_CFLAGS) -c $< -o $@

cc/cc.elf: $(CC_OBJS) lib/strange.ld
	$(LD) -T lib/strange.ld --oformat=elf64-x86-64 -o $@ $(CC_OBJS)

cc.self: cc/cc.elf tools/packself.py
	python3 tools/packself.py $< $@

# ============================================================
# Writing a 3D .self:  make -C userland app NAME=thing LIBS=sw3d
#
# Both rules above are the same two lines with a different name in them, which
# is exactly the shape of thing nobody copies correctly. This generates the
# rule instead:
#
#   make -C userland app NAME=mygame          -> a plain .self
#   make -C userland app NAME=mygame LIBS=sw3d -> packs libsw3d.so with it
#
# LIBS is a space-separated list of bare names; `foo` means libfoo.so, which is
# how they are all built here.
#
# WHY THE LIBRARY AND NOT SYSCALLS. It is tempting to think "3D apps" means
# putting the rasterizer in the kernel and adding syscalls. That cannot work on
# this machine as it stands, and the reason is worth writing down:
#
#   * The kernel is float-free, and adding so much as one `float` breaks the
#     LINK with `undefined symbol: _fltused`. That is the small problem.
#   * The kernel also never enables the FPU or SSE -- there is no CR0 FPU bit
#     set and no FXSAVE anywhere in cpu.c. So every float instruction would take
#     #NM before it produced a value. That is the real one, and it is not a
#     link problem at all; it is a missing-mode problem, and enabling SSE means
#     also dealing with the FXSAVE area, exception fixup for SIMD, and the fact
#     that a kernel compiled for MS x64 does not preserve XMM registers across
#     calls the way SysV does.
#
# So the rasterizer stays a freestanding ET_DYN .so, loaded by the same dynamic
# linker everything else uses, reached by SYS->dyn_bind(). A .self that wants
# geometry packs libsw3d.so and calls it by name. That path is already proven by
# sw3d.self and angle.self.
# ============================================================

APP_LIBS = $(strip $(foreach l,$(LIBS),$(if $(findstring lib%,$(l)),$(l),lib$(l).so)))

# t_app3d packs libsw3d.so, so it needs its own rule. Being in PROGS is not
# enough: the generic `%.self: %.elf tools/packself.py` rule matches first and
# packs with NO libraries, and the `app` helper's lib-aware behaviour only
# applies when you invoke `make app` directly. The result built and ran fine and
# every dyn_bind returned 0.
t_app3d.self: t_app3d.elf tools/packself.py libsw3d.so
	python3 tools/packself.py $< $@ libsw3d.so

.PHONY: app
app:
	@if [ -z "$(NAME)" ]; then \
		echo "usage: make -C userland app NAME=foo [LIBS=sw3d]"; exit 2; \
	fi
	@if [ ! -f "$(NAME).c" ]; then \
		echo "no $(NAME).c -- write the program first"; exit 2; \
	fi
	@$(MAKE) --no-print-directory $(NAME).elf
	@$(MAKE) --no-print-directory $(APP_LIBS)
	@rm -f $(NAME).self
	@python3 tools/packself.py $(NAME).elf $(NAME).self $(APP_LIBS) > .applog 2>&1 \
		|| { cat .applog; echo "pack failed"; rm -f .applog; exit 2; }
	@cat .applog
	@# The library list must actually be IN the image. A generated make rule
	@# gets this wrong silently and the .self builds fine either way: in a
	@# recipe `$$(APP_LIBS)` is expanded by the SHELL, not by make, so it
	@# becomes an empty command substitution and packself is called with no
	@# libraries at all. The program then packs, loads and runs -- and every
	@# dyn_bind for a library symbol returns 0. So assert on packself's own
	@# count instead of trusting that the argument reached it.
	@#
	@# The output has to go through a FILE, not a shell variable: each `@` line
	@# below is its own shell, so a variable set on one line does not exist on
	@# the next. That is a make property, not a shell one, and it fails
	@# silently as an empty string.
	@want=`echo '$(APP_LIBS)' | wc -w`; \
	 got=`sed -n 's/.*libs=\([0-9][0-9]*\).*/\1/p' .applog`; \
	 rm -f .applog; \
	 if [ "$$got" != "$$want" ]; then \
	   echo "APP FAILED: asked for $$want librar(y/ies), packself embedded [$$got]"; \
	   exit 2; \
	 fi
	@echo "  APP  $(NAME).self  (libs: $(if $(APP_LIBS),$(APP_LIBS),none), verified present)"

# Headless harness: boots QEMU with no display, drives it through the monitor
# and asserts on the COM1 log. Lives at the repo root so it can build the
# kernel too; `make check` from the root is the supported entry point.
CHECK = ../check.zsh

check: all
	@$(CHECK)

# Also fail on the assertions check.zsh classifies as KNOWN-FAIL (currently:
# everything that depends on the .self -> kernel calling convention agreeing).
check-strict: all
	@$(CHECK) --strict

# Re-run the assertions against a serial log captured earlier, no QEMU.
recheck:
	@$(CHECK) --log "$(LOG)"

clean:
	rm -f *.o *.elf *.self *.so

.PHONY: all check check-strict recheck clean
