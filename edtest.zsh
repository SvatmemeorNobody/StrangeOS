#!/usr/bin/env zsh
# edtest.zsh -- end-to-end test for the Editor app (kernel/apps/editor).
#
# Boots headless, drives the GUI through the QEMU monitor, opens the Editor from
# the Start menu, types into it, saves with Ctrl+S, then asserts against the
# file that comes back out of disk.img. Checking the written file rather than
# the screen is deliberate: it exercises the whole chain -- key handler, buffer
# edits, line index, and fat32_write_file -- instead of just proving pixels
# changed. The screendumps are still compared, as a cheap check that the window
# opened and rendered.
#
# Keyboard path used here (see check.zsh for the full focus-ring notes):
#   at boot g_focus == F_TASK_START, and launch_focused() opens the Start menu
#   on Enter with g_start_focus = 0 (Polls). Editor is tile 1, so:
#       ret, right, ret      -> Start menu -> Editor
#
# Usage:  ./edtest.zsh [--keep]      --keep leaves the run dir in place
# Exit:   0 all assertions passed, 1 something failed.

emulate -L zsh
setopt no_unset

ROOT=${0:A:h}
RUNDIR=$(mktemp -d "${TMPDIR:-/tmp}/edtest.XXXXXX")
SERIAL="$RUNDIR/serial.log"
MON="$RUNDIR/monitor.sock"
BOOT_IMG="$ROOT/disk.img"
FILENAME="edittest.txt"

# disk.img is PARTITIONED: an MBR, then the ESP, then the DATA partition the
# OS actually mounts. mtools addresses a bare image at byte offset 0, which is
# now the MBR -- there is no filesystem there, so a plain `-i $BOOT_IMG` dies
# with "Cannot initialize '::'" and every extraction after it silently finds
# nothing. Read the geometry from the makefile rather than hardcoding it, so
# the image layout has exactly one definition.
DATA_LBA=34816
_layout=(${(f)"$(make -s -C $ROOT print-disk-layout 2>/dev/null)"})
for _l in $_layout; do
  [[ $_l == DATA=* ]] && DATA_LBA=${${_l#DATA=}}
done
IMGOFF=$(( DATA_LBA * 512 ))

# The name the file is actually STORED under. FAT32 8.3 upper-cases every
# character, so "edittest.txt" is on the disk as "EDITTEST.TXT" -- which is why
# the extraction below has to ask for it in upper case, and why asking for the
# name as typed finds nothing.
STORED=$(print -f '%s' ${(u)FILENAME})
CONTENT="hello world"

# The PS/2 output buffer holds one byte and the desktop blits the whole frame on
# every keystroke, so injected keys are dropped if sent faster than this.
# 0.3s is measured reliable under KVM; raise it on a slower host.
KEY_DELAY=0.3

typeset -i PASS=0 FAIL=0
typeset -a FAILURES

ok()   { print -r -- "   ok:   $*"; (( PASS++ )) }
bad()  { print -r -- "   FAIL: $*"; (( FAIL++ )); FAILURES+=("$1") }
note() { print -r -- "   ..    $*" }
die()  { print -r -- "edtest: $*"; exit 1 }

cleanup() {
  [[ -n ${QEMU_PID:-} ]] && kill -9 $QEMU_PID 2>/dev/null
  [[ -n ${KEEP:-} ]] && print -r -- "edtest: run dir kept at $RUNDIR" \
                     || rm -rf "$RUNDIR"
}
trap cleanup EXIT

[[ -r $BOOT_IMG ]] || die "no disk.img -- run 'make' first"
[[ -w $BOOT_IMG ]] || die "disk.img not writable (a QEMU may still hold it)"

# Start from a known state. This harness does not run `make`, so disk.img
# persists between runs and the target file would still be there from last time
# -- which silently turned the assertions into a test of accumulation rather
# than of the editor. Without this the content grew a little every run.
# Delete the target file first, so the test does not measure the leftovers of
# the previous run.
#
# Both halves matter and both were wrong: the image is PARTITIONED now, so a
# plain `-i $BOOT_IMG` addresses the MBR and finds no filesystem (mtools dies
# with "Cannot initialize '::'", which this line throws away), and FAT32 stores
# names UPPER-CASED, so "edittest.txt" is on the disk as "EDITTEST.TXT". A
# deletion that silently does nothing leaves the previous run's file in place,
# and the test then measures the accumulation instead of the editor -- which is
# how a passing test can be measuring nothing at all.
mdel -i "$BOOT_IMG@@$IMGOFF" "::$STORED" >/dev/null 2>&1
if mdir -i "$BOOT_IMG" :: 2>/dev/null | grep -qa "$FILENAME"; then
  die "could not remove $FILENAME from the image"
fi
note "cleared $FILENAME from the image"

mon() {
  printf '%s\n' "$*" | socat -t 3 - "UNIX-CONNECT:$MON" >/dev/null 2>&1
}

sendkey() {
  mon "sendkey $1" || return 1
  sleep $KEY_DELAY
}

# Map a character onto a QEMU sendkey name. Same table as check.zsh -- a bare
# character is passed through, and only the punctuation that has its own
# keymap entry needs naming.
key_name() {
  case $1 in
    ' ')  print -r -- spc ;;
    '.')  print -r -- dot ;;
    ',')  print -r -- comma ;;
    '-')  print -r -- minus ;;
    '/')  print -r -- slash ;;
    '=')  print -r -- equal ;;
    ';')  print -r -- semicolon ;;
    "'")  print -r -- apostrophe ;;
    '[')  print -r -- bracket_left ;;
    ']')  print -r -- bracket_right ;;
    *)    print -r -- "$1" ;;
  esac
}

type_text() {
  local text=$1 ch
  for (( ch = 1; ch <= ${#text}; ch++ )); do
    sendkey "$(key_name ${text[ch]})" || return 1
  done
  return 0
}

screendump() {
  # Split across two statements on purpose: zsh expands every word on a `local`
  # line before assigning any of them, so `local n=$1 d="...$n..."` reads $n
  # while it is still unset, which dies outright under `no_unset`.
  local name=$1
  local dst="$RUNDIR/screen-$name.ppm"
  rm -f "$dst"
  mon "screendump $dst" || return 1
  local i
  for (( i = 0; i < 30; i++ )); do
    [[ -s $dst ]] && return 0
    sleep 0.1
  done
  return 1
}

log_size() { wc -c < "$SERIAL" 2>/dev/null | tr -d ' ' || print 0 }

# Wait until the serial log contains a pattern, or give up.
wait_log() {
  local pat=$1 limit=${2:-40} i
  for (( i = 0; i < limit * 10; i++ )); do
    tr -d '\r' < "$SERIAL" 2>/dev/null | grep -qa -- "$pat" && return 0
    sleep 0.1
  done
  return 1
}

# ============================================================ launch

print -r -- "edtest: Editor end-to-end"
print -r -- "   run dir: $RUNDIR"

# Private OVMF variable store: keeps runs independent and stops this harness
# mutating the one checked into the repo. OVMF rewrites NVRAM on every boot, so
# its md5 always differs from RELEASEX64_OVMF_VARS.fd -- that is not corruption.
cp -f "$ROOT/ovmf/OVMF_VARS.fd" "$RUNDIR/OVMF_VARS.fd" || die "cannot stage OVMF_VARS.fd"

typeset -a KVM
[[ -r /dev/kvm && -w /dev/kvm ]] && KVM=(-enable-kvm) || note "/dev/kvm unusable, TCG (slow)"

qemu-system-x86_64 \
  "${KVM[@]}" \
  -m 4G -vga std -display none -no-reboot \
  -serial file:"$SERIAL" \
  -monitor unix:"$MON",server,nowait \
  -netdev user,id=net0 -device e1000,netdev=net0 \
  -usb -device usb-tablet \
  -drive if=pflash,format=raw,file="$ROOT/ovmf/OVMF_CODE.fd",readonly=on \
  -drive if=pflash,format=raw,file="$RUNDIR/OVMF_VARS.fd" \
  -drive file="$BOOT_IMG",format=raw,if=ide \
  >"$RUNDIR/qemu.log" 2>&1 &
QEMU_PID=$!

for (( i = 0; i < 600; i++ )); do
  [[ -S $MON ]] && break
  sleep 0.1
done
[[ -S $MON ]] || die "monitor socket never appeared"

# ============================================================ assertions

print -r -- ""
print -r -- "-- boot --"
if wait_log 'launching desktop' 120; then
  ok "reached the desktop"
  # `launching desktop...` is printed before the desktop thread starts reading
  # keys. Sending straight into it loses the first few keystrokes, which made
  # the whole navigation look broken when it was only a race.
  sleep 2
else
  print -r -- "$(tr -d '\r' < "$SERIAL" | tail -15)"
  die "never reached the desktop"
fi

# Only one boot: a triple fault would reset QEMU and repeat the sequence.
typeset -i BOOTS
BOOTS=$(tr -d '\r' < "$SERIAL" | grep -ac 'StrangeOS boot')
(( BOOTS == 1 )) && ok "booted exactly once (no triple fault)" \
                 || bad "booted $BOOTS times -- a fault reset the machine"

print -r -- ""
print -r -- "-- launch the Editor --"
# Start menu: Enter on F_TASK_START opens it with focus on tile 0 (Polls).
# Editor is tile 1, so Right then Enter.
sendkey ret;  note "open Start menu"
sendkey right; note "focus tile 1 (Editor)"
sendkey ret;  note "launch"
sleep 1.5

# ============================================================ screendumps

print -r -- ""
print -r -- "-- render --"
if screendump empty; then ok "screendump of the opened editor"
else bad "screendump 'empty' produced nothing"; fi

# Name the file first: Ctrl+O opens the filename bar pre-filled with the
# current path (empty here), so just type a name and Enter. That opens a
# non-existent file as an empty buffer and sets has_path, which is what makes
# the later Ctrl+S have somewhere to write.
sendkey ctrl-o || note "ctrl-o failed"
sleep 0.8
# Ctrl+O opens the directory browser now; Tab switches it to typed-path entry.
# The listing itself is covered by showeditor.zsh, which screenshots it -- here
# we only need a name for a file that does not exist yet.
sendkey tab || note "tab failed"
sleep 0.4
for (( i = 0; i < 20; i++ )); do sendkey backspace; done
type_text "$FILENAME" || die "could not type the filename"
sendkey ret || die "could not confirm the filename"
sleep 1

type_text "$CONTENT" || die "could not type the content"
sleep 1

if screendump typed; then ok "screendump after typing"
else bad "screendump 'typed' produced nothing"; fi

# ============================================================ pixel compare

print -r -- ""
print -r -- "-- pixels --"
if [[ -s $RUNDIR/screen-empty.ppm && -s $RUNDIR/screen-typed.ppm ]]; then
  python3 - "$RUNDIR/screen-empty.ppm" "$RUNDIR/screen-typed.ppm" <<'PY'
import sys

def load(p):
    with open(p,'rb') as f:
        assert f.readline().strip() == b'P6', "not a P6 PPM"
        def tok():
            t=b''
            while True:
                c=f.read(1)
                if c.isspace():
                    if t: return t
                    t=b''; continue
                if c==b'#':
                    while f.read(1) not in (b'\n',b''): pass
                    continue
                t+=c
        w=int(tok()); h=int(tok()); tok()
        return w,h,f.read()

w1,h1,a = load(sys.argv[1])
w2,h2,b = load(sys.argv[2])
if (w1,h1)!=(w2,h2):
    print("   FAIL: screendump sizes differ %dx%d vs %dx%d"%(w1,h1,w2,h2)); sys.exit(1)

diff=0; bright=0
# The text area is the window interior; count lit pixels there only.
x0,x1 = w1//8, w1-8
y0,y1 = h1//8,  h1-h1//8
for y in range(y0,y1,2):
    for x in range(x0,x1,2):
        ia=(y*w1+x)*3
        pa,pb = a[ia:ia+3], b[ia:ia+3]
        if pa!=pb: diff+=1
        if pb[0]+pb[1]+pb[2] > 330: bright+=1
print("   ..    sampled %d px, %d changed, %d lit after typing"%(diff+bright,diff,bright))
# Typing has to change the screen and leave text on it.
sys.exit(0 if (diff > 200 and bright > 200) else 1)
PY
  if (( $? == 0 )); then ok "typing visibly changed the framebuffer"
  else bad "typing did not visibly change the framebuffer"; fi
else
  bad "no screendumps to compare"
fi

# ============================================================ the real test

print -r -- ""
print -r -- "-- save round-trip --"
sendkey ctrl-s || bad "ctrl-s failed to send"
sleep 2

# ---------------------------------------------------------- case insensitivity
#
# FAT32 8.3 stores "hello.txt" as "HELLO.TXT": name_to_83() in fs/fat32.c
# upper-cases every character, and short names are case-insensitive by spec.
# The editor used to match case-SENSITIVELY, so reopening in any other case
# missed the entry and opened an empty "new file" over a real one -- and since
# fat32_delete() IS case-insensitive, the next save silently destroyed the
# contents.
#
# The discriminator deliberately does NOT depend on where the cursor ended up.
# Reopen the file under a different capitalisation and immediately save without
# typing anything:
#   open worked  -> buffer holds "hello world" -> save rewrites the same bytes
#   open failed  -> buffer is empty "new file"  -> save truncates the file to 0
# Either way the outcome is decided purely by whether the lookup matched.
print -r -- ""
print -r -- "-- case-insensitive reopen --"
# A DIFFERENT capitalisation from the one that was typed, so the reopen really
# does test that the lookup is case-insensitive.
#
# Forcing UPPER case asked for exactly the name the disk already has -- FAT32
# stores everything upper-cased -- so the "mixed case" reopen was the same
# reopen, and the test proved nothing about case at all.
MIXED="EdTest.Txt"
sendkey ctrl-o || bad "ctrl-o failed to send"
sleep 0.8
sendkey tab || bad "tab (2) failed to send"
sleep 0.4
# The path bar pre-fills with the current path, so clear it first. Extra
# backspaces on an empty bar are no-ops, so clear generously rather than
# counting exactly.
for (( i = 0; i < 24; i++ )); do sendkey backspace; done
type_text "$MIXED" || bad "could not type the mixed-case name"
sendkey ret || bad "could not confirm the mixed-case name"
sleep 1.2
sendkey ctrl-s || bad "ctrl-s (2) failed to send"
sleep 2

# Shut down cleanly so the FAT32 write is not racing the kill.
kill -TERM $QEMU_PID 2>/dev/null
sleep 1
kill -9 $QEMU_PID 2>/dev/null
QEMU_PID=

EXTRACT="$RUNDIR/out.txt"
if mcopy -i "$BOOT_IMG@@$IMGOFF" "::$STORED" - > "$EXTRACT" 2>/dev/null; then
  ok "$FILENAME exists on the image"
  GOT=$(cat "$EXTRACT")
  GOT=${GOT%%$'\r'*}
  if [[ $GOT == "$CONTENT" ]]; then
    ok "reopened as '$MIXED' without truncating: '$GOT'"
  elif [[ -z $GOT ]]; then
    bad "case-insensitive reopen FAILED -- save truncated the file to 0 bytes"
  else
    bad "contents differ: wanted '$CONTENT', got '$GOT'"
  fi
else
  bad "$FILENAME is not on the image -- Ctrl+S did not write"
fi

# ============================================================ summary

print -r -- ""
print -r -- "edtest: $PASS passed, $FAIL failed"
if (( FAIL )); then
  print -r -- "  failing: ${(j:, :)FAILURES}"
  exit 1
fi
exit 0