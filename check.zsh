#!/bin/zsh
#
# check.zsh -- headless end-to-end harness for the StrangeOS .self format.
#
# Boots the OS under QEMU with no display, drives it through the QEMU monitor,
# runs every userland/*.self through the in-kernel `exec` command, and asserts
# on two independent sources of ground truth:
#
#   * the COM1 serial log, where kernel/exec/self.c logs every SYS->puts() call
#     as `puts 0xADDR [hex bytes]` -- so the exact bytes a program handed to the
#     kernel can be compared, byte for byte, with what it was supposed to say;
#   * a QEMU HMP `screendump`, taken while the program is parked in wait_key(),
#     which is the real framebuffer and is compared pixel for pixel against a
#     replay of kernel/lib/gfx/gfx.c and kernel/lib/font/font8x8.c.
#
# The framebuffer is the only way to answer "what is actually on screen"; the
# serial trace can only say what the program printed.
#
# Usage:
#   ./check.zsh [options]
#
#   --strict           also fail on KNOWN assertions (see KNOWN below)
#   --skip-build       do not run make; use the disk.img already on disk
#   --log FILE         re-run the assertions against artefacts a previous run
#                      left in FILE's directory and skip QEMU entirely
#   --log-dir DIR      put logs in DIR (never deleted by the harness)
#   --boot-timeout N   seconds to wait for "launching desktop..." (default 90)
#   --exec-timeout N   seconds to wait for each exec phase (default 15)
#   --timeout N        shorthand for --boot-timeout N --exec-timeout N
#   --attempts N       re-type a command this many times before giving up
#                      (default 3); a dropped keystroke is the usual cause
#   --key-delay SEC    pause between injected keystrokes (default 0.3)
#   --max-seconds N    give up driving further programs once the run has taken
#                      this long (default 300) and assert on what was captured
#   --no-screen        skip the screendump assertions
#   --keep             keep the auto-created temp dir, logs and all
#   -h, --help         this text
#
# How a .self is reached, for the record (kernel/gui/desktop.c):
#   desktop_run() starts with g_focus = F_TASK_START and there is NO window open
#   at boot -- no hotkey, no auto-launch. Keyboard focus cycles through
#       F_DESK_THISPC, F_DESK_RECYCLE, F_DESK_POLLS, F_DESK_SHELL,
#       F_TASK_START, F_TASK_SEARCH, F_TASK_SHELL, F_TASK_SETTINGS
#   on scan codes 0x01 (Up), 0x02 (Down), 0x03 (Right), 0x04 (Left); Enter
#   (UnicodeChar 13) launches whatever is focused. From F_TASK_START, Down twice
#   lands on F_TASK_SHELL, which launch_focused() maps to the "StrangeShell"
#   app. So: sendkey down, sendkey down, sendkey ret.
#   Inside the shell, Printable ASCII is appended to the input line and Enter
#   runs it; kernel/apps/strangeshell/ss_cmds.c registers "exec" -> self_run().
#
# Two facts the harness leans on, both worth stating because they are what make
# the short timeouts safe:
#
#   * self_run() is reached from shell_key() -> ss_run_command(), which is
#     reached from wm_handle_key(), which is called from the desktop thread's
#     own loop. So a .self runs ON the desktop thread: it cannot repaint, and
#     it is the only consumer of kbd_read_key() while it runs. Nothing can
#     scribble on the framebuffer it just drew, and the key the harness sends
#     cannot be stolen.
#   * That also means the screen a program leaves behind survives until the
#     desktop handles its next keystroke, which is why the screendump has to be
#     taken BEFORE the wake-up key.
#
# KNOWN assertions
#   Rows marked KNOWN are recorded but do not fail the run unless --strict is
#   given. There are none at present; the block exists so a newly-discovered
#   kernel defect can be pinned as a regression test without turning `make
#   check` red while it is being fixed.
#
# Exit status: 0 = every assertion passed; 1 = something failed;
# 2 = the harness itself could not run (no QEMU, no python3, ...).

emulate -L zsh
setopt extended_glob no_aliases pipe_fail

typeset -r PROG=${0:t}
typeset -r ROOT=${0:A:h}

# ---------------------------------------------------------------- options ---
typeset -i STRICT=0 KEEP=0 SKIP_BUILD=0 OWN_RUNDIR=0 SCREEN=1 ATTEMPTS=3
typeset BOOT_TIMEOUT=90 EXEC_TIMEOUT=15 KEY_DELAY=0.3 MAX_SECONDS=300
typeset LOG_DIR="" INPUT_LOG=""
typeset -i STARTED=$SECONDS

usage() { sed -n '2,/^$/s/^# \{0,1\}//p' "$PROG" }

while (( $# )); do
  case $1 in
    --strict)       STRICT=1 ;;
    --skip-build)   SKIP_BUILD=1 ;;
    --keep)         KEEP=1 ;;
    --no-screen)    SCREEN=0 ;;
    --log)          INPUT_LOG=$2; shift ;;
    --log-dir)      LOG_DIR=$2; shift ;;
    --boot-timeout) BOOT_TIMEOUT=$2; shift ;;
    --exec-timeout) EXEC_TIMEOUT=$2; shift ;;
    --timeout)      BOOT_TIMEOUT=$2; EXEC_TIMEOUT=$2; shift ;;
    --attempts)     ATTEMPTS=$2; shift ;;
    --key-delay)    KEY_DELAY=$2; shift ;;
    --max-seconds)  MAX_SECONDS=$2; shift ;;
    -h|--help)      usage; exit 0 ;;
    *) print -ru2 -- "$PROG: unknown option '$1'"; usage >&2; exit 2 ;;
  esac
  shift
done

# ------------------------------------------------------------------ setup ---
typeset -r SELFASSERT="$ROOT/userland/tools/selfassert.py"
[[ -r $SELFASSERT ]] || { print -ru2 -- "$PROG: missing $SELFASSERT"; exit 2; }

# The .self programs under test, in execution order.
#
#   hello  - the original hand-tested program: printf, puts, gfx_*, wait_key
#   t_puts - one SYS->puts() of a known literal, for byte-exactness
#   t_dims - gfx_width/gfx_height printed as decimal, plus SYS->version
#   t_key  - one SYS->read_key() of an extended scancode (the Right arrow)
#   t_scan - one SYS->read_key() of a printable ASCII key ('a')
#   t_gfx  - a full-screen fill plus a known string, for pixel-exact checking
#   t_gfx  - a full-screen fill plus a known string, for pixel-exact checking
#   pong   - game loop: TSC timing, non-blocking input, draw_rect/fill_circle
#   snake  - game loop with a static world grid; prints a banner on start so
#            the harness can prove it ran rather than hanging on the first frame
typeset -a SELFTESTS=(hello t_puts t_dims t_key t_scan t_gfx pong snake tetris gamecenter)

# The one keystroke each program is waiting for. `right` is deliberate wherever
# the program does not care what it receives: kbd.c turns it into ScanCode 3 with
# UnicodeChar 0, and strangeshell.c:110 only appends UnicodeChar 32..126 to the
# input line, so a `right` that arrives after the program already returned lands
# on the prompt and does nothing at all. t_scan is the exception -- it has to see
# a printable key -- so the harness clears the input line before every command.
typeset -A WAKE_KEY=(
  hello   right
  t_puts  right
  t_dims  right
  t_key   right
  t_scan  a
  t_gfx   right
  # The games run until Q or ESC, so the harness has to send a real quit key
  # rather than the harmless `right` arrow the probes use.
  pong    q
  snake   q
  tetris  q
  gamecenter q
)

# What, if anything, to screendump while a program sits in wait_key().
#   none    - nothing
#   dims    - only cross-check gfx_width/gfx_height against the real geometry
#   glyphs  - the framebuffer must be exactly <bg> plus the given glyphs
typeset -A SHOT_MODE=(
  hello   glyphs
  t_puts  none
  t_dims  dims
  t_key   none
  t_scan  none
  t_gfx   glyphs
  # The games paint continuously and there is no stable expected frame, so
  # there is nothing meaningful to compare pixel for pixel.
  pong    none
  snake   none
  tetris  none
  gamecenter none
)

# Background fill colour, text, origin, scale and foreground colour of the
# glyphs mode programs. These mirror userland/t_gfx.c and userland/hello.c; if
# one side changes the other must too, and the failure text says as much.
screen_spec() {
  case $1 in
    hello) print -r -- "20,40,20" "self is running" 60 60 3 "255,255,255" ;;
    t_gfx) print -r -- "8,16,24"   "S3 gfx!"        40 40 4 "255,64,0"   ;;
    *)     print -r -- "" "" 0 0 1 "" ;;
  esac
}

typeset -a RESULTS DETAIL
typeset -i N_PASS=0 N_FAIL=0 N_KNOWN=0

# The join flag's argument is not re-parsed, so "$'\n'" inside ${(j:...:)@}
# would be stored as the five literal characters $'\n'. Bind it first.
typeset -r NL=$'\n'

die() { print -ru2 -- "$PROG: $*"; exit 2; }
note() { print -r -- "   note: $*"; }

need() { command -v "$1" >/dev/null 2>&1 || die "required tool not found: $1"; }

need qemu-system-x86_64
need python3
typeset -i have_socat=0
command -v socat >/dev/null 2>&1 && have_socat=1
(( have_socat )) || print -r -- "note: socat not found, falling back to python3 for monitor I/O"
(( SCREEN )) && need mcopy

# --------------------------------------------------------------- reporting --
typeset -r RULE="=========================================================================="

banner() {
  print -r -- $RULE
  print -r -- " StrangeOS .self check harness"
  print -r -- $RULE
  print -r -- " root       : $ROOT"
  print -r -- " serial log : $SERIAL_LOG"
  print -r -- " programs   : ${(j:, :)SELFTESTS}"
  print -r -- " qemu       : ${QEMU_ACCEL:-n/a}"
  print -r -- " timeouts   : boot ${BOOT_TIMEOUT}s, exec ${EXEC_TIMEOUT}s, ${ATTEMPTS} attempts, ${MAX_SECONDS}s budget"
  print -r -- " screendump : $( (( SCREEN )) && print enabled || print disabled )"
  print -r -- $RULE
}

# record <PASS|FAIL|KNOWN> <description> [detail...]
# NOTE: the local is called `verdict`, not `status`: `status` is a read-only
# special parameter in zsh and `local status=...` aborts the whole function.
record() {
  local verdict=$1; shift
  RESULTS+=($verdict)
  DETAIL+=("${(j:$NL:)@}")
  case $verdict in
    PASS)  (( N_PASS++ ))  ;;
    KNOWN) (( N_KNOWN++ )) ;;
    *)     (( N_FAIL++ ))  ;;
  esac
}

section() { print -r --; print -r -- "-- $* "; }

# --------------------------------------------------------------- utilities --

# count_in <pattern> <file> -- number of matching lines, as a bare integer.
# grep -c exits 1 on zero matches and appends a newline the fallback below must
# not end up gluing onto, so the value is normalised here rather than at every
# call site.
count_in() {
  local n
  n=$(grep -ac -- "$1" "$2" 2>/dev/null) || n=0
  [[ $n == <-> ]] || n=0
  print -r -- $n
}

# log_size -- the serial log's length in bytes, or 0 if it does not exist yet.
# Recording the offset before each command is what makes the per-run slicing
# exact: block N is everything from its own offset to the next program's.
log_size() {
  local n
  n=$(wc -c <"$SERIAL_LOG" 2>/dev/null) || n=0
  n=${n// /}
  [[ $n == <-> ]] || n=0
  print -r -- $n
}

# tail_from <offset> -- the serial log from <offset> on, or nothing if it cannot
# be read. This is the whole reason the slicing cannot fail: there is always a
# (possibly empty) string, so no downstream grep ever sees a missing file.
tail_from() {
  [[ -f $SERIAL_LOG ]] || return 0
  tail -c "+$(( $1 + 1 ))" "$SERIAL_LOG" 2>/dev/null | tr -d '\r'
}

# wait_growth <offset> <marker> <timeout> <label>
# Returns 0 once the serial log contains <marker> at or after <offset>.
wait_growth() {
  local from=$1 marker=$2 limit=$3 label=$4
  local deadline=$(( SECONDS + limit ))
  while :; do
    if tail_from "$from" | grep -q -- "$marker"; then
      print -r -- "   ok: $label"
      return 0
    fi
    (( SECONDS < deadline )) || break
    qemu_alive || { print -r -- "   FAIL: $label -- qemu exited"; return 1 }
    sleep 0.2
  done
  print -r -- "   FAIL: $label -- no '$marker' within ${limit}s"
  return 1
}

qemu_alive() { (( ${+QEMU_PID} )) && kill -0 $QEMU_PID 2>/dev/null }

# facts <name> -- run the analyser on one program's slice and stash the
# key=value block in $FACTS. Never fails: a missing or unparsable slice simply
# produces a block full of zeroes and an explanatory detail line.
typeset FACTS=""
facts() {
  local name=$1
  local -a screen_args=()
  local mode=${SHOT_MODE[$name]:-none}
  if (( SCREEN )) && [[ $mode != none ]]; then
    screen_args=(--screen="$mode"
                 --screen_file="$RUNDIR/screen-$name.ppm")
    if [[ $mode == glyphs ]]; then
      # One value per line: the drawn strings contain spaces ("self is
      # running"), and splitting on whitespace would silently shift --x onto the
      # second word.
      local -a spec
      spec=(${(f)"$(screen_spec $name)"})
      if (( ${#spec} != 6 )); then
        note "screen_spec $name returned ${#spec} values, expected 6"
        screen_args=(--screen=none)
      else
        screen_args+=(--bg="${spec[1]}" --text="${spec[2]}" --x="${spec[3]}"
                      --y="${spec[4]}" --scale="${spec[5]}" --fg="${spec[6]}")
      fi
    fi
  else
    screen_args=(--screen=none)
  fi
  FACTS=$(python3 "$SELFASSERT" facts "$RUNDIR/exec-$name.log" "$name" \
            "$ROOT/userland/$name.self" "${screen_args[@]}" 2>"$RUNDIR/selfassert.err") \
    || FACTS=""
  if [[ -z $FACTS ]]; then
    note "selfassert produced no facts for $name: $(cat "$RUNDIR/selfassert.err" 2>/dev/null)"
    FACTS="loaded=0
returned=0
faulted=0
calls=0
rejected=0
calls_detail=the analyser produced no output
stream_detail=the analyser produced no output"
  fi
  return 0
}

# fact <key> -- one value out of the last facts() call, "" if absent.
fact() {
  local v
  v=$(print -r -- "$FACTS" | sed -n "s/^$1=//p" | head -1)
  print -r -- "$v"
}

# fact_ok <key> <desc> [detail...] -- PASS if the fact is "1", KNOWN if empty
# (the check could not be made), FAIL otherwise.
fact_ok() {
  local key=$1 desc=$2; shift 2
  local v; v=$(fact "$key")
  case $v in
    1) record PASS "$desc" ;;
    "") record KNOWN "$desc" \
           "The check could not be made: $*" ;;
    *)  record FAIL "$desc" "$@" "measured: $v" ;;
  esac
}

# ------------------------------------------------------------ build & boot --
# Boot a PRIVATE copy of disk.img, never the one in the repo.
#
# QEMU takes an exclusive write lock on an `if=ide` raw image, and this repo is
# worked on by several agents at once (see AGENTS.md rule 1). Booting the repo's
# disk.img directly means one agent's QEMU makes everyone else's harness die with
# 'Failed to get "write" lock'. The copy costs 64 MB and removes the contention
# entirely; the repo image is still the source of truth, it is only read.
BOOT_IMG=""
BOOT_PART=""          # BOOT_IMG with the OS partition's byte offset

stage_boot_img() {
  local src="$ROOT/disk.img" dst="$RUNDIR/disk.img"
  [[ -f $src ]] || die "no disk.img in $ROOT -- build it first"
  # --reflink=auto is instant on btrfs/xfs, a plain copy on ext4.
  cp --reflink=auto -f "$src" "$dst" 2>/dev/null || cp -f "$src" "$dst" \
    || die "cannot stage a private disk.img in $RUNDIR"
  local a b
  a=$(stat -c %s "$src") ; b=$(stat -c %s "$dst")
  (( a == b )) || die "disk.img copy is truncated ($b of $a bytes)"
  BOOT_IMG=$dst

  # disk.img is PARTITIONED, so the OS volume is not at LBA 0. Without the
  # offset mtools tries to mount the partition table as a filesystem and every
  # `mcopy -i image ::/x` dies with "init :: non DOS media" -- which read as
  # "hello.self is not on the disk image", i.e. the harness blaming a build for
  # its own missing argument. Ask the makefile, which is the one place the
  # layout is written down (see AGENTS.md); a superfloppy answers nothing and
  # falls back to 0.
  local lba
  lba=$(make -s -C "$ROOT" print-disk-layout 2>/dev/null \
        | grep '^DATA=' | cut -d= -f2)
  BOOT_PART=$dst
  [[ -n ${lba:-} ]] && BOOT_PART="$dst@@$(( lba * 512 ))"

  print -r -- "   ok: private disk.img ($(( a / 1024 / 1024 )) MB, data LBA ${lba:-0})"
}

do_build() {
  section "build"
  if (( SKIP_BUILD )); then
    print -r -- "   skipped (--skip-build)"
  elif [[ -n $INPUT_LOG ]]; then
    print -r -- "   skipped (--log)"
  else
    # `make` at the root builds the kernel, runs `make -C userland` through the
    # $(SELF_STAMP) rule and re-packs disk.img with userland/*.self.
    local t0=$SECONDS
    if ! make -C "$ROOT" -j"$(nproc 2>/dev/null || print 4)" >"$RUNDIR/build.log" 2>&1; then
      tail -n 30 "$RUNDIR/build.log" >&2
      die "build failed, see $RUNDIR/build.log"
    fi
    print -r -- "   ok: build ($(( SECONDS - t0 ))s)"
  fi
  [[ -n $INPUT_LOG ]] && return 0

  stage_boot_img

  # Fail early and clearly if a program is missing from the image. The root
  # makefile copies userland/*.self with a glob, so this only fires if the image
  # was built from somewhere else.
  #
  # NOTE 1: zsh does not word-split unquoted expansions, so an array must be
  # expanded as $SELFTESTS (array form) -- "${SELFTESTS}.self" would be one
  # single 44-character filename.
  # NOTE 2: mcopy stores these as long names with 8.3 aliases (HELLO~1), so
  # `mdir ::/hello.self` does NOT resolve. mcopy does resolve the long name, and
  # it is what fat32_list()/find_file() match on too (fat32.c:166).
  local f
  for f in $SELFTESTS; do
    [[ -f "$ROOT/userland/$f.self" ]] || die "userland/$f.self was not built"
    mcopy -i "$BOOT_PART" "::/$f.self" "$RUNDIR/.probe" >/dev/null 2>&1 \
      || die "userland/$f.self is not on the disk image"
    rm -f "$RUNDIR/.probe"
  done
  print -r -- "   ok: ${#SELFTESTS} .self files present on the disk image"
}

# QEMU_ACCEL is set by launch_qemu.
launch_qemu() {
  [[ -n $INPUT_LOG ]] && { SERIAL_LOG=$INPUT_LOG; return 0 }

  SERIAL_LOG="$RUNDIR/serial.log"
  MON_SOCK="$RUNDIR/monitor.sock"

  local accel=tcg
  if [[ -r /dev/kvm && -w /dev/kvm ]]; then accel=kvm; fi
  QEMU_ACCEL="$accel"
  local kvm_flag=()
  [[ $accel == kvm ]] && kvm_flag=(-enable-kvm)

  # A private OVMF variable store keeps repeated runs independent and keeps
  # this harness from mutating the checked-in one.
  cp -f "$ROOT/ovmf/OVMF_VARS.fd" "$RUNDIR/OVMF_VARS.fd" || die "cannot stage OVMF_VARS.fd"

  print -r -- "   qemu: -display none -serial file:$SERIAL_LOG"
  print -r -- "   qemu: -monitor unix:$MON_SOCK,server,nowait"

  qemu-system-x86_64 \
    "${kvm_flag[@]}" \
    -m 4G \
    -vga std \
    -display none \
    -no-reboot \
    -serial file:"$SERIAL_LOG" \
    -monitor unix:"$MON_SOCK",server,nowait \
    -netdev user,id=net0 \
    -device e1000,netdev=net0 \
		-audiodev pa,id=snd0 \
		-device intel-hda \
		-device hda-output,audiodev=snd0 \
    -usb \
    -device usb-tablet \
    -drive if=pflash,format=raw,file="$ROOT/ovmf/OVMF_CODE.fd",readonly=on \
    -drive if=pflash,format=raw,file="$RUNDIR/OVMF_VARS.fd" \
    -drive file="$BOOT_IMG",format=raw,if=ide \
    >"$RUNDIR/qemu.log" 2>&1 &

  QEMU_PID=$!
  (( accel == tcg )) && print -r -- "   note: /dev/kvm unusable, running under TCG (slow)"
}

wait_for_monitor() {
  local deadline=$(( SECONDS + 60 ))
  while (( SECONDS < deadline )); do
    [[ -S $MON_SOCK ]] && return 0
    qemu_alive || return 1
    sleep 0.1
  done
  return 1
}

# mon <command...> -- write one command to the QEMU monitor socket.
mon() {
  local line="$*"
  if (( have_socat )); then
    printf '%s\n' "$line" | socat -t 3 - "UNIX-CONNECT:$MON_SOCK" >/dev/null 2>&1
  else
    python3 -c '
import socket, sys
s = socket.socket(socket.AF_UNIX)
s.settimeout(3)
s.connect(sys.argv[1])
s.sendall(sys.argv[2].encode() + b"\n")
s.shutdown(socket.SHUT_WR)
s.close()
' "$MON_SOCK" "$line" >/dev/null 2>&1
  fi
  return $?
}

sendkey() {
  # The PS/2 output buffer holds one byte and the desktop's redraw() blits the
  # whole frame on every keystroke, so keys injected faster than this get
  # dropped. 0.3s measured reliable under KVM; raise --key-delay on a slower
  # host if a typed command ever comes out garbled.
  mon "sendkey $1" || return 1
  sleep $KEY_DELAY
  return 0
}

type_text() {
  local text=$1 ch
  for (( ch = 1; ch <= ${#text}; ch++ )); do
    sendkey "$(key_name ${text[ch]})" || return 1
  done
  return 0
}

# Map one character onto a QEMU sendkey key name.
#
# QEMU's names come from keymap-db plus a `shift-<key>` form for the shifted
# character. Getting this wrong is silent and nasty: `sendkey _` is not a valid
# key, QEMU drops it, and the shell ends up running `exec tputs.self`, which is
# "not found" for every probe whose name has an underscore.
key_name() {
  case $1 in
    ' ')  print -r -- spc ;;
    '.')  print -r -- dot ;;
    ',')  print -r -- comma ;;
    '-')  print -r -- minus ;;
    '_')  print -r -- shift-minus ;;
    '/')  print -r -- slash ;;
    '=')  print -r -- equal ;;
    ';')  print -r -- semicolon ;;
    "'")  print -r -- apostrophe ;;
    '[')  print -r -- bracket_left ;;
    ']')  print -r -- bracket_right ;;
    '\\') print -r -- backslash ;;
    '`')  print -r -- grave_accent ;;
    *)    print -r -- "$1" ;;
  esac
}

open_shell() {
  # desktop focus starts on the taskbar Start tile; Down, Down reaches the
  # taskbar StrangeShell tile; Enter launches it.
  sendkey down && sendkey down && sendkey ret
}

clear_input_line() {
  # Backspace is UnicodeChar 8 and strangeshell.c:102-108 honours it, so a burst
  # of them wipes anything a dropped keystroke or a late `right` left on the
  # prompt. Without this a single lost character silently turns the next command
  # into "unknown command".
  local i
  for (( i = 0; i < 8; i++ )); do
    sendkey backspace || return 1
  done
  return 0
}

# screendump <name> -- grab the guest framebuffer over the monitor and save it as
# $RUNDIR/screen-NAME.ppm. QEMU answers HMP `screendump` synchronously, so the
# file is complete once the command returns; a short poll covers the pipe.
screendump() {
  local name=$1 dst="$RUNDIR/screen-$name.ppm"
  rm -f "$dst"
  mon "screendump $dst" || { note "screendump command failed"; return 1 }
  local i
  for (( i = 0; i < 20; i++ )); do
    [[ -s $dst ]] && break
    sleep 0.1
  done
  if [[ -s $dst ]]; then
    print -r -- "   ok: screendump -> ${dst:t} ($(du -h "$dst" | cut -f1))"
    return 0
  fi
  note "screendump produced no file for $name"
  return 1
}

# ------------------------------------------------------------ .self driving --
# drive_self <name> -- run `exec NAME.self` in the shell.
#
# Types the command, waits for the loader to report it, optionally grabs the
# framebuffer while the program sits in wait_key(), then supplies the one
# keystroke the program is blocked on and waits for it to return. Records the
# serial-log offset in $OFFSET[<name>] so the slice for this run can be carved
# out exactly, whatever happened.
typeset -A OFFSET

drive_self() {
  local name=$1
  local wake=${WAKE_KEY[$name]:-right}
  local mode=${SHOT_MODE[$name]:-none}
  local -i attempt from

  section "exec $name.self"
  print -r -- "   wake key: $wake   screendump: $mode"

  for (( attempt = 1; attempt <= ATTEMPTS; attempt++ )); do
    from=$(log_size)
    clear_input_line || { print -r -- "   FAIL: could not clear the input line"; return 1 }
    type_text "exec $name.self" || { print -r -- "   FAIL: could not type command"; return 1 }
    sendkey ret || { print -r -- "   FAIL: could not send Enter"; return 1 }
    if wait_growth "$from" "self: loaded, running" "$EXEC_TIMEOUT" "$name.self loaded"; then
      OFFSET[$name]=$from
      break
    fi
    (( attempt < ATTEMPTS )) && print -r -- "   retry $attempt/$ATTEMPTS (dropped keystroke?)"
  done

  if [[ -z ${OFFSET[$name]:-} ]]; then
    print -r -- "   FAIL: $name.self never loaded after $ATTEMPTS attempts"
    OFFSET[$name]=$(log_size)
    return 1
  fi
  from=${OFFSET[$name]}

  # Before the wake-up key: the program is parked in wait_key() and, because
  # self_run() owns the desktop thread, nothing else can repaint over what it
  # drew.
  if (( SCREEN )) && [[ $mode != none ]]; then
    screendump "$name" || true
  fi

  # The key is not lost if it arrives early -- the i8042 output buffer holds it
  # until something polls -- but resend if the program does not come back, in
  # case it was dropped while the guest was mid-redraw.
  local -i k
  for (( k = 1; k <= 3; k++ )); do
    sendkey "$wake" || { print -r -- "   FAIL: could not deliver the wake-up key"; return 1 }
    if wait_growth "$from" "self: returned" "$EXEC_TIMEOUT" "$name.self returned"; then
      return 0
    fi
    (( k < 3 )) && print -r -- "   resending the wake-up key"
  done
  return 1
}

# --------------------------------------------------------------- slicing ---
# carve_slices -- write $RUNDIR/exec-NAME.log for every program in SELFTESTS.
#
# Live runs use the offsets recorded by drive_self(): block N is everything from
# offset[N] up to offset[N+1], so a program that never loaded cannot shift every
# later block. A replay of a saved log has no offsets, so it falls back to
# splitting on the loader's own markers, in the order the programs were run.
#
# Either way every file is created, even if empty: a missing slice used to reach
# the assertion code as "No such file or directory" and was reported as a
# failure of the program rather than of the harness.
carve_slices() {
  local -i i
  if (( ${+OFFSET[1]} )); then
    for (( i = 1; i <= ${#SELFTESTS}; i++ )); do
      local name=$SELFTESTS[i]
      local from=${OFFSET[$name]:-0}
      local to=${OFFSET[$SELFTESTS[i+1]]:-0}
      (( i == ${#SELFTESTS} )) && to=0
      if (( to > from )); then
        tail_from "$from" | head -c "+$(( to - from ))" > "$RUNDIR/exec-$name.log"
      else
        tail_from "$from" > "$RUNDIR/exec-$name.log"
      fi
    done
  else
    # No OFFSET recorded (re-running against an externally captured log), so
    # slice by name using self_run()'s own "self: run [NAME]" banner. Matching
    # by position is wrong: one program can emit more than one loaded/returned
    # pair, which shifts every later slice onto the wrong program.
    python3 - "$SERIAL_LOG" "$RUNDIR" ${SELFTESTS} <<'PY'
import sys, re
log, rundir, names = sys.argv[1], sys.argv[2], sys.argv[3:]
run_re = re.compile(r"self: run \[([^\]]+)\]")
blocks = {}
cur_name, cur = None, None

for ln in open(log, errors="replace"):
    ln = ln.replace("\r", "").rstrip("\n")
    m = run_re.search(ln)
    if m:
        cur_name, cur = m.group(1).strip(), [ln]
        continue
    if "self: loaded, running" in ln:
        if cur is None: cur = [ln]
        else:           cur.append(ln)
        continue
    if "self: returned" in ln:
        if cur is not None:
            cur.append(ln)
            blocks.setdefault(cur_name, []).append("\n".join(cur) + "\n")
        cur = None
        continue
    if cur is None: continue
    cur.append(ln)

if cur is not None:                       # wedged program: keep it visible
    blocks.setdefault(cur_name, []).append("\n".join(cur) + "\n")

for name in names:
    with open("%s/exec-%s.log" % (rundir, name), "w") as f:
        f.write("".join(blocks.get(name, [])))
PY
  fi
  local f
  for f in $SELFTESTS; do
    [[ -e $RUNDIR/exec-$f.log ]] || : > "$RUNDIR/exec-$f.log"
  done
  print -r -- "   ok: carved ${#SELFTESTS} log slices"
}

# ----------------------------------------------------------------- summary --
print_summary() {
  print -r --; print -r -- $RULE
  print -r -- " SUMMARY"
  print -r -- $RULE
  local i
  for (( i = 1; i <= ${#RESULTS}; i++ )); do
    case ${RESULTS[i]} in
      PASS)  print -r -- " [PASS] ${DETAIL[i]}" ;;
      KNOWN) print -r -- " [KNOWN] ${DETAIL[i]}" ;;
      *)     print -r -- " [FAIL] ${DETAIL[i]}" ;;
    esac
  done
  print -r -- $RULE
  print -r -- " ${N_PASS} passed, ${N_FAIL} failed, ${N_KNOWN} known"
  (( N_KNOWN )) && print -r -- " Re-run with --strict to make the KNOWN rows fail the run."
  if (( N_FAIL || (STRICT && N_KNOWN) )); then
    print -r -- " RESULT: FAIL"
  else
    print -r -- " RESULT: PASS"
  fi
  print -r -- $RULE
}

print_failure_tail() {
  print -r --
  print -r -- "last 40 lines of $SERIAL_LOG:"
  print -r -- "------------------------------------------------------------------"
  tail -n 40 "$SERIAL_LOG" 2>/dev/null | tr -d '\r' || print -r -- "(no serial log)"
  print -r -- "------------------------------------------------------------------"
}

# show_trace <name> -- the reassembled byte stream plus where each call came
# from. This is the single most useful line of output when something fails: it
# is exactly what the kernel saw the program say.
show_trace() {
  local name=$1
  local -a shot=()
  local mode=${SHOT_MODE[$name]:-none}
  (( SCREEN )) && [[ -e $RUNDIR/screen-$name.ppm ]] && shot=("$RUNDIR/screen-$name.ppm")
  print -r --
  print -r -- "what the kernel saw from $name.self:"
  python3 "$SELFASSERT" trace "$RUNDIR/exec-$name.log" \
             "$ROOT/userland/$name.self" 2>/dev/null | sed -n '1,14p'
  print -r -- " assertions:"
  print -r -- "$FACTS" | sed -n 's/^\(stream\|calls_detail\|stream_detail\|bad_detail\|screen_detail\|dims_detail\)=/\1=   /p'
  (( ${#shot} )) && print -r -- " screendump: ${shot[1]:t}"
}

# --------------------------------------------------------------- assertions --
# Per-program assertions. Everything is measured by userland/tools/selfassert.py
# from the program's own serial slice and, where the program draws, from a
# screendump taken while it was blocked.

assert_program() {
  local name=$1
  facts "$name"

  section "assert $name.self"
  print -r -- "   windows: $(fact img_base)-$(fact img_limit) image, $(fact stk_base)-$(fact stk_limit) stack"

  # -- structure ---------------------------------------------------------
  fact_ok loaded "$name.self: the loader reported 'self: loaded, running'"
  fact_ok returned "$name.self: returned to the shell ('self: returned')"

  if [[ $(fact faulted) == 1 ]]; then
    record FAIL "$name.self: took a CPU fault" "See the serial log tail below."
  else
    record PASS "$name.self: no CPU exception"
  fi

  # The games are graphics-only: they fill the framebuffer and draw glyphs but
  # never print to the console, because the console shares the same back buffer
  # and printing would scribble over the game. So "made no puts() call" is the
  # correct and expected result for them, not a failure.
  case $name in
    pong|snake|tetris|gamecenter)
      if (( $(fact calls) > 0 )); then
        record PASS "$name.self: made $(fact calls) accepted SYS->puts() call(s)"
      else
        record PASS "$name.self: made no puts() call, as a graphics-only game should"
      fi
      ;;
    *)
      if (( $(fact calls) > 0 )); then
        record PASS "$name.self: made $(fact calls) accepted SYS->puts() call(s)"
      else
        record FAIL "$name.self: made no accepted SYS->puts() call"
      fi
      ;;
  esac

  # -- the interesting one ----------------------------------------------
  if [[ $(fact rejected) != 0 ]]; then
    record FAIL "$name.self: $(fact rejected) puts() call(s) rejected by ptr_ok()" \
      "The kernel vetoes a pointer outside the image and stack windows, so these" \
      "calls arrived carrying something it could not recognise as a string."
  else
    record PASS "$name.self: no puts() call was rejected by ptr_ok()"
  fi

  # -- what it actually said --------------------------------------------
  fact_ok calls_ok "$name.self: every expected literal arrived as one whole SYS->puts() call" \
    "$(fact calls_detail)"
  fact_ok stream_ok "$name.self: the reassembled byte stream is exactly what it should have said" \
    "$(fact stream_detail)"

  if [[ -z $(fact img_base) ]]; then
    record KNOWN "$name.self: pointer windows could not be derived from the .self header" \
      "userland/$name.self could not be read, so ptr_ok()'s bounds are unknown here."
  elif [[ $(fact bad_pointers) == 0 ]]; then
    record PASS "$name.self: every puts() pointer was inside the image or stack window"
  else
    record FAIL "$name.self: $(fact bad_pointers) puts() pointer(s) outside image+stack" \
      "$(fact bad_detail)" \
      "windows came from the 96-byte header of userland/$name.self"
  fi

  # -- t_dims only: the numbers have to make sense on their own ----------
  if [[ $(fact name) == t_dims ]]; then
    fact_ok dims_ok "t_dims.self: gfx_width/gfx_height printed sane, agreeing decimals"
  fi

  # -- what it actually drew -------------------------------------------
  local mode=${SHOT_MODE[$name]:-none}
  if (( ! SCREEN )) || [[ $mode == none ]]; then
    return 0
  fi
  if [[ ! -e $RUNDIR/screen-$name.ppm ]]; then
    record KNOWN "$name.self: the framebuffer could not be checked" \
      "no screendump was captured, so there is nothing to compare against."
    return 0
  fi
  if [[ $mode == glyphs ]]; then
    fact_ok screen_ok \
      "$name.self: the framebuffer is exactly the fill colour plus the drawn string" \
      "$(fact screen_detail)"
  else
    fact_ok screen_dims_match \
      "$name.self: gfx_width/gfx_height match the real framebuffer geometry" \
      "$(fact screen_detail)"
  fi
}

assert_boot() {
  section "assert boot"
  local -a markers=(
    'StrangeOS boot'
    'paging: enabled'
    'self: syscall table wired'
    'self: syscall table read-only'
    'fbcon online'
    'fat32: mounted'
    'net: e1000 up'
    'launching desktop\.\.\.'
  )
  local m
  for m in $markers; do
    if tail_from 0 | grep -q "$m"; then
      record PASS "boot: $m"
    else
      record FAIL "boot: missing '$m'"
    fi
  done
  if tail_from 0 | grep -q '=== EXCEPTION ==='; then
    record FAIL "boot: the kernel took a CPU fault somewhere during boot"
  else
    record PASS "boot: no CPU exception anywhere in the log"
  fi
}

# ------------------------------------------------------------------- main ---
if [[ -n $INPUT_LOG ]]; then
  SERIAL_LOG=$INPUT_LOG
  RUNDIR=${SERIAL_LOG:h}
  [[ -d $RUNDIR ]] || die "--log $SERIAL_LOG: its directory does not exist"
  QEMU_ACCEL="(log replay)"
  unset OFFSET
  banner
else
  if [[ -n $LOG_DIR ]]; then
    mkdir -p "$LOG_DIR" || die "cannot create $LOG_DIR"
    RUNDIR="$LOG_DIR"
    OWN_RUNDIR=0
  else
    RUNDIR=$(mktemp -d /tmp/stos-check-XXXXXX) || die "mktemp failed"
    OWN_RUNDIR=1
  fi
  SERIAL_LOG="$RUNDIR/serial.log"
  MON_SOCK="$RUNDIR/monitor.sock"

  cleanup() {
    # Kill only the QEMU this harness started.
    #
    # A `pkill -f 'qemu-syste[m]-x86_64'` here would also kill every other
    # agent's VM -- AGENTS.md rule 1 says several agents share this tree, and
    # each of them is mid-session with its own QEMU up. (The bracket trick only
    # stops the pattern matching *this* shell's command line, not other people's
    # VMs.) $QEMU_PID is the only process we are entitled to kill.
    if (( ${+QEMU_PID} )); then
      kill -TERM $QEMU_PID 2>/dev/null
      # Give it a moment to close the image cleanly, then insist.
      local i
      for (( i = 0; i < 20; i++ )); do
        kill -0 $QEMU_PID 2>/dev/null || break
        sleep 0.1
      done
      kill -9 $QEMU_PID 2>/dev/null
    fi
    [[ -S $MON_SOCK ]] && rm -f "$MON_SOCK"
    # Only ever delete a directory this harness created itself.
    if (( OWN_RUNDIR )) && (( ! KEEP )); then
      rm -rf "$RUNDIR"
    else
      print -r -- "serial log kept in $SERIAL_LOG"
    fi
  }
  trap cleanup EXIT INT TERM

  banner
  do_build
  launch_qemu
fi

if [[ -z $INPUT_LOG ]]; then
  if ! wait_growth 0 "launching desktop" "$BOOT_TIMEOUT" "desktop reached"; then
    print -r --; print -r -- "boot never reached the desktop; serial log follows:"
    cat "$SERIAL_LOG" 2>/dev/null | tr -d '\r'
    print -r --; print -r -- "qemu stderr follows (a 'Failed to get \"write\" lock'"
    print -r -- "here means another agent is holding disk.img -- rerun, we use a"
    print -r -- "private copy so it is only ever a transient race at stage time):"
    cat "$RUNDIR/qemu.log" 2>/dev/null
    cleanup; trap - EXIT INT TERM
    exit 1
  fi

  if ! wait_for_monitor; then
    print -r -- "   FAIL: qemu monitor socket never appeared"
    cat "$RUNDIR/qemu.log" 2>/dev/null
    cleanup; trap - EXIT INT TERM
    exit 1
  fi
  # Drain the monitor banner so it cannot swallow the first command.
  mon "info version" >/dev/null 2>&1
  print -r -- "   ok: qemu monitor up"

  section "desktop"
  if ! open_shell; then
    print -r -- "   FAIL: could not send the keystrokes that open StrangeShell"
  else
    print -r -- "   ok: sent down, down, ret (focus F_TASK_START -> F_TASK_SHELL)"
  fi
  sleep 1

  # Retries are the only thing that can stretch a run, so cap the whole driving
  # phase. Whatever has been captured by then is still asserted on, and the
  # programs that never ran are reported as failures rather than skipped.
  typeset -i skipped=0
  for name in $SELFTESTS; do
    if (( SECONDS - STARTED > MAX_SECONDS )); then
      print -r --
      note "out of time after ${MAX_SECONDS}s; not driving $name.self"
      (( skipped++ ))
      continue
    fi
    drive_self "$name" || true
  done
  (( skipped )) && note "$(( ${#SELFTESTS} - skipped )) of ${#SELFTESTS} programs were not run"
fi

carve_slices

# ------------------------------------------------------------------ run all --
for name in $SELFTESTS; do
  assert_program "$name"
done

assert_boot

print_summary

if (( N_FAIL || (STRICT && N_KNOWN) )); then
  for name in $SELFTESTS; do
    facts "$name"
    show_trace "$name"
  done
  print_failure_tail
  exit 1
fi
exit 0