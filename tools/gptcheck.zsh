#!/bin/zsh
# tools/gptcheck.zsh -- build a GPT-partitioned disk and boot it headless.
#
# `part.c` and `fat32.c` both carry GPT paths (protective 0xEE -> "EFI PART"
# header at LBA 1, ESP by GUID, UTF-16LE labels) and neither has ever run: the
# makefile only ever writes an MBR. This builds the SAME two-partition layout as
# disk.img -- ESP at LBA 2048, data at LBA 86016 -- but with a GPT label, boots
# it, and asserts on the COM1 log.
#
# sfdisk runs LAST on purpose: mkfs.fat --offset zeroes LBA 0, which is where
# the protective MBR (and its 0x55AA signature) lives. Filesystems first, table
# second, exactly like the makefile.
#
# No pkill anywhere: QEMU is started in the background, its PID is stored, and
# only that PID is killed. AGENTS.md section 3's self-matching pkill trap is the
# reason this script exists in this shape.

set -e

cd "$(dirname "$0")/.."

ESP_LBA=2048
ESP_SIZE=81920
DATA_LBA=86016
DATA_SIZE=168448
IMG=disk-gpt.img
LOG=${GPTLOG:-$HOME/agents/strangeos/gpt.log}

make -s StrangeOS.efi

print -- "=== building $IMG (GPT) ==="
rm -f "$IMG" "$LOG"
dd if=/dev/zero of="$IMG" bs=1M count=128 status=none
mkfs.fat -F 32 -n ESP     --offset $ESP_LBA  "$IMG" >/dev/null
mkfs.fat -F 32 -n STRANGE --offset $DATA_LBA "$IMG" >/dev/null
printf 'label: gpt\nstart=%s, size=%s, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="ESP"\nstart=%s, size=%s, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7, name="STRANGE"\n' \
    $ESP_LBA $ESP_SIZE $DATA_LBA $DATA_SIZE \
    | sfdisk --no-reread --no-tell-kernel "$IMG" >/dev/null

E="$IMG@@$((ESP_LBA * 512))"
D="$IMG@@$((DATA_LBA * 512))"
mmd  -i "$E" ::/EFI ::/EFI/BOOT
mcopy -i "$E" StrangeOS.efi ::/EFI/BOOT/BOOTX64.EFI
mmd  -i "$D" ::/MYSTI ::/THEMES 2>/dev/null || true
mcopy -i "$D" userland/mysti_welcome.html ::/MYSTI/WELCOME.HTML
mcopy -i "$D" themes/strangeos.sth        ::/THEMES/STRANGEOS.STH
sfdisk -l "$IMG" | sed -n '1,12p'

print -- "=== booting (headless) ==="
qemu-system-x86_64 -enable-kvm -m 4G -display none -serial file:"$LOG" \
    -netdev user,id=net0 -device e1000,netdev=net0 \
    -drive if=pflash,format=raw,file=ovmf/OVMF_CODE.fd,readonly=on \
    -drive if=pflash,format=raw,file=ovmf/OVMF_VARS.fd \
    -drive file="$IMG",format=raw,if=ide >/dev/null 2>&1 &
QPID=$!

done_ok=0
for i in {1..90}; do
    sleep 0.5
    [[ -f "$LOG" ]] || continue
    text=$(<"$LOG")
    if [[ "$text" == *"launching desktop..."* ]]; then done_ok=1; break; fi
    [[ "$text" == *'PANIC'* || "$text" == *'GOP fail'* ]] && break
done
kill -9 $QPID 2>/dev/null || true
wait $QPID 2>/dev/null || true

if [[ ! -f "$LOG" ]]; then
    print -- "FAIL: no serial log was produced (QEMU never started?)"
    exit 1
fi

print -- "--- partition block ---"
tr -d '\r' < "$LOG" | grep -a '^part:' || true
print -- "--- mount ---"
tr -d '\r' < "$LOG" | grep -a '^fat32:' | head -3 || true

fail=0
ck() {
    if tr -d '\r' < "$LOG" | grep -aq "$1"; then
        print "  ok   $2"
    else
        print "  FAIL $2   (wanted: $1)"
        fail=1
    fi
}
nx() {
    if tr -d '\r' < "$LOG" | grep -aq "$1"; then
        print "  FAIL $2   (forbidden: $1)"
        fail=1
    else
        print "  ok   $2"
    fi
}

ck 'scheme=gpt'                      "GPT recognised"
ck 'part: \[01\].*esp.*fat32.*"ESP"' "P1 = ESP, by GPT GUID, label ESP"
ck 'part: \[02\].*type=0c.*"STRANGE"' "P2 = basic data, label STRANGE"
ck 'fat32: gpt partition'            "fat32_locate used the GPT path"
ck 'root entries='                   "root listed"
ck 'launching desktop...'            "desktop"
nx 'GOP fail|PANIC|panic|REJECT'     "no fault"

if (( fail )); then
    print -- "GPTCHECK: FAIL"
    exit 1
fi
print -- "GPTCHECK: PASS"
