#!/usr/bin/env bash
#
# run.sh -- the oracle test for the StrangeOS in-OS assembler.
#
# WHAT IT PROVES
#
# For each test C file:
#
#   1. chibicc (built on the HOST from ../../../../chibicc) turns it into
#      AT&T assembly.  That is the exact input the assembler is built for.
#   2. GNU as assembles it and GNU ld links it, with a linker script that
#      pins .text, .data and .bss at known addresses.
#   3. The bytes of the linked .text and .data are extracted.
#   4. OUR assembler assembles the same assembly text, with the same layout.
#   5. The two are compared byte for byte, and the .bss sizes are compared.
#
# A difference is a FAIL.  There is no tolerance and no "close enough": the
# assembler has to agree with GNU as exactly, because a program that is two
# bytes out is a program that crashes somewhere else.
#
# It also runs a handful of NEGATIVE tests: an SSE instruction, an unknown
# directive and an undefined symbol must each be refused, with a message
# that says why.
#
# usage: ./run.sh            -- run everything
#        ./run.sh <case>     -- run one case (the name of a file in cases/)

set -u

HERE=$(cd "$(dirname "$0")" && pwd)
CC_DIR=$(cd "$HERE/.." && pwd)
REPO=$(cd "$CC_DIR/../.." && pwd)
BUILD="${ASM_TEST_BUILD:-/tmp/strangeos-asmtest}"

# The flat layout both sides use.  The .data of a program holds absolute
# addresses (a .quad pointing at a string), so the two assemblers have to
# agree on where everything is -- not just on the relative distances.
TEXT_BASE=0x100000
DATA_BASE=0x400000
BSS_BASE=0x600000

mkdir -p "$BUILD"

say() { printf '%s\n' "$*"; }
rule() { printf -- '---------------------------------------------------------------\n'; }

# ---------------------------------------------------------------- chibicc

CHIBICC="$BUILD/chibicc"
if [ ! -x "$CHIBICC" ] || [ "$REPO/chibicc/codegen.c" -nt "$CHIBICC" ]; then
    say "building chibicc on the host ..."
    # shellcheck disable=SC2086
    clang -std=gnu11 -O1 -w -I "$REPO/chibicc" -o "$CHIBICC" "$REPO"/chibicc/*.c \
        || { say "FAIL: could not build chibicc"; exit 1; }
fi

# ------------------------------------------------------------- the driver

ASMTEST="$BUILD/asmtest"
if [ ! -x "$ASMTEST" ] || [ "$CC_DIR/asm.c" -nt "$ASMTEST" ] ||
   [ "$HERE/asmtest.c" -nt "$ASMTEST" ]; then
    say "building the assembler and its test driver ..."
    clang -std=gnu11 -O1 -g -Wall -Wextra -I "$CC_DIR" \
        -o "$ASMTEST" "$HERE/asmtest.c" "$CC_DIR/asm.c" \
        || { say "FAIL: could not build the assembler"; exit 1; }
fi

# ------------------------------------------------------- the linker script

LDS="$BUILD/oracle.lds"
cat > "$LDS" <<EOF
SECTIONS {
  .text $TEXT_BASE : { *(.text) }
  .data $DATA_BASE : { *(.data) }
  .bss  $BSS_BASE  : { *(.bss) *(COMMON) }
}
EOF

# ------------------------------------------------------------- comparison

pass=0
fail=0
failed_cases=""

# The size of a section in a linked ELF, in decimal.
elf_section_size() {
    local elf="$1" name="$2"
    local hex
    hex=$(objdump -h "$elf" | awk -v s="$name" '$2 == s { print $3; exit }')
    [ -n "$hex" ] || { echo -1; return; }
    printf '%d' "0x$hex"
}

# The bytes of a section in a linked ELF.
elf_section_bytes() {
    local elf="$1" name="$2" out="$3"
    if objdump -h "$elf" | awk -v s="$name" '$2 == s { found = 1 } END { exit !found }'; then
        objcopy -O binary --only-section="$name" "$elf" "$out" 2>/dev/null
    else
        : > "$out"
    fi
}

report_difference() {
    local what="$1" a="$2" b="$3"
    local sa sb
    sa=$(wc -c < "$a")
    sb=$(wc -c < "$b")
    say "     $what differs:"
    say "       gas: $sa bytes   ours: $sb bytes"
    if [ "$sa" = "$sb" ] && [ "$sa" -gt 0 ]; then
        cmp -l "$a" "$b" 2>/dev/null | head -8 | while read -r off v1 v2; do
            printf '       byte %s: gas %s ours %s\n' "$((off - 1))" "$v1" "$v2"
        done
    fi
}

run_case() {
    local src="$1"
    local name
    name=$(basename "$src" .c)
    local s="$BUILD/$name.s"
    local o="$BUILD/$name.o"
    local elf="$BUILD/$name.elf"

    rule
    say "case: $name"

    if ! "$CHIBICC" -S -o "$s" "$src" > "$BUILD/$name.cc.log" 2>&1; then
        say "     FAIL: chibicc could not compile it"
        sed 's/^/       /' "$BUILD/$name.cc.log"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
        return
    fi

    if ! as -o "$o" "$s" > "$BUILD/$name.as.log" 2>&1; then
        say "     FAIL: GNU as could not assemble it"
        sed 's/^/       /' "$BUILD/$name.as.log"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
        return
    fi

    if ! ld -T "$LDS" -o "$elf" "$o" > "$BUILD/$name.ld.log" 2>&1; then
        say "     FAIL: GNU ld could not link it"
        sed 's/^/       /' "$BUILD/$name.ld.log"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
        return
    fi

    local ok=1

    elf_section_bytes "$elf" .text "$BUILD/$name.gas.text"
    elf_section_bytes "$elf" .data "$BUILD/$name.gas.data"
    local gas_bss
    gas_bss=$(elf_section_size "$elf" .bss)

    if ! "$ASMTEST" "$s" "$BUILD/$name.ours" "$TEXT_BASE" "$DATA_BASE" "$BSS_BASE" \
            > "$BUILD/$name.ours.log" 2>&1; then
        say "     FAIL: our assembler refused it"
        sed 's/^/       /' "$BUILD/$name.ours.log"
        ok=0
    else
        if ! cmp -s "$BUILD/$name.gas.text" "$BUILD/$name.ours.text"; then
            report_difference ".text" "$BUILD/$name.gas.text" "$BUILD/$name.ours.text"
            ok=0
        fi
        if ! cmp -s "$BUILD/$name.gas.data" "$BUILD/$name.ours.data"; then
            report_difference ".data" "$BUILD/$name.gas.data" "$BUILD/$name.ours.data"
            ok=0
        fi
        local our_bss
        our_bss=$(sed -n 's/.*bss_len=\([0-9]*\).*/\1/p' "$BUILD/$name.ours.log")
        # a section with no contents at all does not appear in the linked ELF;
        # its size is zero, not "missing".
        if [ "$gas_bss" = "-1" ]; then
            gas_bss=0
        fi
        if [ "$gas_bss" != "$our_bss" ]; then
            say "     .bss size differs: gas $gas_bss ours $our_bss"
            ok=0
        fi
    fi

    if [ "$ok" = 1 ]; then
        say "     PASS  $(cat "$BUILD/$name.ours.log" 2>/dev/null)"
        pass=$((pass + 1))
    else
        say "     FAIL"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
    fi
}

# ------------------------------------------------------------ negative tests

negative_case() {
    local name="$1" want="$2" body="$3"
    local f="$BUILD/neg_$name.s"
    printf '%s\n' "$body" > "$f"
    local out
    out=$("$ASMTEST" "$f" "$BUILD/neg_$name" 0 0 0 2>&1)
    local rc=$?
    if [ "$rc" = 0 ]; then
        say "     FAIL: $name was accepted"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
        return
    fi
    case "$out" in
        *"$want"*)
            say "     PASS  $name refused: $out"
            pass=$((pass + 1))
            ;;
        *)
            say "     FAIL: $name refused, but the message did not mention '$want':"
            say "       $out"
            fail=$((fail + 1))
            failed_cases="$failed_cases $name"
            ;;
    esac
}

# A hand-written assembly file: the instruction forms chibicc does not emit.
# Same comparison, same layout, same rules.
run_hand_file() {
    local sfile="$1"
    local name
    name=$(basename "$sfile" .s)
    local o="$BUILD/$name.o"
    local elf="$BUILD/$name.elf"

    rule
    say "case: $name (hand written)"

    if ! as -o "$o" "$sfile" > "$BUILD/$name.as.log" 2>&1; then
        say "     FAIL: GNU as could not assemble it"
        sed 's/^/       /' "$BUILD/$name.as.log"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
        return
    fi
    if ! ld -T "$LDS" -o "$elf" "$o" > "$BUILD/$name.ld.log" 2>&1; then
        say "     FAIL: GNU ld could not link it"
        sed 's/^/       /' "$BUILD/$name.ld.log"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
        return
    fi

    local ok=1
    elf_section_bytes "$elf" .text "$BUILD/$name.gas.text"
    elf_section_bytes "$elf" .data "$BUILD/$name.gas.data"
    local gas_bss
    gas_bss=$(elf_section_size "$elf" .bss)

    if ! "$ASMTEST" "$sfile" "$BUILD/$name.ours" "$TEXT_BASE" "$DATA_BASE" "$BSS_BASE" \
            > "$BUILD/$name.ours.log" 2>&1; then
        say "     FAIL: our assembler refused it"
        sed 's/^/       /' "$BUILD/$name.ours.log"
        ok=0
    else
        if ! cmp -s "$BUILD/$name.gas.text" "$BUILD/$name.ours.text"; then
            report_difference ".text" "$BUILD/$name.gas.text" "$BUILD/$name.ours.text"
            ok=0
        fi
        if ! cmp -s "$BUILD/$name.gas.data" "$BUILD/$name.ours.data"; then
            report_difference ".data" "$BUILD/$name.gas.data" "$BUILD/$name.ours.data"
            ok=0
        fi
        local our_bss
        our_bss=$(sed -n 's/.*bss_len=\([0-9]*\).*/\1/p' "$BUILD/$name.ours.log")
        if [ "$gas_bss" = "-1" ]; then
            gas_bss=0
        fi
        if [ "$gas_bss" != "$our_bss" ]; then
            say "     .bss size differs: gas $gas_bss ours $our_bss"
            ok=0
        fi
    fi

    if [ "$ok" = 1 ]; then
        say "     PASS  $(cat "$BUILD/$name.ours.log" 2>/dev/null)"
        pass=$((pass + 1))
    else
        say "     FAIL"
        fail=$((fail + 1))
        failed_cases="$failed_cases $name"
    fi
}

# ------------------------------------------------------------------- run it

say "StrangeOS assembler -- oracle test against GNU as and GNU ld"
say ""
say "assembler:  $CC_DIR/asm.c"
say "chibicc:    $REPO/chibicc (built for the host)"
say "build dir:  $BUILD"
say ""

rule
say "negative tests: things that must be REFUSED"
rule
negative_case sse "unsupported instruction" '  .text
  movsd %xmm0, %xmm1'
negative_case x87 "unsupported instruction" '  .text
  fldt (%rax)'
negative_case unknown_directive "unknown directive" '  .text
  .frobnicate 3'
negative_case unknown_instruction "unknown instruction" '  .text
  frobnicate %rax, %rbx'
negative_case undefined_symbol "undefined symbol" '  .text
  jmp nowhere_at_all'
negative_case bad_operand "empty operand" '  .text
  mov %rax, '
# An immediate into memory with no size suffix: GNU as takes the 32-bit
# form and truncates, and so does this assembler.  An immediate that does not
# fit in 32 bits has nowhere to go and is refused.
negative_case big_imm "does not fit in 32 bits" '  .text
  mov $0x123456789, (%rax)'
negative_case bad_scale "scale must be" '  .text
  mov %rax, (%rbx,%rcx,3)'

rule
say "oracle tests: the bytes must match GNU as exactly"
rule

if [ $# -ge 1 ]; then
    for src in "$HERE"/cases/"$1".c; do
        [ -f "$src" ] || { say "no such case: $1"; exit 1; }
        run_case "$src"
    done
else
    for src in "$HERE"/cases/*.c; do
        run_case "$src"
    done
    for src in "$HERE"/hand/*.s; do
        run_hand_file "$src"
    done
fi

rule
say "summary"
rule
say "  passed: $pass"
say "  failed: $fail"
if [ "$fail" != 0 ]; then
    say "  failing:$failed_cases"
    say ""
    say "FAIL"
    exit 1
fi
say ""
say "PASS"
exit 0
