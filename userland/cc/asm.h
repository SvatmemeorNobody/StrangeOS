/* asm.h -- an x86-64 AT&T-syntax assembler, for the StrangeOS in-OS C compiler.
 *
 * WHAT THIS IS FOR
 *
 * The in-OS compiler runs inside StrangeOS and has to produce machine code
 * without a linker and without a host assembler.  This is the assembler: it
 * takes the AT&T assembly text that chibicc's code generator emits and turns
 * it into a flat image.
 *
 * It is deliberately NOT a general-purpose assembler.  The instruction and
 * directive sets are exactly the ones chibicc/codegen.c emits, plus the few
 * neighbours a hand-written kernel-side assembly file might want.  Anything
 * outside that set is a CLEAR ERROR, never a silently wrong encoding: an
 * assembler that emits plausible bytes for an instruction it does not
 * understand is worse than one that refuses, because the fault then appears
 * thousands of instructions later, at run time, with nothing in the log
 * pointing back at the assembler.
 *
 * THE FLAT IMAGE
 *
 * Three sections, three buffers:
 *
 *   .text   -> out->text      the code
 *   .data   -> out->data      initialised data (.rodata is merged into .data)
 *   .bss    -> out->bss_len    a SIZE; the contents are zero and are not stored
 *
 * They are laid out in ONE flat address space, in that order, because that is
 * what a StrangeOS .self is: one blob copied to one base address.  The
 * offsets the RIP-relative displacements were computed against are published
 * in out->data_offset and out->bss_offset, and THE DRIVER MUST USE THEM:
 *
 *   text at   0
 *   data at   out->data_offset   (>= text_len; the gap is zero padding)
 *   bss  at   out->bss_offset
 *
 * If the driver wants a different arrangement -- data page-aligned, say --
 * it must say so through asm_assemble_ex()'s AsmLayout, because the
 * displacements are baked into the bytes and cannot be moved afterwards.
 *
 * MEMORY
 *
 * There is no malloc.  The assembler owns a static arena and hands out
 * pointers into it; a second asm_assemble() call resets the arena and
 * invalidates the first call's results.  That is deliberate: the alternative
 * is a free() the host test would have to not link, and this assembler has to
 * run inside a .self program where there is no heap it can trust.
 *
 * ERRORS
 *
 * asm_assemble() returns 0 on success and non-zero on a parse or assemble
 * error, with a human-readable message (including the line number) in err.
 */

#ifndef CC_ASM_H
#define CC_ASM_H

typedef struct {
    unsigned char *text;      /* the code image */
    int            text_len;  /* its length in bytes */
    unsigned char *data;       
    int            data_len;  /* its length in bytes */
    int            bss_len;    
    int            entry_offset;   
    unsigned char *entry_name;     

     
    int            data_offset;   /* flat offset of .data */
    int            bss_offset;    /* flat offset of .bss */
} AsmImage;

 
typedef struct {
    long       text_base;
    long       data_base;
    long       bss_base;
    const char *entry_name;   
} AsmLayout;

 
int asm_assemble(const char *src, int src_len, AsmImage *out,
                 char *err, int err_cap);

 
int asm_assemble_ex(const char *src, int src_len, AsmImage *out,
                    char *err, int err_cap, const AsmLayout *lay);

#endif /* CC_ASM_H */
