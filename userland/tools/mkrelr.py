#!/usr/bin/env python3
"""Rewrite a shared object's R_X86_64_RELATIVE relocations as a DT_RELR table.

WHY THIS EXISTS

The loader has to understand RELR, and there is no way to link a RELR library
with the toolchain in this tree: lld 22.1.8 predates -z pack-relative-relocs, so
the flag is rejected outright. Producing the RELR by hand -- just for a test --
would mean writing an ELF, which is exactly the kind of throwaway that stops
matching reality the moment the format moves.

So the library is real, and only its DYNAMIC SECTION is rewritten. Everything the
loader actually executes -- the code, the segments, the permissions, the symbols,
the DT_NEEDED and DT_SONAME -- is whatever the linker produced. What changes is
that the R_X86_64_RELATIVE entries move out of .rela.dyn and into a DT_RELR table
in the same mapped region. That is precisely the transformation a
-z pack-relative-relocs link performs, so the resulting file is one a real
linker could have produced.

WHY IT MATTERS ENOUGH TO DO THIS WAY

RELR is the only failure mode in a dynamic loader that is SILENT. A library with
a RELR table has no .rela.dyn covering those addresses. A loader that does not
understand RELR therefore applies nothing, reports nothing, and returns pointers
that were never biased -- and the first use of one is a jump into an address that
happens to be inside the image, so it does not even fault immediately.
libvulkan.so.1 is exactly such a library: 335 .rela.dyn entries plus 5 more in a
40-byte DT_RELR table.

WHAT IS AND IS NOT SAFE HERE

Refused rather than approximated:

  - a .rela.dyn with anything other than R_X86_64_RELATIVE in it. Those entries
    need a symbol and an addend, which RELR cannot express. Silently dropping
    them would produce exactly the quiet failure this test exists to catch.
  - a RELR table that would not fit where the .rela.dyn it replaces was. No
    section or segment header is rewritten, so the bytes have to fit in the same
    mapped, page-backed region. libdyn_init.so has slack; a library that does not
    is refused rather than reshaped.

Not preserved, because the loader does not read them and nothing else will read
this file: DT_RELRENT's collision with DT_IRELATIVE is the loader's problem, and
the section headers are left describing the old layout. --verify reports what it
did so neither can be mistaken for a coincidence.
"""

import struct
import sys

PT_LOAD = 1
PT_DYNAMIC = 2
SHT_REL = 9
SHT_RELA = 4
SHT_DYNSYM = 11

DT_NULL = 0
DT_RELA = 7
DT_RELASZ = 8
DT_RELAENT = 9
DT_RELACOUNT = 0x6ffffff9
DT_RELRSZ = 35
DT_RELR = 36
DT_RELRENT = 37

R_X86_64_RELATIVE = 8

EHDR = struct.Struct("<16sHHIQQQIHHHHHH")
SHDR = struct.Struct("<IIQQQQIIQQ")
PHDR = struct.Struct("<IIQQQQQQ")


def sections(data):
    (ident, etype, emach, ever, entry, phoff, shoff, flags, ehsize,
     phentsize, phnum, shentsize, shnum, shstrndx) = EHDR.unpack_from(data, 0)
    out = []
    for i in range(shnum):
        base = shoff + i * shentsize
        (name, stype, flags, addr, off, size, link, info,
         align, entsize) = SHDR.unpack_from(data, base)
        out.append(dict(idx=i, name=name, type=stype, flags=flags, addr=addr,
                        off=off, size=size, link=link, info=info,
                        entsize=entsize))
    strtab_off = out[shstrndx]["off"]
    for s in out:
        end = data.index(b"\0", strtab_off + s["name"])
        s["sname"] = data[strtab_off + s["name"]:end].decode()
    return dict(etype=etype, phoff=phoff, phnum=phnum, phentsize=phentsize,
                shoff=shoff, shnum=shnum, shstrndx=shstrndx, secs=out)


def find(secs, sname):
    for s in secs:
        if s["sname"] == sname:
            return s
    return None


def dyn_location(data, elf):
    """(vaddr, file_off, entsize, count) of PT_DYNAMIC's contents."""
    for i in range(elf["phnum"]):
        p = PHDR.unpack_from(data, elf["phoff"] + i * elf["phentsize"])
        if p[0] == PT_DYNAMIC:
            vaddr, filesz = p[3], p[5]
            return vaddr, filesz // 16, vaddr
    raise SystemExit("no PT_DYNAMIC")


def vaddr_to_off(elf, vaddr):
    """File offset of a vaddr, via the section table.

    Deliberately exact: a library's dynamic sections all have section headers, and
    guessing from PT_LOAD arithmetic would work today and quietly break for a
    library that does not lay them out the way one does.
    """
    for s in elf["secs"]:
        if s["addr"] and s["addr"] <= vaddr < s["addr"] + s["size"] \
           and s["type"] != 8:      # SHT_NOBITS has no file bytes
            return s["off"] + (vaddr - s["addr"])
    raise SystemExit(f"no section covers vaddr {vaddr:#x}")


def main():
    if len(sys.argv) < 3:
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        return 2
    inp, outp = sys.argv[1], sys.argv[2]
    verify = "--verify" in sys.argv

    data = bytearray(open(inp, "rb").read())
    elf = sections(data)
    dyn_vaddr, dyn_count, _ = dyn_location(data, elf)

    rela = find(elf["secs"], ".rela.dyn")
    if not rela:
        raise SystemExit("no .rela.dyn")

    # DT_RELACOUNT says how many of the LEADING entries are relative
    # relocations. The ABI requires them to be first and contiguous, and
    # requires everything after them to be something else. Convert exactly those
    # and keep the rest.
    #
    # Converting the whole section instead -- which is what the first version did,
    # and why it refused this library -- is wrong twice over: RELR cannot express
    # a symbol or an addend, so a GLOB_DAT would be silently dropped, and
    # DT_RELASZ would be zeroed while real relocations remained unrelocated. That
    # is the exact silent failure this tool exists to create.
    _, dyn_count, _ = dyn_location(data, elf)
    dyn_off = vaddr_to_off(elf, dyn_vaddr)
    relacount = None
    for k in range(dyn_count):
        tag, val = struct.unpack_from("<qQ", data, dyn_off + k * 16)
        if tag == DT_NULL:
            break
        if tag == DT_RELACOUNT:
            relacount = val

    n = rela["size"] // rela["entsize"]
    offs, types = [], []
    for i in range(n):
        off, info, _add = struct.unpack_from("<QQq", data,
                                             rela["off"] + i * rela["entsize"])
        offs.append(off)
        types.append(info & 0xFFFFFFFF)

    if relacount is None:
        # No DT_RELACOUNT: then nothing is promised to be relative. Only a section
        # that is entirely relative can be converted.
        if any(t != R_X86_64_RELATIVE for t in types):
            raise SystemExit(
                "refusing: no DT_RELACOUNT and .rela.dyn holds non-relative "
                "entries, so which ones RELR may replace is unspecified.")
        relacount = n
    if relacount > n:
        raise SystemExit(f"refusing: DT_RELACOUNT is {relacount}, .rela.dyn has {n}")

    for i in range(relacount):
        if types[i] != R_X86_64_RELATIVE:
            raise SystemExit(
                f"refusing: entry {i} is inside DT_RELACOUNT but is type "
                f"{types[i]}, not R_X86_64_RELATIVE. The ABI says the first "
                f"RELACOUNT entries are relative; a file that disagrees is not "
                f"one to guess about.")
    for i in range(relacount, n):
        if types[i] == R_X86_64_RELATIVE:
            raise SystemExit(
                f"refusing: entry {i} is R_X86_64_RELATIVE but past "
                f"DT_RELACOUNT. It has to stay in .rela.dyn, and splitting the two "
                f"forms is more surgery than rewriting one table.")
    entries = offs[:relacount]

    # Encode.
    #
    #   word with bit 0 clear: it IS an address. Emit it, and set base to
    #     address + 1.
    #   word with bit 0 set: a bitmap. Bit j (1..63) means relocate
    #     base + (j - 1), so the bit index is the offset from base, NOT a position
    #     within the run.
    #
    # That second point is where the first version of this was wrong. It used the
    # enumeration index as the bit index, which only agrees with the offset from
    # base when the run starts at base + 0. For a run of pointers at
    # 0x4040, 0x4048, 0x4050, 0x4058, 0x4060 the correct bits are 7, 15, 23, 31 --
    # the addresses are 8 bytes apart and the base is one past the first, so each
    # bit moves by 8. The wrong encoding produced 0x4042..0x4045, four addresses
    # eight bytes too early, and only a decoder written independently of the
    # encoder caught it: they would have agreed perfectly with each other.
    entries = sorted(entries)

    encoded = []
    i = 0
    base = 0
    while i < len(entries):
        e = entries[i]
        if (e & 1) == 0:
            encoded.append(e)
            base = e + 1
            i += 1
            continue

        # A bitmap, taking as many of the following consecutive words as fit in
        # the 63 available bits.
        word = 1
        used = 0
        while i < len(entries):
            off = entries[i] - base
            if off < 1 or off > 63:
                break
            if entries[i] != entries[i - 1] + 8:
                break
            word |= 1 << off
            used += 1
            i += 1
        if used == 0:
            raise SystemExit(
                f"cannot encode {entries[i]:#x} as a bitmap: it is not within "
                f"1..63 words of base {base:#x}, and not even, so it cannot be an "
                f"address either. RELR covers runs of adjacent words; this is a "
                f"straggler.")
        encoded.append(word)
        base += 63

    blob = b"".join(struct.pack("<Q", e) for e in encoded)

    # The surviving entries are compacted to the front of the region and the RELR
    # table goes after them, so DT_RELA stays valid and DT_RELASZ shrinks to just
    # what is left. No section or segment header changes, so both stay inside the
    # same mapped, page-backed bytes.
    keep = b"".join(data[rela["off"] + i * rela["entsize"]:
                         rela["off"] + (i + 1) * rela["entsize"]]
                    for i in range(relacount, n))
    need = len(keep) + len(blob)
    if need > rela["size"]:
        raise SystemExit(
            f"refusing: {len(keep)} bytes of surviving entries plus {len(blob)} "
            f"of RELR will not fit in .rela.dyn's {rela['size']}. No section or "
            f"segment header is rewritten here, so both have to fit where the "
            f"old table was.")

    region = rela["off"]
    data[region:region + len(keep)] = keep
    blob_off = region + len(keep)
    data[blob_off:blob_off + len(blob)] = blob
    if need < rela["size"]:
        data[region + need:region + rela["size"]] = b"\0" * (rela["size"] - need)

    blob_vaddr = rela["addr"] + (blob_off - region)

    changed = 0
    for k in range(dyn_count):
        tag, val = struct.unpack_from("<qQ", data, dyn_off + k * 16)
        if tag == DT_NULL:
            break
        if tag == DT_RELA:
            struct.pack_into("<qQ", data, dyn_off + k * 16, DT_RELA, rela["addr"])
            changed += 1
        elif tag == DT_RELASZ:
            struct.pack_into("<qQ", data, dyn_off + k * 16, DT_RELASZ, len(keep))
            changed += 1
        elif tag == DT_RELAENT:
            struct.pack_into("<qQ", data, dyn_off + k * 16, DT_RELAENT, 24)
            changed += 1

    # DT_RELR / DT_RELRSZ / DT_RELRENT are ADDED. The dynamic array cannot grow
    # here -- PT_DYNAMIC's size is fixed and there is no room reserved for extra
    # tags -- so a DT_NULL is claimed. DT_RELRENT is 37, which is also
    # DT_IRELATIVE; the loader reads it as the entry size, which is the only thing
    # it is, and detects ifunc by relocation type instead.
    free = None
    for k in range(dyn_count):
        tag, val = struct.unpack_from("<qQ", data, dyn_off + k * 16)
        if tag == DT_NULL:
            free = k
            break
    if free is None or free + 3 > dyn_count:
        raise SystemExit("refusing: no room in PT_DYNAMIC for the three RELR tags")
    for slot, (tag, val) in enumerate(((DT_RELR, blob_vaddr),
                                       (DT_RELRSZ, len(blob)),
                                       (DT_RELRENT, 8))):
        struct.pack_into("<qQ", data, dyn_off + (free + slot) * 16, tag, val)
        struct.pack_into("<qQ", data, dyn_off + (free + slot + 1) * 16, DT_NULL, 0)
    changed += 3

    open(outp, "wb").write(bytes(data))

    print(f"{outp}: {len(entries)} R_X86_64_RELATIVE -> {len(blob)} bytes of RELR "
          f"({len(encoded)} words); {len(keep)} bytes of other entries kept; "
          f"{changed} dynamic tags rewritten")
    if verify:
        import subprocess
        subprocess.run(["llvm-readelf", "-d", outp])
    return 0


if __name__ == "__main__":
    sys.exit(main())