/* A dynamically linked program.
 *
 * strange.ld is for a flat blob: one linear text image copied to one address,
 * with every section that only means anything to a dynamic linker thrown away.
 * That is right for a program that is copied, and wrong for one that is
 * RELOCATED -- which is what a program linked against a shared object is.
 *
 * The difference is three groups of sections, and each is load-bearing:
 *
 *   .rela.dyn / .rela.plt  the relocations themselves. Without them the GOT
 *                           stays zero and the first call through the PLT
 *                           jumps to address 0.
 *   .got / .plt             the tables those relocations fill in.
 *   .dynamic .dynsym .dynstr .hash .gnu.hash
 *                           what the loader reads to FIND the above. PT_DYNAMIC
 *                           is what find_dynamic() walks, and the linker only
 *                           emits one for an object with a dynamic section.
 *
 * ONE SEGMENT, and that is a decision rather than an accident. The loader
 * applies a relocation by writing through load_base + r_offset, so every
 * relocation target has to be inside a mapped segment. A separate RW data
 * segment would mean the flat text blob the .self format carries is not the
 * whole image, and self.c would have to learn to copy two. One segment keeps
 * the program a blob that happens to have a dynamic section, which is the only
 * way the existing loader can relocate it.
 *
 * The dynamic sections get their OWN output sections because lld refuses to
 * place SHT_DYNSYM or SHT_DYNAMIC inside a SHT_PROGBITS one ("section type
 * mismatch"), and PHDRS then puts the whole set in a single PT_LOAD. Without
 * PHDRS the linker would give them a segment of its own and the one-segment
 * property would be lost silently.
 *
 * RWX rather than R+X / R+W: the kernel enforces no permission split on the
 * user window today, and a segment the loader must write into cannot be read
 * only. A future split would need the program's PT_LOAD flags honoured the
 * way map_library() already honours a library's.
 *
 * ENTRY(_start) and the 0x40000000 base are unchanged, so entry_off in the
 * header still means "bytes past load_base" and self.c's copy loop is untouched.
 */
PHDRS {
    text PT_LOAD FLAGS(7);          /* RWX -- see the note above */
    dyn  PT_DYNAMIC FLAGS(4);       /* R    -- and see the note below */
    tls  PT_TLS FLAGS(4);           /* R    -- and the note after that */
}

/* PT_DYNAMIC, AND IT COST ANOTHER SILENT FAILURE.
 *
 * PHDRS is the COMPLETE program header table, not a supplement. With only
 * `text PT_LOAD` declared, lld emitted one segment and no PT_DYNAMIC -- and the
 * symptom was a .self that loaded cleanly, reported every library as relocated,
 * and then jumped to address 0 on its first call into one. The loader's
 * find_dynamic() walks the program headers for PT_DYNAMIC, found none, returned
 * 0, and relocate_one() has `if (!L->dyn) return DYN_OK` -- "nothing to
 * relocate", said about an object with two relocations in it.
 *
 * That is the worst shape: no error, no refusal, and the fault is 4,000 lines
 * of behaviour away in a ring 3 dump that reads `rip: 0x0` and looks like a null
 * function pointer. Nothing in the log connects it to a missing program header.
 *
 * The same applies to the PT_TLS below, which was missing first and reported
 * "t_tls.o has an STT_TLS symbol but doesn't have a PT_TLS segment" -- a
 * truthful complaint about the same mistake. */

/* PT_TLS IS NOT OPTIONAL IN THIS LIST, and the error when it was missing was
 * "t_tls.o has an STT_TLS symbol but doesn't have a PT_TLS segment".
 *
 * A PHDRS block is the COMPLETE program header table, not a supplement: name
 * only the headers you want. With just `text PT_LOAD` declared, lld emitted one
 * segment and no PT_TLS, and then correctly refused to link a program with
 * thread-locals because there was nowhere to describe them.
 *
 * It is also why the first version of this script listed no TLS at all and
 * still appeared fine: with no PHDRS block, lld synthesises PT_TLS from the
 * orphan .tdata/.tbss sections on its own. Naming the segments turns that off.
 *
 * The header itself is NOT loaded -- a TLS block is per thread, and the linker
 * has no threads -- but .tdata still has to sit inside a PT_LOAD, because the
 * loader reads a module's initialisation image out of its MAPPING at p_vaddr.
 * So `.tdata :text` below and `tls PT_TLS` here are both needed, and they are
 * answering different questions. */

SECTIONS {
    . = 0x40000000;

    .text : ALIGN(16) {
        *(.text.start)
        *(.text*)
        *(.rodata*)
        *(.data*)
        *(.got*)
        *(.plt*)
    } :text

    .dynsym   : ALIGN(8) { *(.dynsym) }   :text
    .dynstr   : ALIGN(8) { *(.dynstr) }   :text
    .hash     : ALIGN(8) { *(.hash) }     :text
    .gnu.hash : ALIGN(8) { *(.gnu.hash) } :text
    .dynamic  : ALIGN(8) { *(.dynamic) }  :dyn
    .rela.dyn : ALIGN(8) { *(.rela.dyn) } :text
    .rela.plt : ALIGN(8) { *(.rela.plt) } :text

    /* .tdata and .tbss, in the same segment.
     *
     * Not here at all in the first version of this script, and lld's complaint
     * was the honest one: "t_tls.o has an STT_TLS symbol but doesn't have a
     * PT_TLS segment". A section the script never mentions does not exist, so
     * the linker had nothing to build PT_TLS out of and the program would have
     * loaded with every __thread offset silently resolved against nothing.
     *
     * They go in the loaded segment rather than standing alone because the
     * loader reads a module's TLS initialisation image out of its MAPPING at
     * p_vaddr -- p_vaddr is an address, lld emits a real one, and the module is
     * already resident by then. A .tdata that had no PT_LOAD behind it would
     * have a p_vaddr pointing at nothing.
     *
     * .tbss is SHT_NOBITS and gets its own output section for that reason: lld
     * refuses a NOBITS input inside a PROGBITS output section. */
    .tdata : ALIGN(8) { *(.tdata*) } :tls
    .tbss  : ALIGN(8) { *(.tbss*) *(TBSS) } :tls

    .bss : ALIGN(4096) {
        *(.bss*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
