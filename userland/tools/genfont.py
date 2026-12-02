#!/usr/bin/env python3
"""Splice the kernel's 8x8 font into a .self that cannot link against it.

font8x8.c is a kernel translation unit built --target=x86_64-pc-windows-msvc. A
.self is built for --target=x86_64-unknown-none. Including the .c across that
boundary drags the MSVC ABI in with it, and the kernel object is already in the
image, so the table cannot be linked either.

So it is copied -- GENERATED from the file rather than retyped. A hand copy of
95 glyphs is 95 chances to be one element short, and a wrong pixel in a font is
not something the compiler or any test can see.
"""
import re, sys

src, dst = sys.argv[1], sys.argv[2]
rows = re.findall(r'\{(0x[0-9A-Fa-f]{2}(?:,0x[0-9A-Fa-f]{2})*)\}', open(src).read())
if len(rows) != 95:
    sys.exit(f"genfont: expected 95 glyphs in {src}, found {len(rows)}")
for i, r in enumerate(rows):
    if len(r.split(',')) != 8:
        sys.exit(f"genfont: glyph {i} has {len(r.split(','))} bytes, expected 8")
body = ',\n'.join('    {' + r + '}' for r in rows)
text = open(dst).read()
if '@@FONT@@' not in text:
    sys.exit("genfont: no @@FONT@@ marker in " + dst)
open(dst, 'w').write(text.replace('@@FONT@@', body))
print(f"genfont: 95 glyphs -> {dst}")
