#ifndef DYNLOAD_H
#define DYNLOAD_H

#include "../../lib/efi.h"

/* Dynamic linking for .self.
 *
 * A .self is a flat blob plus a header, and the loader in self.c copies one
 * linear text image into place. That covers a statically linked program and
 * nothing else: a shared object has several PT_LOAD segments at different
 * offsets with different permissions, a PLT/GOT that has to be filled in before
 * any of its cross-references work, and relocations whose values depend on where
 * the loader actually put it.
 *
 * This is that missing half. It is deliberately small and deliberately honest
 * about its limits -- see DYNLOAD_NOTES below, which is the part worth reading.
 *
 * The unit of loading is a *dynlib*: a whole ET_DYN ELF appended to the .self
 * after the text image, described by the header's dyn_* fields. Not a DT_NEEDED
 * graph -- there is no search path and no dependency resolution yet.
 */

 
 
 
#define SELF_IB_MAGIC   "SELFIB"
#define SELF_IB_HDR     16
#define SELF_IB_ENTRY   16

 
#define SELF_F_SELF      1

#define SELF_EXP_MAGIC  "SELFEXP"
#define SELF_EXP_HDR    16
#define SELF_EXP_ENTRY  16

/* How many dynlibs can be registered at once. One per .self is the real limit
 * today; this is a bound so a malformed image cannot walk off the array, not a
 * promise that more will work. */
#define DYN_MAX 8

#define DYN_OK          0
#define DYN_ENOENT     -1     /* no dynlib present */
#define DYN_EBADELF    -2     /* not ET_DYN, or truncated */
#define DYN_ENOMEM     -3      
#define DYN_EUNSUP     -4      
#define DYN_ERELOC     -5     /* a symbol we cannot resolve */

 

typedef struct {
    UINT8  e_ident[16];
    UINT16 e_type;
    UINT16 e_machine;
    UINT32 e_version;
    UINT64 e_entry;
    UINT64 e_phoff;
    UINT64 e_shoff;
    UINT32 e_flags;
    UINT16 e_ehsize;
    UINT16 e_phentsize;
    UINT16 e_phnum;
    UINT16 e_shentsize;
    UINT16 e_shnum;
    UINT16 e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    UINT32 p_type;
    UINT32 p_flags;
    UINT64 p_offset;
    UINT64 p_vaddr;
    UINT64 p_paddr;
    UINT64 p_filesz;
    UINT64 p_memsz;
    UINT64 p_align;
} Elf64_Phdr;

typedef struct {
    INT64  d_tag;
    UINT64 d_val;
} Elf64_Dyn;

typedef struct {
    UINT32 st_name;
    UINT8  st_info;
    UINT8  st_other;
    UINT16 st_shndx;
    UINT64 st_value;
    UINT64 st_size;
} Elf64_Sym;

typedef struct {
    UINT64 r_offset;
    UINT64 r_info;
    INT64  r_addend;
} Elf64_Rela;

 
#define ET_DYN      3
#define EM_X86_64   62

#define PT_LOAD     1
#define PT_DYNAMIC  2
#define PT_TLS      7

#define PF_X 1
#define PF_W 2
#define PF_R 4

#define DT_NULL      0
#define DT_NEEDED    1
#define DT_PLTRELSZ  2
#define DT_PLTGOT    3
#define DT_HASH      4
#define DT_STRTAB    5
#define DT_SYMTAB    6
#define DT_RELA      7
#define DT_RELASZ    8
#define DT_RELAENT   9
#define DT_STRSZ     10
#define DT_SYMENT    11
#define DT_INIT      12
#define DT_FINI      13
#define DT_INIT_ARRAY   25
#define DT_FINI_ARRAY   26
#define DT_INIT_ARRAYSZ 27
#define DT_FINI_ARRAYSZ 28
#define DT_REL       17
#define DT_RELSZ     18
#define DT_RELENT    19
#define DT_PLTREL    20
#define DT_TEXTREL   22
 
#define DT_RELRSZ    35
#define DT_RELACOUNT 0x6ffffff9
#define DT_RELR      36
#define DT_RELRENT   37
#define DT_SONAME    14
#define DT_JMPREL    23
#define DT_TLSMODID  34
#define DT_IRELATIVE 41
#define DT_TLSDESC   0x7016
#define DT_TLSDESC_PLT 0x7017
#define DT_TLSBLOCK  0x7018

#define R_X86_64_NONE      0
#define R_X86_64_64        1
#define R_X86_64_GLOB_DAT  6
#define R_X86_64_JUMP_SLOT 7
#define R_X86_64_RELATIVE  8
#define R_X86_64_IRELATIVE 37

/* The thread-local relocation types, and the one distinction that matters here.
 *
 * LOCAL-EXEC (R_X86_64_TPOFF32 / TPOFF64) needs nothing but the thread pointer:
 * the variable's offset from FS is a link-time constant, because the module is
 * known to be in the initial thread at load time. It is what clang emits for a
 * -fno-pic object, which is every ordinary program in this tree because CFLAGS
 * carries -fno-pic -fno-pie. This loader does it.
 *
 * GENERAL-DYNAMIC (R_X86_64_TLSGD, and the DTPMOD64/DTPOFF64 pair that fills a
 * TLS descriptor) calls __tls_get_addr with a {module, offset} pair and needs a
 * dynamic thread vector to look the module up in. That is a different model and
 * it is refused -- by TYPE, not by tag.
 *
 * WHICH IS THE POINT: the old refusal tested DT_TLSMODID and DT_TLSDESC, and
 * lld emits NEITHER for a -fPIC module with __thread. It emits DTPMOD64 and
 * DTPOFF64 in .rela.dyn and an undefined reference to __tls_get_addr. So tagging
 * by DT_ would have refused a library this loader can actually run, and accepted
 * one it cannot. The types are what actually appear in the relocation table. */
#define R_X86_64_DTPMOD64   16
#define R_X86_64_DTPOFF64   17
#define R_X86_64_TLSGD      19
#define R_X86_64_TLSLD      20
#define R_X86_64_TPOFF32    23
#define R_X86_64_TPOFF64    24

 
 
#define SHN_UNDEF 0
#define SHN_ABS   0xFFF1
#define SHN_TLS   11

#define ELF_R_SYM(info)  ((UINT32)((info) >> 32))
#define ELF_R_TYPE(info) ((UINT32)((info) & 0xFFFFFFFFULL))

 
typedef struct {
    UINT64 base;     
    UINT64 symtab;
    UINT64 nsyms;
    UINT64 strtab;
    UINT64 strsz;
} DynLibRec;

 
void dyn_register(UINT64 base, UINT64 symtab, UINT64 nsyms,
                  UINT64 strtab, UINT64 strsz);

 
const char *dyn_error(void);

 
unsigned dyn_loaded_count(void);

 
int dyn_load_all(const void *self_base, UINT64 self_size);

 
int  dyn_resolve(const char *name, UINT64 name_len, UINT64 *out);

 
UINT64 dyn_resolve_symbol(const char *name, UINT64 name_len);

 
void dyn_note_unresolved(const char *name, UINT64 name_len);

 
void dyn_range(UINT64 *base, UINT64 *limit);

 
void dyn_forget_all(void);

 

#endif