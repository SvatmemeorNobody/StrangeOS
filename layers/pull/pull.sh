#!/usr/bin/env bash
set -euo pipefail
# StrangeOS LEmu dynamic runtime pull/copy helper.
# ONLY WHEN INTERNET IS AVAILABLE if you use --download mode.
# Default mode copies from ./runtime (already in repo) to /LAYERS/LEMU.
# Download/copy ONCE, keep on disk. No boot download.

MODE="${1:-local}"   # local | download
ROOT="$(cd "$(dirname "$0")" && pwd)"
DEST="${DEST:-/LAYERS/LEMU}"

copy_one() {
  local src="$1" dst="$2" name="$3"
  mkdir -p "$(dirname "$dst")"
  if [ -f "$src" ]; then
    cp -f "$src" "$dst"
    echo "ok  $name -> $dst"
  else
    echo "miss $name ($src)"
  fi
}

mkdir -p "$DEST/lib" "$DEST/lib64"

if [ "$MODE" = "--download" ] || [ "$MODE" = "download" ]; then
  command -v curl >/dev/null || { echo "curl required for --download"; exit 1; }
  curl -fsS --max-time 3 https://raw.githubusercontent.com/SvatmemeorNobody/StrangeOS/main/layers/pull/manifest.txt >/dev/null \
    || { echo "No internet / repo unavailable. Aborting."; exit 1; }
  BASE="https://raw.githubusercontent.com/SvatmemeorNobody/StrangeOS/main/layers/pull/runtime"
  for f in ld-musl-x86_64.so.1; do curl -fsSL "$BASE/$f" -o "$DEST/lib/$f" && echo "ok $f"; done
  for f in ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1; do curl -fsSL "$BASE/$f" -o "$DEST/lib64/$f" && echo "ok $f"; done
  echo "Done. Files kept in $DEST"
  exit 0
fi

# local copy from repo runtime/
copy_one "$ROOT/runtime/ld-musl-x86_64.so.1" "$DEST/lib/ld-musl-x86_64.so.1" "musl loader"
copy_one "$ROOT/runtime/ld-linux-x86-64.so.2" "$DEST/lib64/ld-linux-x86-64.so.2" "glibc ld-linux"
copy_one "$ROOT/runtime/libc.so.6" "$DEST/lib64/libc.so.6" "glibc libc"
copy_one "$ROOT/runtime/libm.so.6" "$DEST/lib64/libm.so.6" "glibc libm"
copy_one "$ROOT/runtime/libdl.so.2" "$DEST/lib64/libdl.so.2" "glibc libdl"
copy_one "$ROOT/runtime/libpthread.so.0" "$DEST/lib64/libpthread.so.0" "glibc libpthread"
copy_one "$ROOT/runtime/librt.so.1" "$DEST/lib64/librt.so.1" "glibc librt"
echo "Done. Files kept in $DEST"
