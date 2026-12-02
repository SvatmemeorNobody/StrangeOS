#!/usr/bin/env python3
"""Pack an ELF into a StrangeOS .self image.

A .self is a flat blob plus a 96-byte header, which is all a statically linked
program needs: one linear text image copied to one address. It is *not* enough for
a dynamically linked one, so this script grew a second half.

  packself.py prog.elf prog.self
      Version 2, no libraries. Every image also carries an export table, so the
      program's own globals are always publishable -- there is one shape of file
      rather than two. A .self built before the dynamic loader existed is v1 with
      zeros in the new fields, and still loads.

  packself.py prog.elf prog.self lib.so [more.so ...]
      Version 2 with embedded libraries. Three things follow the text image: the
      export table, a table of libraries, and the libraries. The loader maps them
      all and relocates them in dependency order at run time.

DT_NEEDED IS handled. A library's dependencies are resolved against the embedded
set, and relocation order is computed from the libraries' own DT_NEEDED lists
rather than from the order they were given on the command line -- so passing them
in the wrong order works.

The embedded set IS the search path. There is no directory and no
LD_LIBRARY_PATH: a .self is one file, and the libraries it can see are the ones
packed into it. A DT_NEEDED naming anything else is refused at LOAD time by name.
That is a deliberate limit, not an unfinished feature, and it is why packing
libA.so without libB.so fails loudly instead of half-working.

Libraries are embedded whole rather than having their PT_LOAD segments
pre-applied. Pre-applying would mean this script reimplementing the load bias, and
then a non-zero base could not work at all -- the whole point of a shared object
is that it is position independent.

Still NOT handled, and each is refused rather than skipped: TLS, ifunc
(R_X86_64_IRELATIVE), text relocations, and REL-form relocations (which do not
exist on x86-64). Each of those would leave a reference that resolves to nothing
and faults at the first call, far from the load that caused it.

Layout, all offsets from the start of the file:

    +0                header, 96 bytes, packed below
    +text_off         the .text blob, verbatim
    +exp_off          export table, if any          (see build_exports)
    +dyn_off          library table, if any         (see build_libtable)
    then              the library ELFs, verbatim, in table order
"""

import sys, os, struct, subprocess, tempfile

HDR_SIZE = 96
LOAD_BASE = 0x40000000

# Table magics, compared as bytes by the loader. Must match SELF_IB_MAGIC and
# SELF_EXP_MAGIC in kernel/lib/dynload/dynload.h.
#
# ASCII rather than a hex constant on purpose: the first version used a number
# that did not decode to the word its comment claimed, and nothing caught it,
# because the only test is that this script and the loader agree with each other.
# A string is checked against its own comment by reading it.
LIB_MAGIC = b"SELFIB"

# Library-table entry flags. Bit 0 marks the entry that is the PROGRAM ITSELF
# rather than a library: the program is already sitting at load_base, copied
# there by self.c, so the loader must not map it a second time -- it only
# relocates it. The bit lives in a field the format documents as "reserved, 0",
# which is why the header stays 96 bytes and why every existing .self (all of
# which have 0 there) keeps loading exactly as before.
LIB_F_SELF = 1
LIB_HDR = 16
LIB_ENTRY = 16
EXP_MAGIC = b"SELFEXP"
EXP_HDR = 16
EXP_ENTRY = 16

# Mirrors DYN_MAX in dynload.h. Enforced here so an over-full table is refused at
# pack time rather than at boot.
MAX_LIBS = 8

# Every library must fit inside the kernel window's library region, and each one
# costs at least a page. This is a pack-time sanity bound, not a loader limit.
MAX_LIB_BYTES = 32 * 1024 * 1024


def run(args):
    return subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)


def load_segment(elf):
    """(offset, filesz, vaddr) of the first PT_LOAD with contents, or None.

    The whole SEGMENT, not the .text section inside it, and that difference is
    the entire reason a linked program could not work.

    dyn.ld gives .dynsym, .dynstr, .dynamic and .rela.plt their own output
    sections -- lld refuses to put SHT_DYNAMIC or SHT_RELA inside a SHT_PROGBITS
    one -- so they sit ABOVE .text at higher addresses. `extract(.text)` therefore
    copies none of them, and self.c's flat copy loop puts only .text at load_base.
    The loader then reads the program's relocation table from `load_base +
    r_offset`, which lands past the end of what was copied: it reads nothing, the
    JUMP_SLOT is never filled in, and the first call into a library jumps to
    address 0. Which is exactly what the ring 3 fault dump said.
    """
    out = subprocess.check_output(["llvm-readelf", "-l", elf], text=True)
    for line in out.splitlines():
        f = line.split()
        # Type Offset VirtAddr PhysAddr FileSiz MemSiz Flg Align
        if len(f) >= 6 and f[0] == "LOAD" and int(f[4], 16) > 0:
            return int(f[1], 16), int(f[4], 16), int(f[2], 16)
    return None


def extract_bytes(elf, off, size):
    """Raw bytes at a file offset, or b"" if they are not there."""
    try:
        with open(elf, "rb") as f:
            f.seek(off)
            return f.read(size)
    except OSError:
        return b""


def extract(elf, sec):
    """Raw bytes of one section, or b"" if it does not exist."""
    fd, path = tempfile.mkstemp()
    os.close(fd)
    os.unlink(path)
    r = run(["llvm-objcopy", "-O", "binary", "--only-section=" + sec, elf, path])
    if r.returncode != 0 or not os.path.exists(path):
        if os.path.exists(path):
            os.unlink(path)
        return b""
    with open(path, "rb") as f:
        data = f.read()
    os.unlink(path)
    return data


def has_pt_tls(elf):
    """Does this ELF have a PT_TLS segment? True when it has __thread variables.

    Needed because the loader sizes the thread block from the module's PT_TLS,
    and a program packed WITHOUT --self has no ELF in the file for the loader to
    read that from. A __thread variable in such a program resolves to offset 0
    and reads whatever happens to sit at the thread pointer -- a silent
    misaddress, not a fault, because the memory it lands in is the program's
    own. So this is refused at pack time, where the command line can be named,
    rather than at load time, where it cannot.
    """
    out = subprocess.check_output(["llvm-readelf", "-l", elf], text=True)
    return any(line.split() and line.split()[0] == "TLS" for line in out.splitlines())


def sec_vma_size(elf, sec):
    out = subprocess.check_output(["llvm-objdump", "-h", elf], text=True)
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 4 and parts[1] == sec:
            try:
                return int(parts[3], 16), int(parts[2], 16)
            except (ValueError, IndexError):
                continue
    return 0, 0


def sym_addr(elf, name):
    out = subprocess.check_output(["llvm-nm", elf], text=True)
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == name:
            return int(parts[0], 16)
    return 0


def elf_dynamic(elf):
    """(needed, soname, has_tls, has_ifunc, has_textrel) for a shared object.

    Checked here so a bad library fails at pack time with a clear message, rather
    than being carried in the image and refused much later at load time when the
    reason is further from the cause.
    """
    out = subprocess.check_output(["llvm-readelf", "-d", elf], text=True)
    needed, soname = [], None
    tls = ifunc = textrel = False
    for line in out.splitlines():
        if "(NEEDED)" in line:
            # "0x0000000000000001 (NEEDED)             Shared library: [libc.so]"
            if "]" in line:
                needed.append(line[line.rindex("[") + 1:line.rindex("]")])
        if "(SONAME)" in line:
            if "]" in line:
                soname = line[line.rindex("[") + 1:line.rindex("]")]
        if "TLSMODID" in line or "(TLS)" in line:
            tls = True
        if "IRELATIVE" in line:
            ifunc = True
        if "(TEXTREL)" in line:
            textrel = True
    return needed, soname, tls, ifunc, textrel


def build_exports(elf, load_base):
    """This program's own exported symbols, packed for the loader.

    Without these a library's undefined references could only ever resolve
    against other libraries, never against the program that carries them -- so no
    program could hand a callback to a library, which is the commonest reason to
    load one at all. This is what a dynamically linked executable does with its
    own .dynsym.

    Written in this bespoke packed form rather than as an ELF .dynsym on purpose:
    the flat form needs no ELF writer in Python and no ELF reader in the kernel.
    It is a different thing from a library's symbol table, and making them one
    format would mean two readers for it.

    Addresses are stored load-relative, so the same blob is correct at any
    load_base. That matters because the loader picks the address, not us.
    """
    out = subprocess.check_output(["llvm-nm", "--defined-only", elf], text=True)

    seen = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) != 3:
            continue
        addr_s, kind, name = parts
        # T = text, D = data, B = bss, W/V = weak, R = rodata. Upper case is
        # *defined*; a lower-case kind means undefined or common, which is exactly
        # what we must NOT publish as an address.
        if kind not in ("T", "D", "B", "W", "V", "R"):
            continue
        try:
            addr = int(addr_s, 16)
        except ValueError:
            continue

        # A THREAD-LOCAL IS NOT AN ADDRESS, and llvm-nm reports one as a small
        # number -- `counter` at 0x40, `scratch` at 0x0 -- because st_value for
        # STT_TLS is an offset into the thread block, not a place in the image.
        # It is reported with the same letter as a .bss object, so nothing in
        # nm's output tells the two apart.
        #
        # Publishing one would be worse than publishing nothing. The loader adds
        # load_base to every export offset, so a "reference" to counter would
        # resolve to 0x40000040 -- inside the program's own text, writable, and
        # with no fault anywhere. It is the SHN_UNDEF trap that dynload.c
        # documents, wearing a different hat.
        #
        # Every real address in the image is at or above LOAD_BASE, so the
        # address itself is the discriminator. Nothing is lost: a thread-local
        # cannot be reached by name from another module anyway -- it needs the
        # thread pointer.
        if addr < load_base:
            continue
        # Compiler temporaries have no business being reachable from a library.
        if name.startswith(("__L", "_L", ".L")):
            continue
        # First definition wins, matching the linker's own rule. A duplicate here
        # would mean the same name resolving to two addresses depending on table
        # order, which is not a thing the loader should be deciding.
        if name in seen:
            continue
        seen[name] = addr

    if not seen:
        return b""

    entries, names = [], bytearray()
    for name in sorted(seen):
        off = len(names)
        names += name.encode("utf-8") + b"\x00"
        # flags bit0: lives in .data/.bss rather than .text. Recorded so a future
        # mprotect of the text segment knows which entries to leave writable,
        # instead of having to guess from the address range.
        flags = 0 if (seen[name] & 0xF0000000) == 0x40000000 else 1
        entries.append((seen[name] - load_base, off, flags))

    # 6-byte magic + 2 reserved + count + strsz == 16, matching EXP_HDR. The
    # padding is explicit ("xx") rather than a wider magic so the loader can read
    # count at +8 and strsz at +12 with fixed offsets.
    hdr = struct.pack("<6s2xII", EXP_MAGIC, len(entries), len(names))
    body = b"".join(struct.pack("<QII", a, o, f) for a, o, f in entries)
    blob = hdr + body + bytes(names)

    assert len(blob) == EXP_HDR + EXP_ENTRY * len(entries) + len(names)
    assert len(hdr) == EXP_HDR
    return blob


def build_libtable(libs, self_off, table_base, self_blob=None, self_name=""):
    """(table_bytes, [library_blobs]) for the embedded object table.

    `libs` is a list of (soname, path). `table_base` is the file offset the TABLE
    itself is written at; the libraries are written after it, so their entry
    offsets count from `table_base + len(table)`. `self_off` is where the
    program's own ELF goes when `self_blob` is given, and it is a different
    number on purpose: the self entry sits BEFORE the table and the libraries
    after it, so one base cannot describe both.

    Two passes, because every library entry's offset is a file offset and the
    table's own length shifts all of them. The first call only learns that
    length -- the offsets it produces are wrong and thrown away.
    """
    blobs = []
    for _, path in libs:
        with open(path, "rb") as f:
            blobs.append(f.read())

    def assemble(lib_base):
        entries, names = [], bytearray()
        if self_blob is not None:
            off = len(names)
            names += self_name.encode("utf-8") + b"\x00"
            entries.append((self_off, off, LIB_F_SELF))
        at = lib_base
        for (name, _path), blob in zip(libs, blobs):
            off = len(names)
            names += name.encode("utf-8") + b"\x00"
            entries.append((at, off, 0))
            at += len(blob)
        hdr = struct.pack("<6s2xII", LIB_MAGIC, len(entries), len(names))
        body = b"".join(struct.pack("<QII", a, o, f) for a, o, f in entries)
        return hdr + body + bytes(names)

    size = len(assemble(table_base))
    return assemble(table_base + size), blobs





def main():
    args = sys.argv[1:]
    # --force-deps packs a library set with an unsatisfiable DT_NEEDED, which the
    # loader will then refuse at load time by name.
    #
    # It exists so that refusal path is testable, and because "the loader must
    # catch what the packer lets through" is only checkable if the packer lets
    # something through. The loader's check is the real one -- it is the only one
    # that runs on a file that arrived from somewhere else, which is every file.
    force_deps = False
    if "--force-deps" in args:
        args.remove("--force-deps")
        force_deps = True

    # --self embeds the program's OWN ELF as library-table entry 0, flagged
    # LIB_F_SELF, so the loader relocates the program and not only the
    # libraries it carries. Without it a program linked by lib/dyn.ld has
    # relocations that nothing applies: the loader runs after self.c has
    # already placed the image, and the image has no .rela.plt of its own to
    # have had applied.
    #
    # It is a flag rather than something detected from the ELF because the
    # packer cannot tell which linker script produced its input, and guessing
    # would mean a program packed the ordinary way silently gaining an entry
    # it does not need.
    self_linked = False
    if "--self" in args:
        args.remove("--self")
        self_linked = True

    if len(args) < 2:
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        return 2

    elf_in, self_out = args[0], args[1]
    lib_paths = args[2:]

    if len(lib_paths) > MAX_LIBS:
        print(f"error: {len(lib_paths)} libraries, the loader holds {MAX_LIBS}",
              file=sys.stderr)
        return 7

    # A --self program's blob is its whole LOAD segment, because the loader
    # reads PT_DYNAMIC, .rela.dyn and .rela.plt out of the mapped image. Every
    # other program keeps the .text section, which is all it needs.
    seg = load_segment(elf_in) if self_linked else None
    if seg and (self_linked or True):
        seg_off, seg_filesz, seg_vaddr = seg
        text = extract_bytes(elf_in, seg_off, seg_filesz)
        # entry_off is measured from LOAD_BASE, and the segment is linked there,
        # so the blob's first byte IS load_base.
        if seg_vaddr != LOAD_BASE:
            print(f"error: {elf_in} links its first segment at {seg_vaddr:#x}, "
                  f"not {LOAD_BASE:#x}; the .self format assumes the latter",
                  file=sys.stderr)
            return 3
    else:
        text = extract(elf_in, ".text")
    bss_vma, bss_size = sec_vma_size(elf_in, ".bss")
    entry = sym_addr(elf_in, "_start")

    if entry == 0:
        print("error: _start missing", file=sys.stderr)
        return 2
    if not text:
        print("error: .text empty", file=sys.stderr)
        return 3

    if has_pt_tls(elf_in) and not self_linked:
        print(f"error: {elf_in} has __thread variables (PT_TLS), so it must be "
              "packed with --self\n  the loader sizes the thread block from the "
              "program's own PT_TLS, and a .self without --self carries no "
              "program ELF to read it from", file=sys.stderr)
        return 6

    exports = build_exports(elf_in, LOAD_BASE)
    exp_off = HDR_SIZE + len(text) if exports else 0

    # --- validate every library before embedding any of them ---------------
    # All of it up front, so a bad library two positions down the command line
    # does not leave a half-written .self behind.
    libs = []
    provided = set()
    for path in lib_paths:
        needed, soname, tls, ifunc, textrel = elf_dynamic(path)
        if tls:
            print(f"error: {path} uses TLS, not supported yet", file=sys.stderr)
            return 5
        if ifunc:
            print(f"error: {path} uses ifunc, not supported yet", file=sys.stderr)
            return 5
        if textrel:
            print(f"error: {path} needs text relocations, not supported yet",
                  file=sys.stderr)
            return 5
        name = soname or os.path.basename(path)
        if name in provided:
            print(f"error: two libraries are both named {name}", file=sys.stderr)
            return 8
        provided.add(name)
        libs.append((name, path, needed))

    # Every DT_NEEDED must be satisfiable from the set. Checked HERE as well as at
    # load time: a missing dependency is a build mistake, and catching it at pack
    # time means the error names the command line rather than arriving on a boot.
    # SONAME is what a dependent names, and a library with no SONAME is matched by
    # its file name -- the same fallback the loader uses.
    for name, path, needed in libs:
        for dep in needed:
            if dep in provided:
                continue
            if force_deps:
                print(f"warning: {path} needs {dep}, which is not in the list; "
                      "packing anyway (--force-deps). The loader will refuse it.",
                      file=sys.stderr)
                continue
            print(f"error: {path} needs {dep}, which is not in the library "
                  f"list\n  pass it too: ... {path} {dep}",
                  file=sys.stderr)
            return 4

    # The program's own ELF, when --self was given. Read whole: the loader needs
    # PT_LOAD, PT_DYNAMIC, .rela.dyn, .rela.plt, .dynsym and .dynstr, and those
    # are not contiguous in the file.
    self_blob = b""
    if self_linked:
        with open(elf_in, "rb") as f:
            self_blob = f.read()
        if len(self_blob) < 64:
            print(f"error: {elf_in} is too small to be an ELF", file=sys.stderr)
            return 6
        # Zero libraries is FINE. The self entry's extent is bounded by the
        # NEXT entry, and with no next entry by the end of the file, which is
        # exactly right for an ELF that runs to the end of the image. This was
        # refused at first on the assumption that a program with no libraries had
        # nothing to relocate -- but a program with __thread has a PT_TLS and
        # TPOFF relocations and needs its ELF here precisely to be sized.

    table = b""
    blobs = []
    dyn_off = 0
    dyn_size = 0
    if libs or self_linked:
        after_exports = (exp_off + len(exports)) if exports \
            else (HDR_SIZE + len(text))

        # The program's own ELF, when --self was given, sits between the export
        # table and the library table: entry 0's offset has to be past it, and
        # the table's own length shifts every entry offset after it. So the
        # table's file position is `after_exports + len(self_blob)`, and
        # dyn_off points AT the table rather than at the first thing after the
        # exports -- the version that added the table size to dyn_off pointed the
        # header at the first library's ELF header and the loader reported a
        # magic mismatch.
        #
        # The self blob goes immediately after the exports; the table goes after
        # it; the libraries go after the table. Three different file offsets,
        # which is why build_libtable takes the self and library bases separately
        # rather than one base and a length.
        #
        # build_libtable computes the library entries' offsets from
        # `lib_base + len(table)`, i.e. from where the libraries are actually
        # written. It is called twice for the same reason it always was: the
        # first call only learns the table's length.
        self_off = after_exports
        table_base = self_off + len(self_blob)
        table, blobs = build_libtable([(n, p) for n, p, _ in libs],
                                      self_off, table_base,
                                      self_blob or None,
                                      os.path.basename(self_out))
        dyn_off = table_base
        dyn_size = len(table)

    bss_off = bss_vma - LOAD_BASE if bss_vma else 0

    # <4s I 11Q == 96 bytes exactly, the same size as v1 so SELF_HDR_SIZE stays
    # valid for every .self ever built. Field order must match SelfHeaderV2 in
    # kernel/exec/self.h exactly; the loader checks the size at compile time and
    # the magic and offsets at load time, so a mismatch here is caught on the
    # first run rather than silently read as garbage.
    #
    # dyn_entry stays 0. A shared object has no entry point -- that is a program
    # concept, and ld.lld correctly emits e_entry = 0 for one; the first version of
    # this script demanded a non-zero one and rejected every -shared object. The
    # field is kept because the header has no room to grow and DT_INIT handling
    # will want a slot for an initialiser.
    hdr = struct.pack(
        "<4sI11Q",
        b"SELF", 2, LOAD_BASE,
        entry - LOAD_BASE,
        len(text), HDR_SIZE,
        bss_off, bss_size,
        dyn_off, dyn_size, 0,
        exp_off, len(exports),
    )
    assert len(hdr) == HDR_SIZE, len(hdr)

    total_lib = sum(len(b) for b in blobs)
    if total_lib > MAX_LIB_BYTES:
        print(f"error: libraries total {total_lib} bytes, cap is {MAX_LIB_BYTES}",
              file=sys.stderr)
        return 9

    with open(self_out, "wb") as f:
        f.write(hdr)
        f.write(text)
        if exports:
            f.write(exports)
        if self_blob:
            f.write(self_blob)
        if table:
            f.write(table)
            for b in blobs:
                f.write(b)

    n_exp = struct.unpack("<I", exports[8:12])[0] if exports else 0
    names = ", ".join(n for n, _, _ in libs)
    print(f"packed {self_out}: text={len(text)} bss={bss_size} "
          f"entry=0x{entry:x} exports={n_exp} "
          f"libs={len(libs)} [{names}] libbytes={total_lib} "
          f"total={os.path.getsize(self_out)}"
          + (" self=yes" if self_linked else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())