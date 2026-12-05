#!/usr/bin/env sh
set -eu

# Pull/copy runtime files needed for dynamically linked Linux x86_64 ELF binaries.
# ONLY WHEN INTERNET IS AVAILABLE!!!
# This script does NOT run at boot. Run it manually on a Linux host.

MODE="${1:-musl}"   # musl | glibc | check
DEST="${2:-./out/LAYERS/LEMU}"

say() { printf '%s\n' "$*"; }
need_net() {
  # Only do network actions when explicitly requested and connectivity exists.
  if ! command -v curl >/dev/null 2>&1 && ! command -v wget >/dev/null 2>&1; then
    say "No curl/wget found. Internet pull unavailable."
    return 1
  fi
  # quick connectivity probe (fails fast if offline)
  if command -v curl >/dev/null 2>&1; then
    curl -fsS --max-time 3 https://example.com >/dev/null 2>&1 || return 1
  else
    wget -q -T 3 -O /dev/null https://example.com >/dev/null 2>&1 || return 1
  fi
  return 0
}

copy_from_host() {
  src="$1"
  dst="$DEST$1"
  if [ -f "$src" ]; then
    mkdir -p "$(dirname "$dst")"
    cp -L "$src" "$dst"
    say "copied: $src"
    return 0
  fi
  return 1
}

say "LEmu dynamic runtime helper (ONLY WHEN INTERNET IS AVAILABLE!!!)"
say "mode=$MODE dest=$DEST"

mkdir -p "$DEST"

case "$MODE" in
  musl)
    if copy_from_host /lib/ld-musl-x86_64.so.1; then
      say "musl runtime ready."
      exit 0
    fi
    say "Musl loader not found on host."
    say "If internet is available, install musl on host (e.g. Arch: sudo pacman -S musl) then rerun."
    ;;
  glibc)
    for f in /lib64/ld-linux-x86-64.so.2 \
             /lib/x86_64-linux-gnu/libc.so.6 \
             /lib/x86_64-linux-gnu/libm.so.6 \
             /lib/x86_64-linux-gnu/libdl.so.2 \
             /lib/x86_64-linux-gnu/libpthread.so.0 \
             /lib/x86_64-linux-gnu/librt.so.1; do
      copy_from_host "$f" || say "missing on host: $f"
    done
    say "glibc runtime copy attempt finished (host-provided files only)."
    ;;
  check)
    say "Checking expected files in $DEST"
    for f in /lib/ld-musl-x86_64.so.1 /lib64/ld-linux-x86-64.so.2; do
      if [ -f "$DEST$f" ]; then say "ok: $f"; else say "missing: $f"; fi
    done
    ;;
  *)
    say "Usage: $0 [musl|glibc|check] [dest]"
    exit 2
    ;;
esac

if need_net; then
  say "Internet detected, but this script intentionally does not auto-download distro libs."
  say "Use your distro packages/mirrors manually, then place files into $DEST (see manifest.txt)."
else
  say "No internet detected. Skipping any download. (This is required by policy.)"
fi
