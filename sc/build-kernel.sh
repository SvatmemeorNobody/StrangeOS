#!/bin/sh
# Compile a SC kernel (.sc) to a GPU code object for gfx803.
#
# THE COMPILER PATH IS VERIFIED END TO END. The runtime half is not -- see
# SCIR.md and the note at the bottom of q5.c.
#
# C source -> LLVM IR -> GCN ISA -> .hsaco
#
# `llc` is AMD's GCN backend, and it is happy to target gfx803 (Polaris 20,
# the RX 580) even though ROCm's *runtime* refuses that chip -- see SCIR.md.
set -e
LLVM=/opt/rocm/llvm/bin
ARCH=${ARCH:-gfx803}
[ "$1" = "--arch" ] && { ARCH=$2; shift 2; }
IN=$1
OUT=${2:-${IN%.sc}.hsaco}
$LLVM/clang -x c --target=amdgcn -mcpu=$ARCH -O2 -ffreestanding -fno-builtin \
            -S -emit-llvm "$IN" -o "${OUT%.hsaco}.ll"
$LLVM/llc -mcpu=$ARCH "${OUT%.hsaco}.ll" -filetype=obj -o "$OUT"
echo "wrote $OUT  ($(wc -c < "$OUT") bytes)"
$LLVM/llvm-objdump -d "$OUT" | grep -cE '^\s+[sv]_' | xargs echo "GCN instructions:"
