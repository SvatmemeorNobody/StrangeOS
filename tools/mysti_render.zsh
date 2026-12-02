#!/usr/bin/env zsh
# Render an HTML page through the REAL mysti_draw(), natively, in about a third
# of a second.
#
# WHY THIS EXISTS
#
# Verifying a browser by booting the OS costs 8.3 seconds per page, and the
# harness cannot reliably open the window anyway -- keystrokes drop between
# boots and the same five `down` presses open four different apps. So "it looks
# wrong" could not be checked at all, and three rounds of guessing at a layout
# bug were spent instead of one look at the picture.
#
# mysti.c compiles on the host unmodified (`clang -I<root>`, nothing else) and
# only the draw path is involved, so a page can be rendered without a
# filesystem, a window manager, a keyboard or a VM.
#
#   ./mysti_render.zsh userland/mysti_boxes.html          -> PNG + text dump
#   ./mysti_render.zsh page.html shape                    -> + box size checks
#   FBH=400 ./mysti_render.zsh page.html                   -> small viewport
#
# The harness lives in ~/agents/strangeos/mrender/ deliberately: it is scratch
# work, and it must not be swept into a `git add -A` in the main tree. This
# script is the stable handle on it.
emulate -L zsh
setopt no_unset

ROOT=${STRANGEOS_ROOT:-/home/nik/strangeos}
MR=$HOME/agents/strangeos/mrender

if [[ ! -x $MR/render ]]; then
    echo "building the native renderer..."
    ( cd $MR && ./mr.sh $ROOT/userland/mysti_visual.html ) >/dev/null 2>&1
fi

cd $MR
./mr.sh "$ROOT/$1" ${2:-} 2>&1 | grep -vE '^\s+[0-9]+\|.*\*' | tail -25
