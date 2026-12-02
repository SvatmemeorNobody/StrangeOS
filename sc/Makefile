# The two-file model.
#
#   kernel.sc -> build-kernel.sh -> .hsaco      (GPU, compiled ahead of time)
#   host.c    -> gcc -lscir                    (CPU, ordinary C)
#
# There is no combined compiler and no special build. host.c does not know that
# a shader exists beyond the path to a file.
CC      ?= gcc
ARCH    ?= gfx803
CFLAGS  ?= -O2 -Wall -Wextra

all: libscir.a host gfx803/saxpy.hsaco

libscir.a: scir.o
	$(AR) rcs $@ $^

scir.o: scir.c scir.h
	$(CC) $(CFLAGS) -c $< -o $@

host: host.c scir.h libscir.a
	$(CC) $(CFLAGS) -o $@ host.c -L. -lscir

# The code object is named for the chip it targets, so a tree can hold one per
# GPU at once and a host program picks by asking scirDeviceName().
gfx803/%.hsaco: %.sc build-kernel.sh
	@mkdir -p gfx803
	ARCH=$(ARCH) ./build-kernel.sh $< $@

clean:
	rm -f libscir.a libscir.o host gfx803/*.hsaco *.hsaco

.PHONY: all clean

# ---- what to run -------------------------------------------------------
#
#   make run          normal privileges
#   sudo make run     as root
#
# If `sudo make run` works and `make run` does not, the library is fine and
# the block is amdkfd refusing a device context to an unprivileged process.
# That is the single question this whole directory exists to answer.
run: host gfx803/saxpy.hsaco
	./host

run-root: host gfx803/saxpy.hsaco
	@echo "--- running as root ---"
	@sudo ./host || echo "(no sudo available; run this yourself)"
