#!/usr/bin/env python3
"""Turn kernel.map into a C symbol table the kernel debugger can search.

`rip=0xbe50b008` names nothing. Reading that off the serial log and then having
to cross-reference a map file by hand is the whole problem, so the table travels
with the kernel instead.

lld strips symbols out of the linked .efi, which is why llvm-nm on StrangeOS.efi
says "no symbols". kernel.map is the workaround: it is produced by -Map on the
same link and lists every public by value with its RVA.

Two things this has to get right:

  * Addresses in the map are RVA + the *preferred* image base (0x140000000),
    not runtime addresses. lld relocates the image and the kernel does not know
    by how much, so the table stores plain RVAs and the kernel supplies the
    delta at run time -- one call to dbg_sym_base() during boot. Hardcoding the
    preferred base would be wrong on every boot.

  * Table size. .text alone is ~550 KB and there are a few thousand publics.
    Storing (rva, name-offset) pairs against one deduplicated string blob keeps
    it to tens of KB, and sorting by rva lets dbg_sym() binary-search.

Padded entry/blob sizes are the same whether the table is full or empty. That
matters for --bootstrap: the first link needs an object defining dbg_sym_* before
any map exists, and if it were smaller than the real one it would shift every
data address past it, invalidating the correction the kernel applies.

Usage:
    mksyms.py <kernel.map> <out.c>     generate from a map
    mksyms.py --bootstrap <out.c>      generate an empty, correctly sized table
"""

import re
import sys

# " 0001:00000020       kernel_print               0000000140001020     kernel.o"
# The leading "0001:00000020" is section:offset-in-section, and that section
# number is the only reliable way to tell which symbols the generated table
# shifts. The "0003:00000ab0" in the section header is an offset too, not an RVA,
# so it cannot be used as a boundary -- doing so shifted .text symbols as well
# and made every name resolve to "?" while still looking plausible.
LINE = re.compile(
    r'^\s*([0-9a-fA-F]{4}):[0-9a-fA-F]{8}\s+'
    r'(\S+)\s+'
    r'([0-9a-fA-F]{16})\s+'
    r'(\S+)\s*$'
)

# Section extents from the map header, so globals land in the right one.
SECTION = re.compile(r'^\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+([0-9a-fA-F]+)H\s+\.(\w+)')

# Names that only get in the way when reading a fault.
BORING = re.compile(r'^(NULL$|\.absolut$|__ImageBase$)')


def main() -> int:
    if len(sys.argv) == 3 and sys.argv[1] == "--bootstrap":
        return emit(sys.argv[2], {}, 0)

    if len(sys.argv) != 3:
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        return 2

    map_path, out_path = sys.argv[1], sys.argv[2]

    with open(map_path, encoding='utf-8', errors='replace') as fh:
        lines = fh.read().splitlines()

    # Search the whole file rather than one line: the header length varies with
    # the timestamp and library count, and pinning a line number meant this
    # silently matched nothing, leaving every "RVA" as a full 64-bit address
    # that then overflowed the 32-bit field -- loudly, but as a wall of
    # -Wconstant-conversion rather than one clear error.
    preferred = 0
    m = re.search(r'Preferred load address is ([0-9a-fA-F]+)', '\n'.join(lines))
    if m:
        preferred = int(m.group(1), 16)
    if not preferred:
        sys.exit('mksyms: no "Preferred load address" in %s -- cannot make RVAs '
                 'relative to anything' % map_path)

    # Section table: " 0003:00000ab0 012903b0H .bss    DATA". .data and .bss are
    # the sections that sit after .rdata, and therefore after the generated
    # table once that is linked in.
    syms = {}
    for line in lines:
        if BORING.match(line.split()[-2] if len(line.split()) >= 2 else ''):
            continue
        mt = LINE.match(line)
        if not mt:
            continue
        sec, name, addr, _obj = (int(mt.group(1), 16), mt.group(2),
                                 mt.group(3), mt.group(4))
        if BORING.match(name):
            continue
        rva = int(addr, 16) - preferred
        if rva <= 0:
            continue
        # First definition wins: an alias defined later would otherwise
        # overwrite the real one and mislabel a fault.
        syms.setdefault(rva, (sec, name))

    n_real = len(syms)

    # Deduplicate the strings. Several names usually point at one address, and
    # ICF can collapse whole functions onto a single address.
    emit(out_path, {r: syms[r] for r in sorted(syms)}, len(syms))
    return 0


def emit(out_path, syms, n_real):
    """Write the table.

    Padded to fixed sizes whether or not there are any symbols, and that is the
    point of --bootstrap. The table is an input to the very link that produced
    the map, so the makefile links, generates, and links again; if the object's
    size changed between those links, every symbol after it would move and the
    table would be wrong on the next build in a way that still looks plausible.
    A fixed size makes the second and third links agree and the build converge
    instead of oscillating.

    The two sizes are constants, not derived from the content: a bootstrap table
    has no names in it, so padding to "however many bytes the names happened to
    take" would make it a different size and shift every address past it again.
    """
    # 4096 entries covers ~3000 symbols with room to spare. The name budget was
    # 64 KB, covering 3012 identifiers averaging ~18 characters; adding the
    # console, installer and partition code pushed it to 65837 bytes and the
    # build stopped with "names need 65837 bytes but NOBYTES is 65536".
    #
    # It was then raised to 96 KB, and the Editor's rewrite (which added a
    # zone renderer, a project tree and a terminal panel, each with its own
    # static helpers) pushed it to 102163 bytes: "names need 102163 bytes but
    # NOBYTES is 98304".
    #
    # That failure is the guard working and it is worth keeping loud. The table
    # is an input to the very link that produced the map it is generated from,
    # so a table that changes size between iterations shifts every data address
    # past it, forever, and the result is a kernel that debugs into nonsense.
    # Oversize it rather than let it slide.
    NENTRIES = 4096
    NOBYTES = 128 * 1024
    blob = bytearray(b'\x00')
    name_off = {}
    table = []
    for rva in sorted(syms):
        sec, name = syms[rva]
        if name not in name_off:
            name_off[name] = len(blob)
            blob += name.encode('ascii', 'replace') + b'\x00'
        table.append((rva, name_off[name], sec))

    if len(blob) > NOBYTES:
        sys.exit('mksyms: names need %d bytes but NOBYTES is %d -- raise it'
                 % (len(blob), NOBYTES))

    PADSYM = 0xFFFFFFFF
    while len(table) < NENTRIES:
        # Section 0 is not a real section, so padding entries never match
        # the >= DBG_SEC_DATA test the kernel applies to undo its own shift.
        table.append((PADSYM, 0, 0))
    while len(blob) < NOBYTES:
        blob += b'\x00'

    with open(out_path, 'w', encoding='utf-8') as fh:
        fh.write('/* GENERATED by tools/mksyms.py from kernel.map -- do not edit. */\n')
        fh.write('/* %d real symbols, padded to %d entries / %d bytes of names. */\n\n'
                 % (n_real, NENTRIES, NOBYTES))
        fh.write('#include "dbg.h"\n\n')
        fh.write('const char dbg_sym_blob[] =\n')
        # 24 bytes/line keeps the generated file readable in a diff.
        for i in range(0, len(blob), 32):
            chunk = blob[i:i + 32]
            fh.write('    "' + ''.join('\\x%02x' % b for b in chunk) + '"\n')
        fh.write('    ;\n\n')
        fh.write('const DbgSym dbg_sym_tab[] = {\n')
        for i in range(0, len(table), 8):
            row = table[i:i + 8]
            fh.write('    ' + ' '.join('{%d,%d,%d},' % e for e in row) + '\n')
        fh.write('};\n\n')
        fh.write('const unsigned dbg_sym_count = %du;\n\n' % n_real)
        fh.write('/* Total bytes the generated arrays add to the image. The\n'
                 ' * kernel subtracts this from symbols in .data/.bss: the map\n'
                 ' * predates this table existing, so those sit table_bytes lower\n'
                 ' * than they will at run time. .text and .rdata are unaffected\n'
                 ' * because dbg_syms.o is last in the link and nothing follows\n'
                 ' * it. Section numbers come from the map, not from a boundary\n'
                 ' * guess: the header offsets in the map are offsets within a\n'
                 ' * section, not RVAs, and using one shifted .text as well. */\n')
        fh.write('const unsigned dbg_sym_table_bytes = %du;\n' % (NOBYTES + NENTRIES * 12))

    print('mksyms: %d symbols, %d bytes of names -> %s'
          % (n_real, len(blob), out_path))
    return 0


if __name__ == '__main__':
    sys.exit(main())