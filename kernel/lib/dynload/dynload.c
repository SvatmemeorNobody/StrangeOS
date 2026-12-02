#include "dynload.h"
#include "../console/fbcon.h"
#include "../dbg/dbg.h"
#include "../../exec/self.h"
#include "../../mem/paging.h"

 
_Static_assert(sizeof(Elf64_Ehdr) == 64, "Elf64_Ehdr layout");
_Static_assert(sizeof(Elf64_Phdr) == 56, "Elf64_Phdr layout");
_Static_assert(sizeof(Elf64_Dyn)  == 16, "Elf64_Dyn layout");
_Static_assert(sizeof(Elf64_Sym)  == 24, "Elf64_Sym layout");
_Static_assert(sizeof(Elf64_Rela) == 24, "Elf64_Rela layout");

static char g_err[96];
static unsigned g_loaded;

 
static DynLibRec g_dynlibs[DYN_MAX];
static int       g_dynlib_n;

 
#define SELF_EXP_MAX 4096
 
static UINT64 g_dyn_lo, g_dyn_hi;

static UINT8  g_exp_buf[SELF_EXP_MAX];
static UINT64 g_exp_len;
static UINT64 g_exp_count;
static UINT64 g_exp_strsz;

 
static UINT64 g_load_base;

 
static UINT64 rd64(const UINT8 *p) {
    UINT64 v = 0;
    for (int b = 0; b < 8; b++) v |= (UINT64)p[b] << (b * 8);
    return v;
}
static UINT32 rd32(const UINT8 *p) {
    UINT32 v = 0;
    for (int b = 0; b < 4; b++) v |= (UINT32)p[b] << (b * 8);
    return v;
}

 
static int magic_is(const UINT8 *p, const char *want, int n) {
    for (int i = 0; i < n; i++)
        if (p[i] != (UINT8)want[i]) return 0;
    return 1;
}

 
static void load_u64(const void *p, UINT64 *out) {
    const UINT8 *b = (const UINT8 *)p;
    UINT64 v = 0;
    for (int i = 0; i < 8; i++) v |= (UINT64)b[i] << (i * 8);
    *out = v;
}

static void fail(const char *what) {
     
    int i = 0;
    while (what[i] && i < (int)sizeof(g_err) - 1) { g_err[i] = what[i]; i++; }
    g_err[i] = 0;
}

static void fail2(const char *what, const char *detail, UINT64 name_len) {
    int i = 0;
    while (what[i] && i < (int)sizeof(g_err) - 16) { g_err[i] = what[i]; i++; }
     
    if (i > 0 && i < (int)sizeof(g_err) - 16 && g_err[i - 1] != ' ') {
        g_err[i] = ' '; i++;
    }
     
    int j = 0;
    while (j < (int)name_len && i < (int)sizeof(g_err) - 2 && detail[j]) {
        g_err[i] = detail[j]; i++; j++;
    }
    g_err[i] = 0;
}

 
static void fail_prefix(const char *what, UINT64 name_len) {
    char saved[sizeof(g_err)];
    int i = 0;
    while (g_err[i] && i < (int)sizeof(g_err) - 1) { saved[i] = g_err[i]; i++; }
    saved[i] = 0;

    fail(what);
    int o = 0;
    for (int k = 0; what[k] && o < (int)sizeof(g_err) - 2; k++) g_err[o++] = what[k];
    if (o > 0 && o < (int)sizeof(g_err) - 2 && g_err[o - 1] != ' ') g_err[o++] = ' ';
    for (int k = 0; k < i && o < (int)sizeof(g_err) - 1; k++) g_err[o++] = saved[k];
    g_err[o] = 0;
    (void)name_len;
}

const char *dyn_error(void) { return g_err; }
unsigned dyn_loaded_count(void) { return g_loaded; }

 
void dyn_register(UINT64 base, UINT64 symtab, UINT64 nsyms,
                  UINT64 strtab, UINT64 strsz) {
    for (int i = 0; i < g_dynlib_n; i++)
        if (g_dynlibs[i].base == base) return;
    if (g_dynlib_n >= DYN_MAX) {
        fail("too many dynlibs loaded");
        return;
    }
    g_dynlibs[g_dynlib_n].base   = base;
    g_dynlibs[g_dynlib_n].symtab = symtab;
    g_dynlibs[g_dynlib_n].nsyms  = nsyms;
    g_dynlibs[g_dynlib_n].strtab = strtab;
    g_dynlibs[g_dynlib_n].strsz  = strsz;
    g_dynlib_n++;
}

void dyn_range(UINT64 *base, UINT64 *limit) {
    if (base)  *base  = g_dyn_lo;
    if (limit) *limit = g_dyn_hi;
}

 
void dyn_forget_all(void) {
    g_dynlib_n  = 0;
    g_exp_len   = 0;
    g_exp_count = 0;
    g_exp_strsz = 0;
    g_load_base = 0;
    g_dyn_lo    = 0;
    g_dyn_hi    = 0;
}

 
static int dyn_name_eq(const char *want, UINT64 want_len,
                       const char *have, UINT64 have_len) {
    for (UINT64 i = 0; i < have_len; i++) {
        char c = have[i];
        if (c == 0) return want_len ? (i == want_len) : (want[i] == 0);
        if (want_len ? (i >= want_len || want[i] != c) : (want[i] != c)) return 0;
    }
    return 0;                               /* ran out of .dynstr, no NUL */
}

 
int dyn_resolve(const char *name, UINT64 name_len, UINT64 *out) {
     
    if (g_exp_len) {
        const UINT8 *names = g_exp_buf + SELF_EXP_HDR + g_exp_count * SELF_EXP_ENTRY;
        for (UINT64 k = 0; k < g_exp_count; k++) {
            const UINT8 *e = g_exp_buf + SELF_EXP_HDR + k * SELF_EXP_ENTRY;
            UINT32 noff = rd32(e + 8);
            if (noff >= g_exp_strsz) continue;
            if (dyn_name_eq(name, name_len, (const char *)(names + noff),
                            g_exp_strsz - noff)) {
                if (out) *out = g_load_base + rd64(e);
                return 1;
            }
        }
    }

    for (int i = 0; i < g_dynlib_n; i++) {
        DynLibRec *d = &g_dynlibs[i];
        if (!d->symtab || !d->strtab || !d->nsyms || !d->strsz) continue;
        const Elf64_Sym *s = (const Elf64_Sym *)(UINTN)d->symtab;
        for (UINT64 k = 1; k < d->nsyms; k++) {
            if (s[k].st_name >= d->strsz) continue;
            if ((s[k].st_info >> 4) == 0) continue;          /* STB_LOCAL */
            /* Skip IMPORTS. A symbol with st_shndx == SHN_UNDEF is one this
             * object does NOT define -- it is the very thing being resolved -- and
             * its st_value is 0, so returning d->base + 0 hands back the library's
             * own load address.
             *
             * This only bites once there is more than one library. With a single
             * library the program's own exports are searched first and win, so
             * the bogus hit never happens. Add a dependency -- libdyn_demo
             * importing from libdyn_base -- and the search reaches
             * libdyn_demo's table, finds its OWN undefined dyn_base_mul there
             * first, and returns 0x42000000. The first call into it jumped to the
             * start of the mapping, i.e. the ELF header, and took #PF with I/D
             * set on what looked like a permissions problem. */
            if (s[k].st_shndx == SHN_UNDEF) continue;
            if (dyn_name_eq(name, name_len,
                            (const char *)(UINTN)(d->strtab + s[k].st_name),
                            d->strsz - s[k].st_name)) {
                if (out) *out = d->base + s[k].st_value;
                return 1;
            }
        }
    }
    return 0;
}

UINT64 dyn_resolve_symbol(const char *name, UINT64 name_len) {
    UINT64 v = 0;
    return dyn_resolve(name, name_len, &v) ? v : 0;
}

 
void dyn_note_unresolved(const char *name, UINT64 len) {
    if (len > 40) len = 40;
    char b[48];
    int j = 0;
    while (j < (int)len && name[j] && j < 40) { b[j] = name[j]; j++; }
    b[j] = 0;
    dbg_note("dynload: unresolved \"%s\"", b);
}

 
#define DYN_FMT_SLOTS 4
static char g_fmt[DYN_FMT_SLOTS][24];
static int  g_fmt_next;

static char *dyn_fmt_slot(void) {
    char *p = g_fmt[g_fmt_next];
    g_fmt_next = (g_fmt_next + 1) % DYN_FMT_SLOTS;
    return p;
}

static char *dyn_hex_buf(UINT64 v) {
    char *b = dyn_fmt_slot();
    const char *hx = "0123456789abcdef";
    b[0] = '0'; b[1] = 'x';
    for (int i = 0; i < 16; i++)
        b[2 + i] = hx[(v >> (((UINT64)(15 - i)) * 4)) & 0xF];
    b[18] = 0;
    return b;
}

 
static char *dyn_num(UINT64 v) {
    char *b = dyn_fmt_slot();
    char tmp[24];
    int n = 0;
    if (!v) { b[0] = '0'; b[1] = 0; return b; }
    while (v && n < 20) { tmp[n++] = (char)('0' + (int)(v % 10)); v /= 10; }
    if (v) { b[0] = '.'; b[1] = '.'; b[2] = '.'; b[3] = 0; return b; }
    for (int i = 0; i < n; i++) b[i] = tmp[n - 1 - i];
    b[n] = 0;
    return b;
}

static void note_bad(const char *what) {
    dbg_note("dynload: %s", what);
}

 
 
#define DYN_BASE 0x40000000ULL
#define DYN_LIMIT 0x50000000ULL

 
static UINT64 g_dyn_next;
static void dyn_init(void) {
    if (g_dyn_next) return;
    g_dyn_next = 0x42000000ULL;       
}

 

 
typedef struct {
    UINT64 tls_off, tls_filesz, tls_memsz, tls_align, tls_size, gap;
} TlsInfo;

static int reloc_supported(UINT32 type) {
    return type == R_X86_64_NONE || type == R_X86_64_64
        || type == R_X86_64_GLOB_DAT || type == R_X86_64_JUMP_SLOT
        || type == R_X86_64_RELATIVE
        || type == R_X86_64_TPOFF32 || type == R_X86_64_TPOFF64;
}

 
static int apply_relocs(Elf64_Dyn *dyn, UINT64 bias,
                        const Elf64_Sym *symtab, const char *strtab, UINT64 strsz,
                        const TlsInfo *tls) {
    UINT64 rela   = 0, relasz = 0, jmprel = 0, pltrelsz = 0;
    UINT64 pltrel = DT_RELA;          /* RELA is the only form x86-64 emits */

    for (Elf64_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
        case DT_RELA:    rela   = d->d_val; break;
        case DT_RELASZ:  relasz = d->d_val; break;
        case DT_JMPREL:  jmprel = d->d_val; break;
        case DT_PLTRELSZ:pltrelsz = d->d_val; break;
        case DT_SYMTAB:    break;
        case DT_PLTREL:  pltrel = d->d_val; break;
        case DT_RELENT:
        case DT_RELSZ:
        case DT_REL:
             
            note_bad("REL-form relocations are not supported on x86-64");
            return DYN_EUNSUP;
        case DT_TLSMODID:
            /* Refused by name as well as by type, because a linker that emits
             * the tag is describing the descriptor model this loader does not
             * implement. Kept as a separate case so the log says WHICH model it
             * wanted rather than only "unsupported relocation". */
            note_bad("general-dynamic TLS (DT_TLSMODID) is not supported; "
                     "only local-exec (__thread in a -fno-pic object) is");
            return DYN_EUNSUP;
        case DT_IRELATIVE:
            note_bad("ifunc (IRELATIVE) is not supported yet");
            return DYN_EUNSUP;
        default: break;
        }
    }
    if (pltrel != DT_RELA) { note_bad("unexpected DT_PLTREL"); return DYN_EUNSUP; }

     
    for (int which = 0; which < 2; which++) {
        UINT64 off  = which ? jmprel : rela;
        UINT64 size = which ? pltrelsz : relasz;
        if (!off || !size) continue;

        Elf64_Rela *r = (Elf64_Rela *)(UINTN)(bias + off);
        UINTN n = (UINTN)(size / sizeof(Elf64_Rela));

        for (UINTN i = 0; i < n; i++) {
            UINT32 type = ELF_R_TYPE(r[i].r_info);
            UINT32 sidx = (UINT32)ELF_R_SYM(r[i].r_info);

            if (!reloc_supported(type)) {
                note_bad("unsupported relocation type");
                return DYN_EUNSUP;
            }

            UINT64 *where = (UINT64 *)(UINTN)(bias + r[i].r_offset);

            switch (type) {
            case R_X86_64_NONE:
                break;

            case R_X86_64_RELATIVE:
                 
                {
                    UINT64 v = bias + r[i].r_addend;
                    if (v < DYN_BASE || v >= DYN_LIMIT) {
                        note_bad("RELATIVE relocation out of window");
                        return DYN_EBADELF;
                    }
                    *where = v;
                }
                break;

            case R_X86_64_64:
            case R_X86_64_GLOB_DAT:
            case R_X86_64_JUMP_SLOT: {
                UINT64 sym = 0;
                if (sidx && symtab && strtab) {
                    const Elf64_Sym *s = &symtab[sidx];
                    if (s->st_name < strsz) {
                        const char *nm = strtab + s->st_name;
                        if (!dyn_resolve(nm, 0, &sym) && s->st_value)
                            sym = bias + s->st_value;
                    }
                }
                if (!sym) {
                    if (sidx && symtab && strtab) {
                        const Elf64_Sym *u = &symtab[sidx];
                        if (u->st_name < strsz) {
                             
                            dyn_note_unresolved(strtab + u->st_name,
                                                strsz - u->st_name);
                            fail2("unresolved: ", strtab + u->st_name,
                                  strsz - u->st_name);
                        }
                    }
                    note_bad("unresolved symbol in relocation");
                    return DYN_ERELOC;
                }
                *where = sym + r[i].r_addend;
                break;
            }

            case R_X86_64_TPOFF32:
            case R_X86_64_TPOFF64: {
                 
                if (!symtab || !tls || tls->tls_memsz == 0) {
                    note_bad("thread-local relocation with no TLS segment");
                    return DYN_EBADELF;
                }
                if (sidx == 0 || symtab[sidx].st_shndx != SHN_TLS) {
                    note_bad("thread-local relocation names a non-TLS symbol");
                    return DYN_EBADELF;
                }
                INT64 off = (INT64)symtab[sidx].st_value
                          + r[i].r_addend
                          - (INT64)(tls->gap + tls->tls_size);
                if (type == R_X86_64_TPOFF32)
                    *(UINT32 *)(UINTN)where = (UINT32)(INT32)off;
                else
                    *(UINT64 *)(UINTN)where = (UINT64)off;
                break;
            }

            case R_X86_64_TLSGD:
            case R_X86_64_DTPMOD64:
            case R_X86_64_DTPOFF64:
                note_bad("general-dynamic TLS needs __tls_get_addr and a DTV; "
                         "only local-exec is supported");
                return DYN_EUNSUP;

            default:
                note_bad("unhandled relocation");
                return DYN_EUNSUP;
            }
        }
    }
    return DYN_OK;
}

 
static int map_library(const UINT8 *elf, UINT64 elf_size, UINT64 *out_bias) {
    if (elf_size < sizeof(Elf64_Ehdr)) {
        fail("library smaller than an ELF header");
        return DYN_EBADELF;
    }

    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)(const void *)elf;

    if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L'  || eh->e_ident[3] != 'F') {
        fail("library is not an ELF");
        return DYN_EBADELF;
    }
    if (eh->e_type != ET_DYN) { fail("library is not ET_DYN"); return DYN_EBADELF; }
    if (eh->e_machine != EM_X86_64) { fail("library is not x86-64"); return DYN_EBADELF; }
    if (eh->e_phentsize != sizeof(Elf64_Phdr) || eh->e_phnum == 0) {
        fail("library program headers are malformed");
        return DYN_EBADELF;
    }
     
    if (eh->e_phoff > elf_size ||
        (eh->e_phnum - 1) > (elf_size - eh->e_phoff) / sizeof(Elf64_Phdr)) {
        fail("program header table outside the file");
        return DYN_EBADELF;
    }

    const Elf64_Phdr *ph =
        (const Elf64_Phdr *)(const void *)(elf + eh->e_phoff);

     
    UINT64 lo = ~0ULL, hi = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
         
        if (ph[i].p_memsz > DYN_LIMIT || ph[i].p_vaddr > DYN_LIMIT - ph[i].p_memsz) {
            fail("PT_LOAD segment outside the user window");
            return DYN_EBADELF;
        }
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    if (lo == ~0ULL) { fail("library has no PT_LOAD"); return DYN_EBADELF; }
    if (hi < lo) { fail("library segment span wraps"); return DYN_EBADELF; }

    UINT64 base = (g_dyn_next + 0x1FFFFFULL) & ~0x1FFFFFULL;
    UINT64 span = hi - lo;
    UINT64 end  = base + span;
    if (end > DYN_LIMIT || end < base) {
        fail("library does not fit the window");
        return DYN_ENOMEM;
    }

     
    extern void *s_mmap(void *addr, UINTN len, int prot, int flags);
    if (s_mmap((void *)(UINTN)base, (UINTN)span,
               PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS) == (void *)-1) {
        fail("mmap refused the library");
        return DYN_ENOMEM;
    }
    g_dyn_next = end;

     
    if (g_dyn_lo == 0 || base < g_dyn_lo) g_dyn_lo = base;
    if (end > g_dyn_hi)                  g_dyn_hi = end;

    UINT64 bias = base - lo;

    /* Pass 2: copy each segment's file bytes, zero its BSS tail, and give it the
     * permissions its own p_flags ask for.
     *
     * p_flags is honoured per segment rather than one prot for the whole library.
     * That matters and was wrong until the fault handler pointed at it: the
     * library is mapped RW and not executable, because s_mmap() has no way to
     * know which pages are code. Leaving every segment NX looked fine only
     * because s_mmap() used to apply its flags to the FIRST page of a mapping and
     * nowhere else, so the text pages kept the identity map's flags and stayed
     * executable by accident. With that fixed, every call into a library faulted
     * with #PF and I/D set -- an instruction fetch from a page the CPU read as
     * supervisor-only -- which points at permissions rather than at anything
     * about dynamic linking.
     *
     * PF_X clears NX; everything else sets it. A segment that is neither X nor W
     * still gets PTE_USER, because it has to stay readable.
     */
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_offset > elf_size || ph[i].p_filesz > elf_size - ph[i].p_offset) {
            fail("PT_LOAD extends past the file");
            return DYN_EBADELF;
        }
        UINT8 *dst = (UINT8 *)(UINTN)(bias + ph[i].p_vaddr);
        const UINT8 *src = elf + ph[i].p_offset;
        for (UINT64 k = 0; k < ph[i].p_filesz; k++) dst[k] = src[k];
        for (UINT64 k = ph[i].p_filesz; k < ph[i].p_memsz; k++) dst[k] = 0;

        UINT64 f = PTE_PRESENT | PTE_USER;
        if (ph[i].p_flags & PF_W) f |= PTE_WRITE;
        if (!(ph[i].p_flags & PF_X)) f |= PTE_NX;
        /* Applied over the segment's memsz, not filesz: p_memsz covers the BSS
         * tail this loop just zeroed, and that tail needs the segment's
         * permissions too or a library writing its own bss faults. */
        if (paging_set_range_flags(bias + ph[i].p_vaddr, ph[i].p_memsz, f) != 0) {
            fail("could not set permissions on a PT_LOAD segment");
            return DYN_ENOMEM;
        }
    }

    *out_bias = bias;
    return DYN_OK;
}

 
static const Elf64_Dyn *find_dynamic(UINT64 bias, const Elf64_Ehdr *eh,
                                     const Elf64_Phdr *ph) {
    for (UINT16 i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC)
            return (const Elf64_Dyn *)(const void *)(UINTN)(bias + ph[i].p_vaddr);
    return 0;
}

 
typedef struct {
    UINT64 symtab, strtab, strsz, syment;
    UINT64 relr, relrsz, relrent;
    UINT64 init, init_array, init_array_sz;
    UINT64 rela, relasz, relaent;
    UINT64 jmprel, pltrelsz, pltrel;
    UINT64 relacount;
    UINT64 present;             
} DynTags;

#define DYN_PRESENT(t) ((1ULL << ((t) & 63)))

 
/* PT_TLS, out of the program header table.
 *
 * p_vaddr is the address of the TLS block inside the module, so the loader can
 * read the initialisation image straight out of the mapping at bias + p_vaddr
 * rather than re-deriving it from .tdata's section header. It is NOT an offset
 * into the template: lld emits a real address here (0x2e90 for the demo library),
 * and treating it as an offset copies the wrong bytes.
 *
 * Refuses a segment whose p_memsz is smaller than its p_filesz, or whose
 * alignment is not a power of two. Both are corrupt, and both would otherwise
 * produce a block that is smaller than the data written into it. */
static void decode_tls(const Elf64_Ehdr *eh, const Elf64_Phdr *ph,
                       UINT64 bias, TlsInfo *out) {
    out->tls_off = out->tls_filesz = out->tls_memsz = out->tls_align = 0;
    out->tls_size = out->gap = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_TLS) continue;
        out->tls_off    = bias + ph[i].p_vaddr;
        out->tls_filesz = ph[i].p_filesz;
        out->tls_memsz  = ph[i].p_memsz;
        out->tls_align  = ph[i].p_align ? ph[i].p_align : 1;
        return;
    }
}

 
static UINT64 align_up(UINT64 v, UINT64 a) {
    if (a == 0) a = 1;
    return (v + a - 1) & ~(a - 1);
}

static void decode_dynamic(const Elf64_Dyn *dyn, UINT64 bias, DynTags *T) {
    T->symtab = T->strtab = T->strsz = 0;
    T->syment = sizeof(Elf64_Sym);
    T->relr = T->relrsz = T->relrent = 0;
    T->init = T->init_array = T->init_array_sz = 0;
    T->rela = T->relasz = T->relaent = 0;
    T->jmprel = T->pltrelsz = T->pltrel = DT_RELA;
    T->relacount = 0;
    T->present = 0;
    if (!dyn) return;

    for (const Elf64_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
         
        switch (d->d_tag) {
        case DT_SYMTAB: T->symtab = bias + d->d_val; T->present |= DYN_PRESENT(DT_SYMTAB); break;
        case DT_STRTAB: T->strtab = bias + d->d_val; T->present |= DYN_PRESENT(DT_STRTAB); break;
        case DT_STRSZ:  T->strsz  = d->d_val;       T->present |= DYN_PRESENT(DT_STRSZ);  break;
        case DT_SYMENT: T->syment = d->d_val;       T->present |= DYN_PRESENT(DT_SYMENT); break;

        case DT_INIT:         T->init         = d->d_val; T->present |= DYN_PRESENT(DT_INIT); break;
        case DT_INIT_ARRAY:   T->init_array   = d->d_val; T->present |= DYN_PRESENT(DT_INIT_ARRAY); break;
        case DT_INIT_ARRAYSZ: T->init_array_sz = d->d_val; T->present |= DYN_PRESENT(DT_INIT_ARRAYSZ); break;

        case DT_RELR:    T->relr    = d->d_val;        T->present |= DYN_PRESENT(DT_RELR); break;
        case DT_RELRSZ:  T->relrsz  = d->d_val;       T->present |= DYN_PRESENT(DT_RELRSZ); break;
        case DT_RELRENT: T->relrent = d->d_val;       T->present |= DYN_PRESENT(DT_RELRENT); break;

         
        case DT_RELA:    T->rela    = d->d_val;        T->present |= DYN_PRESENT(DT_RELA); break;
        case DT_RELASZ:  T->relasz  = d->d_val;       T->present |= DYN_PRESENT(DT_RELASZ); break;
        case DT_RELAENT: T->relaent = d->d_val;       T->present |= DYN_PRESENT(DT_RELAENT); break;
        case DT_JMPREL:  T->jmprel  = bias + d->d_val; T->present |= DYN_PRESENT(DT_JMPREL); break;
        case DT_PLTRELSZ:T->pltrelsz = d->d_val;      T->present |= DYN_PRESENT(DT_PLTRELSZ); break;
        case DT_PLTREL:  T->pltrel  = d->d_val;       T->present |= DYN_PRESENT(DT_PLTREL); break;
        case DT_RELACOUNT:T->relacount = d->d_val;     T->present |= DYN_PRESENT(DT_RELACOUNT); break;
        default: break;
        }
    }
}

 

/* Count .dynsym entries by walking to the terminator.
 *
 * There is no DT_NSYMCOUNT. DT_HASH's nchain carries it, but a library may have
 * no DT_HASH at all -- it may have DT_GNU_HASH, whose format has no count field
 * either -- so the count is found by walking.
 *
 * THE BOUND IS THE MAPPED SPAN, and getting that wrong was a real bug here. The
 * first version bounded the walk by DT_STRSZ, on the reasoning that a symbol's
 * st_name is an offset into .dynstr so .dynsym cannot be longer. That is simply
 * false: eight symbols with one-character names occupy 192 bytes of .dynsym and
 * 16 bytes of .dynstr. libdyn_demo.so has DT_STRSZ = 68, which permits THREE
 * entries, and it has eight -- so the library's own exports were cut off after
 * dyn_ping and dyn_bind() returned 0 for the rest, while the program still
 * resolved fine. The bound has to be whatever is actually mapped. */
static UINT64 count_syms(UINT64 symtab, UINT64 bias, UINT64 span, UINT64 syment) {
    if (!symtab || syment < sizeof(Elf64_Sym)) return 0;
    UINT64 sym_vaddr = symtab - bias;
    if (sym_vaddr >= span) return 0;
    const UINT8 *t = (const UINT8 *)(UINTN)symtab;
    UINT64 cap = (span - sym_vaddr) / syment;
    UINT64 n = 1;                       
    while (n < cap) {
        const Elf64_Sym *e =
            (const Elf64_Sym *)(const void *)(t + n * syment);
        if (e->st_name == 0 && e->st_value == 0 && e->st_info == 0) break;
        n++;
    }
    return n;
}

 
static int apply_relr(const UINT8 *relr, UINT64 relrsz, UINT64 relrent,
                      UINT64 bias, UINT64 span) {
     
    if (relrent && relrent != sizeof(UINT64)) {
        note_bad("unsupported DT_RELRENT");
        return DYN_EUNSUP;
    }
    if (relrsz % sizeof(UINT64)) {
        note_bad("DT_RELRSZ is not a multiple of 8");
        return DYN_EBADELF;
    }

    UINT64 base = 0;
    UINT64 n = relrsz / sizeof(UINT64);
    for (UINT64 i = 0; i < n; i++) {
        UINT64 entry = rd64(relr + i * sizeof(UINT64));

        if ((entry & 1) == 0) {
            if (entry >= span) {
                fail("RELATIVE relocation out of the library");
                return DYN_EBADELF;
            }
            UINT64 *where = (UINT64 *)(UINTN)(bias + entry);
            UINT64 v = *where + bias;
            if (v < DYN_BASE || v >= DYN_LIMIT) {
                fail("RELATIVE relocation out of window");
                return DYN_EBADELF;
            }
            *where = v;
            base = entry + 1;
        } else {
            for (int j = 1; j < 64; j++) {
                if (!((entry >> j) & 1)) continue;
                UINT64 off = base + (UINT64)j - 1;
                if (off >= span) {
                    fail("RELATIVE relocation out of the library");
                    return DYN_EBADELF;
                }
                UINT64 *where = (UINT64 *)(UINTN)(bias + off);
                UINT64 v = *where + bias;
                if (v < DYN_BASE || v >= DYN_LIMIT) {
                    fail("RELATIVE relocation out of window");
                    return DYN_EBADELF;
                }
                *where = v;
            }
            base += 63;
        }
    }
    return DYN_OK;
}

 
typedef struct {
    UINT64 bias;
    UINT64 span;
    TlsInfo tls;
    const UINT8 *elf;               
    UINT64 elf_size;
    const Elf64_Dyn *dyn;
     
    DynTags T;
    const char *name;              /* into the table's name blob */
} LoadedLib;

static int load_one(LoadedLib *L, const UINT8 *elf, UINT64 elf_size,
                    const char *name) {
    int rc = map_library(elf, elf_size, &L->bias);
    if (rc != DYN_OK) return rc;

    L->elf = elf;
    L->elf_size = elf_size;
    L->name = name;

     
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)(const void *)elf;
    const Elf64_Phdr *ph = (const Elf64_Phdr *)(const void *)(elf + eh->e_phoff);
    UINT64 lo = ~0ULL, hi = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    L->span = hi - lo;

    decode_tls(eh, ph, L->bias, &L->tls);

    L->dyn = find_dynamic(L->bias, eh, ph);

     
    decode_dynamic(L->dyn, L->bias, &L->T);

     
    dyn_register(L->bias, L->T.symtab,
                 count_syms(L->T.symtab, L->bias, L->span, L->T.syment),
                 L->T.strtab, L->T.strsz);
    return DYN_OK;
}

 
static int load_self(LoadedLib *L, const UINT8 *elf, UINT64 elf_size) {
    if (elf_size < sizeof(Elf64_Ehdr)) {
        fail("program is smaller than an ELF header");
        return DYN_EBADELF;
    }

     
    L->elf      = elf;
    L->elf_size = elf_size;
    L->name     = "(self)";

     
    const Elf64_Ehdr *eh = (const Elf64_Ehdr *)(const void *)elf;
    const Elf64_Phdr *ph =
        (const Elf64_Phdr *)(const void *)(elf + eh->e_phoff);
    UINT64 lo = ~0ULL, hi = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    if (lo == ~0ULL) { fail("program has no PT_LOAD"); return DYN_EBADELF; }
    L->span = hi - lo;

     
    L->bias = (lo <= g_load_base) ? (g_load_base - lo) : 0;

    decode_tls(eh, ph, L->bias, &L->tls);

    L->dyn = find_dynamic(L->bias, eh, ph);
    decode_dynamic(L->dyn, L->bias, &L->T);
    return DYN_OK;
}

 
static int lib_named(const LoadedLib *L, const char *want) {
    if (L->dyn && L->T.strtab) {
        for (const Elf64_Dyn *d = L->dyn; d->d_tag != DT_NULL; d++)
            if (d->d_tag == DT_SONAME && d->d_val < L->T.strsz &&
                dyn_name_eq(want, 0,
                            (const char *)(UINTN)(L->T.strtab + d->d_val),
                            L->T.strsz - d->d_val))
                return 1;
    }
     
    if (L->name) {
        UINT64 k = 0;
        while (L->name[k]) {
            if (want[k] != L->name[k]) return 0;
            k++;
        }
        return want[k] == 0;
    }
    return 0;
}

 
static int dependency_order(LoadedLib *L, unsigned n, unsigned *order) {
     
    static unsigned char mark[DYN_MAX];
    unsigned placed = 0;

    for (unsigned i = 0; i < n; i++) mark[i] = 0;

    while (placed < n) {
        int progress = 0;

        for (unsigned i = 0; i < n; i++) {
            if (mark[i]) continue;

             
            int ready = 1;
            if (L[i].dyn) {
                for (const Elf64_Dyn *d = L[i].dyn; d->d_tag != DT_NULL; d++) {
                    if (d->d_tag != DT_NEEDED) continue;
                    if (d->d_val >= L[i].T.strsz) continue;
                    const char *want =
                        (const char *)(UINTN)(L[i].T.strtab + d->d_val);
                    int found = 0;
                    for (unsigned k = 0; k < n && !found; k++)
                        if (k != i && mark[k] && lib_named(&L[k], want)) found = 1;
                    if (!found) {
                         
                        for (unsigned k = 0; k < n; k++)
                            if (k != i && lib_named(&L[k], want)) {
                                 
                                found = 1;
                                ready = 0;
                                break;
                            }
                        if (!found) {
                            dyn_note_unresolved(want, L[i].T.strsz - d->d_val);
                            fail2("no library named: ", want,
                                  L[i].T.strsz - d->d_val);
                            return DYN_EUNSUP;
                        }
                        break;
                    }
                }
            }

            if (!ready) continue;
            mark[i] = 1;
            order[placed++] = i;
            progress = 1;
        }

        if (!progress) {
             
            for (unsigned i = 0; i < n; i++)
                if (!mark[i]) {
                    fail2("circular DT_NEEDED involving: ",
                          L[i].name ? L[i].name : "?", 64);
                    return DYN_EBADELF;
                }
            break;
        }
    }
    return DYN_OK;
}

 
static int relocate_one(LoadedLib *L) {
    if (!L->dyn) return DYN_OK;         /* nothing to relocate */

     
    for (const Elf64_Dyn *d = L->dyn; d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_REL || d->d_tag == DT_RELSZ) {
            note_bad("REL-form relocations are not supported on x86-64");
            return DYN_EUNSUP;
        }
        if (d->d_tag == DT_TLSMODID || d->d_tag == DT_TLSDESC_PLT
            || d->d_tag == DT_TLSBLOCK) {
            note_bad("TLS is not supported yet");
            return DYN_EUNSUP;
        }
        if (d->d_tag == DT_TEXTREL) {
            note_bad("text relocations are not supported yet");
            return DYN_EUNSUP;
        }
         
    }

    int rc = apply_relocs((Elf64_Dyn *)(UINTN)L->dyn, L->bias,
                          (const Elf64_Sym *)(UINTN)L->T.symtab,
                          (const char *)(UINTN)L->T.strtab, L->T.strsz,
                          &L->tls);
    if (rc != DYN_OK) return rc;

     
    UINT64 relr = L->T.relr, relrsz = L->T.relrsz, relrent = L->T.relrent;    if (relr && relrsz) {
        if (relr >= L->span || relrsz > L->span - relr) {
            fail("DT_RELR table outside the library");
            return DYN_EBADELF;
        }
        rc = apply_relr((const UINT8 *)(UINTN)(L->bias + relr), relrsz,
                        relrent, L->bias, L->span);
        if (rc != DYN_OK) return rc;
    }

     

    return DYN_OK;
}

 

 
#define SELF_SYSV_ABI __attribute__((sysv_abi))

static int run_init(LoadedLib *L) {
    typedef void (SELF_SYSV_ABI *initfn)(void);

     
    if (((L->T.present & DYN_PRESENT(DT_INIT_ARRAY)) != 0)
        != ((L->T.present & DYN_PRESENT(DT_INIT_ARRAYSZ)) != 0)) {
        fail("DT_INIT_ARRAY without its size, or the reverse");
        return DYN_EBADELF;
    }

    if (L->T.init) {
        initfn f = (initfn)(UINTN)(L->bias + L->T.init);
        f();
    }
    if ((L->T.present & DYN_PRESENT(DT_INIT_ARRAY)) &&
        L->T.init_array && L->T.init_array_sz) {
         
        if (L->T.init_array >= L->span
            || L->T.init_array_sz > L->span - L->T.init_array
            || L->T.init_array_sz % sizeof(UINT64)) {
            fail("DT_INIT_ARRAY outside the library");
            return DYN_EBADELF;
        }
        UINT64 n = L->T.init_array_sz / sizeof(UINT64);
        for (UINT64 i = 0; i < n; i++) {
             
            UINT64 v = 0;
            load_u64((const void *)(UINTN)(L->bias + L->T.init_array
                                           + i * sizeof(UINT64)), &v);
            if (!v) continue;

            if (v < DYN_BASE || v >= DYN_LIMIT) {
                 
                fail("DT_INIT_ARRAY entry out of window");
                return DYN_EBADELF;
            }
            ((initfn)(UINTN)v)();
        }
    }
    return DYN_OK;
}

 

 
extern void  self_tls_set(UINT64 addr);
extern void *s_mmap(void *addr, UINTN len, int prot, int flags);

static int tls_layout(LoadedLib *L, unsigned n, UINT64 *out_total,
                      UINT64 *out_align) {
    UINT64 total = 0, align = 16;
    for (unsigned i = 0; i < n; i++) {
        TlsInfo *t = &L[i].tls;
        if (t->tls_memsz == 0) { t->tls_size = 0; t->gap = 0; continue; }
        if (t->tls_filesz > t->tls_memsz) { fail("PT_TLS p_filesz exceeds p_memsz"); return DYN_EBADELF; }
        if (t->tls_align & (t->tls_align - 1)) { fail("PT_TLS p_align is not a power of two"); return DYN_EBADELF; }
        if (t->tls_align > align) align = t->tls_align;
        t->tls_size = align_up(t->tls_memsz, t->tls_align);
        t->gap = total;
        total += t->tls_size;
    }
    *out_total = total;
    *out_align = align;
    return DYN_OK;
}

 
static int tls_alloc(LoadedLib *L, unsigned n, UINT64 total, UINT64 align,
                     UINT64 *out_fs) {
    if (total == 0) { self_tls_set(0); *out_fs = 0; return DYN_OK; }

     
    void *block = s_mmap(0, (UINTN)(total + align),
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS);
    if (block == (void *)-1) { fail("no room for the thread block"); return DYN_ENOMEM; }

    UINT64 top = align_up((UINT64)(UINTN)block + total, align);

    for (unsigned i = 0; i < n; i++) {
        TlsInfo *t = &L[i].tls;
        if (t->tls_memsz == 0) continue;
        UINT64 dst = top - t->gap - t->tls_size;
        /* Read the initialisation image from the MAPPING at p_vaddr, not from
         * the file: p_vaddr is an address (lld emits a real one -- 0x2e90 for the
         * demo library) and the module is already resident. */
        for (UINT64 k = 0; k < t->tls_filesz; k++)
            ((UINT8 *)(UINTN)dst)[k] = ((const UINT8 *)(UINTN)t->tls_off)[k];
        for (UINT64 k = t->tls_filesz; k < t->tls_memsz; k++)
            ((UINT8 *)(UINTN)dst)[k] = 0;
    }

    self_tls_set(top);
    *out_fs = top;
    return DYN_OK;
}

int dyn_load_all(const void *self_base_in, UINT64 self_size) {
    dyn_init();
    g_err[0] = 0;

    const UINT8 *self_base = (const UINT8 *)self_base_in;

     
    SelfHeaderV2 sh;
    for (UINTN i = 0; i < sizeof(sh); i++) ((UINT8 *)&sh)[i] = self_base[i];

    if (sh.version < SELF_V2) return DYN_ENOENT;

     
    if (sh.exp_off && sh.exp_size) {
        if (sh.exp_off < SELF_HDR_SIZE
            || sh.exp_size > SELF_EXP_MAX
            || sh.exp_off + sh.exp_size > self_size) {
            fail("export table outside the file");
            return DYN_EBADELF;
        }
        const UINT8 *eb = self_base + sh.exp_off;
         
    if (!magic_is(eb, SELF_EXP_MAGIC, 6)) {
            fail("export table magic wrong");
            return DYN_EBADELF;
        }
        UINT64 count = rd32(eb + 8), strsz = rd32(eb + 12);
         
        if (count > (SELF_EXP_MAX - SELF_EXP_HDR) / SELF_EXP_ENTRY
            || strsz > SELF_EXP_MAX
            || SELF_EXP_HDR + count * SELF_EXP_ENTRY + strsz > sh.exp_size) {
            fail("export table claims more than it holds");
            return DYN_EBADELF;
        }
        for (UINT64 i = 0; i < sh.exp_size; i++) g_exp_buf[i] = eb[i];
        g_exp_len   = sh.exp_size;
        g_exp_count = count;
        g_exp_strsz = strsz;
        fbcon_dbg("dynload: ");
        fbcon_dbg(dyn_num(count));
        fbcon_dbg(" export(s), load_base=");
        fbcon_dbg(dyn_hex_buf(sh.load_base));
        fbcon_dbg("\n");
    }

     
    g_load_base = sh.load_base;

    if (!sh.dyn_off || !sh.dyn_size) { g_loaded++; return DYN_OK; }

     
    if (sh.dyn_off < SELF_HDR_SIZE
        || sh.dyn_size < SELF_IB_HDR
        || sh.dyn_off + sh.dyn_size > self_size) {
        fail("library table outside the file");
        return DYN_EBADELF;
    }
    const UINT8 *tb = self_base + sh.dyn_off;
    if (!magic_is(tb, SELF_IB_MAGIC, 6)) {
        fail("library table magic wrong");
        return DYN_EBADELF;
    }
    UINT64 count = rd32(tb + 8), strsz = rd32(tb + 12);
    if (count > DYN_MAX
        || strsz > sh.dyn_size
        || SELF_IB_HDR + count * SELF_IB_ENTRY + strsz > sh.dyn_size) {
        fail("library table claims more than it holds");
        return DYN_EBADELF;
    }
    const UINT8 *tnames = tb + SELF_IB_HDR + count * SELF_IB_ENTRY;

     
     
    int  self_idx = -1;
    UINT64 self_off = 0, self_end = 0;
    for (UINT64 i = 0; i < count; i++) {
        UINT32 fl = rd32(tb + SELF_IB_HDR + i * SELF_IB_ENTRY + 12);
        if (!(fl & SELF_F_SELF)) continue;
        if (self_idx >= 0) { fail("two program entries in the library table"); return DYN_EBADELF; }
        self_idx  = (int)i;
        self_off  = rd64(tb + SELF_IB_HDR + i * SELF_IB_ENTRY);
        self_end  = (i + 1 < count)
                   ? rd64(tb + SELF_IB_HDR + (i + 1) * SELF_IB_ENTRY)
                   : self_size;
    }

    static LoadedLib L[DYN_MAX];
    unsigned nlib = 0;
    for (UINT64 i = 0; i < count; i++) {
        if ((int)i == self_idx) continue;
        UINT64 off  = rd64(tb + SELF_IB_HDR + i * SELF_IB_ENTRY);
        UINT32 noff = rd32(tb + SELF_IB_HDR + i * SELF_IB_ENTRY + 8);
        if (noff >= strsz) { fail("library name offset out of range"); return DYN_EBADELF; }
        /* Bound library i by the START of library i+1, and the last one by the
         * end of the file.
         *
         * The obvious bound -- dyn_off + dyn_size, i.e. the end of the TABLE --
         * is wrong, and was: the libraries do not live inside the table, they
         * follow it. Every entry then had zero bytes of extent and the load
         * failed with "library smaller than an ELF header", which points at the
         * library rather than at the arithmetic.
         *
         * Bounding by the next entry is what makes this a real limit. The table
         * lists the libraries in the order it stores them, so entry i+1's offset
         * is exactly where library i's bytes end, and a crafted entry claiming a
         * size that runs past it is caught instead of reading into the next
         * library's ELF header. */
        UINT64 lib_end = (i + 1 < count)
                       ? rd64(tb + SELF_IB_HDR + (i + 1) * SELF_IB_ENTRY)
                       : self_size;
        if (off < sh.dyn_off || lib_end > self_size || off > lib_end) {
            fail("library offset outside the file");
            return DYN_EBADELF;
        }
        UINT64 remaining = lib_end - off;
        int rc = load_one(&L[nlib], self_base + off, remaining, (const char *)(tnames + noff));
        if (rc != DYN_OK) return rc;
        nlib++;
        g_loaded++;
    }

     
    if (self_idx >= 0) {
         
        if (self_off < SELF_HDR_SIZE || self_end > self_size
            || self_off > self_end) {
            fail("program entry outside the file");
            return DYN_EBADELF;
        }
        int rc0 = load_self(&L[nlib], self_base + self_off, self_end - self_off);
        if (rc0 != DYN_OK) return rc0;
    }
    unsigned nmod = nlib + (self_idx >= 0 ? 1u : 0u);

    UINT64 tls_total = 0, tls_align = 16, fs_base = 0;
    int rc = tls_layout(L, nmod, &tls_total, &tls_align);
    if (rc != DYN_OK) return rc;
    rc = tls_alloc(L, nmod, tls_total, tls_align, &fs_base);
    if (rc != DYN_OK) return rc;

     
    unsigned order[DYN_MAX];
    rc = dependency_order(L, nlib, order);
    if (rc != DYN_OK) return rc;

    for (unsigned i = 0; i < nlib; i++) {
        rc = relocate_one(&L[order[i]]);
        if (rc != DYN_OK) {
            fail_prefix("while relocating:", 64);
            return rc;
        }
    }

     
    if (self_idx >= 0) {
        rc = relocate_one(&L[nlib]);
        if (rc != DYN_OK) {
            fail_prefix("while relocating the program:", 64);
            return rc;
        }
    }

     
    for (unsigned i = 0; i < nlib; i++) {
        rc = run_init(&L[order[i]]);
        if (rc != DYN_OK) {
            fail_prefix("while initialising:", 64);
            return rc;
        }
    }

     
    if (self_idx >= 0) {
        rc = run_init(&L[nlib]);
        if (rc != DYN_OK) {
            fail_prefix("while initialising the program:", 64);
            return rc;
        }
    }

    fbcon_dbg("dynload: ");
    fbcon_dbg(dyn_num(nlib));
    fbcon_dbg(" librar");
    fbcon_dbg(nlib == 1 ? "y" : "ies");
    fbcon_dbg(self_idx >= 0 ? " + program" : "");
    if (fs_base) {
        fbcon_dbg(", fs=");
        fbcon_dbg(dyn_hex_buf(fs_base));
    }
    fbcon_dbg("\n");
    return DYN_OK;
}