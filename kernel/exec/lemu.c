#include "lemu.h"
#include "../kernel.h"
#include "../lib/console/fbcon.h"
#include "../lib/libc/string.h"
#include "../fs/fat32.h"
#include "../mem/heap.h"
#include "../mem/paging.h"
#include "../lib/sysconfig/sysconf.h"
#include "self.h"
#include "../lib/x11/x11.h"

extern int self_exec_loaded(UINT64 entry, UINT64 img_base, UINT64 img_limit, UINT64 stk_base, UINT64 stk_limit, int argc_hint);
extern void x11_set_blocking(int on);
extern void x11_reset(void);
#include "../sched/thread.h"

extern Fat32 *g_root_fs;
extern void self_syscall_entry(void);
extern void self_lemu_set_exe(const char *p);

static volatile int g_lemu_running = 0;
int lemu_is_running(void){ return g_lemu_running; }
typedef struct { UINT64 entry, lo, hi, stk_base, stk_limit; char name[64]; } LemuCtx;
static LemuCtx g_lemu_ctx;

#define EI_NIDENT 16
#define PT_LOAD   1
#define PT_INTERP 3
#define ET_EXEC   2
#define ET_DYN    3
#define EM_X86_64 62

typedef struct {
    unsigned char e_ident[EI_NIDENT];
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

#define PF_X 1
#define PF_W 2
#define PF_R 4

static void dbg(const char *s) { fbcon_dbg(s); }
static void scopy(char *d, const char *s, int n){int i=0; if(n<=0)return; if(!s){d[0]=0;return;} while(s[i]&&i<n-1){d[i]=s[i];i++;} d[i]=0;}

static void lemu_thread(void *arg){
    LemuCtx *ctx = (LemuCtx*)arg;
    dbg("lemu: thread start\n");
    x11_reset();
    x11_set_blocking(0);
    int rc = self_exec_loaded(ctx->entry, ctx->lo, ctx->hi, ctx->stk_base, ctx->stk_limit, 0);
    (void)rc;
    x11_set_blocking(0);
    x11_reset();
    dbg("lemu: thread done\n");
    g_lemu_running = 0;
}

#define PT_DYNAMIC 2
#define DT_RELA 7
#define DT_RELASZ 8
#define DT_RELAENT 9
#define DT_RELR 36
#define DT_RELRSZ 35
#define DT_RELRENT 37
#define R_X86_64_RELATIVE 8
#define R_X86_64_IRELATIVE 37

static void lemu_apply_relocs(UINT8 *buf, UINT32 sz, UINT64 base) {
    if (!buf || sz < sizeof(Elf64_Ehdr)) return;
    Elf64_Ehdr *eh = (Elf64_Ehdr*)buf;
    if (eh->e_phoff + (UINT64)eh->e_phnum * eh->e_phentsize > sz) return;
    Elf64_Phdr *phdr = (Elf64_Phdr*)(buf + eh->e_phoff);
    UINT64 rela=0, relasz=0, relaent=24, relr=0, relrsz=0, relrent=8;
    for (int i=0;i<eh->e_phnum;i++){
        Elf64_Phdr *ph = &phdr[i];
        if (ph->p_type != PT_DYNAMIC) continue;
        UINT64 off = ph->p_offset;
        UINT64 dsz = ph->p_filesz;
        if (off + dsz > sz) break;
        for (UINT64 o=0; o+16 <= dsz; o+=16) {
            UINT64 tag = *(UINT64*)(buf + off + o);
            UINT64 val = *(UINT64*)(buf + off + o + 8);
            if (tag == DT_RELA) rela = val;
            else if (tag == DT_RELASZ) relasz = val;
            else if (tag == DT_RELAENT) relaent = val;
            else if (tag == DT_RELR) relr = val;
            else if (tag == DT_RELRSZ) relrsz = val;
            else if (tag == DT_RELRENT) relrent = val;
            else if (tag == 0) break;
        }
    }
    /* RELA */
    if (rela && relasz && relaent) {
        /* find file offset for rela vaddr */
        UINT64 rela_off = 0;
        for (int i=0;i<eh->e_phnum;i++){
            Elf64_Phdr *ph=&phdr[i]; if(ph->p_type!=PT_LOAD) continue;
            if (rela >= ph->p_vaddr && rela < ph->p_vaddr + ph->p_filesz) { rela_off = ph->p_offset + (rela - ph->p_vaddr); break; }
        }
        if (rela_off && rela_off + relasz <= sz) {
            for (UINT64 o=0; o + relaent <= relasz; o += relaent) {
                UINT64 *r = (UINT64*)(buf + rela_off + o);
                UINT64 r_offset = r[0];
                UINT64 r_info = r[1];
                UINT64 r_addend = r[2];
                UINT32 r_type = (UINT32)(r_info & 0xffffffffu);
                UINT64 *where = (UINT64*)(UINTN)(base + r_offset);
                if (r_type == R_X86_64_RELATIVE) {
                    *where = base + r_addend;
                } else if (r_type == R_X86_64_IRELATIVE) {
                    UINT64 (*fn)(void) = (UINT64 (*)(void))(UINTN)(base + r_addend);
                    *where = fn();
                }
            }
        }
    }
    /* RELR */
    if (relr && relrsz && relrent) {
        UINT64 relr_off = 0;
        for (int i=0;i<eh->e_phnum;i++){
            Elf64_Phdr *ph=&phdr[i]; if(ph->p_type!=PT_LOAD) continue;
            if (relr >= ph->p_vaddr && relr < ph->p_vaddr + ph->p_filesz) { relr_off = ph->p_offset + (relr - ph->p_vaddr); break; }
        }
        if (relr_off && relr_off + relrsz <= sz) {
            UINT64 where_addr = 0;
            UINTN count = (UINTN)(relrsz / relrent);
            for (UINTN i=0;i<count;i++){
                UINT64 entry = *(UINT64*)(buf + relr_off + i*relrent);
                if ((entry & 1) == 0) {
                    where_addr = base + entry;
                    *(UINT64*)(UINTN)where_addr += base;
                    where_addr += 8;
                } else {
                    UINT64 bitmap = entry >> 1;
                    for (int bit=0; bit<63; bit++, bitmap >>= 1) {
                        if (bitmap & 1) {
                            UINT64 *w = (UINT64*)(UINTN)(where_addr + (UINT64)bit * 8);
                            *w += base;
                        }
                    }
                    where_addr += 63 * 8;
                }
            }
        }
    }
}

static int path_starts(const char *p, const char *pre) {
    while (*pre) { if (!*p) return 0; char a=*p++, b=*pre++; if(a>='a'&&a<='z') a-=32; if(b>='a'&&b<='z') b-=32; if(a!=b) return 0; }
    return 1;
}

static UINT8 *lemu_read_file(const char *path, UINT32 *out_sz, char *leaf_out, int leafsz) {
    if (out_sz) *out_sz = 0;
    if (leaf_out && leafsz>0) leaf_out[0]=0;
    if (!g_root_fs) { dbg("lemu: no fs\n"); return 0; }
    UINT32 dir = g_root_fs->root_cluster;
    const char *name = path;
    if (*name == '/') name++;
    char part[64]; int pi = 0;
    const char *p = name;
    UINT32 cur = dir;
    char last[64]; last[0]=0;
    while (*p) {
        pi = 0;
        while (*p && *p != '/' && pi < 63) part[pi++] = *p++;
        part[pi] = 0;
        if (*p == '/') {
            UINT32 c = fat32_lookup(g_root_fs, cur, part);
            if (!c) return 0;
            cur = c; p++;
        } else {
            scopy(last, part, 64);
            break;
        }
    }
    if (!last[0]) return 0;
    if (leaf_out && leafsz>0) scopy(leaf_out, last, leafsz);
    Fat32Entry *ents = (Fat32Entry *)kmalloc(sizeof(Fat32Entry) * 128);
    if (!ents) return 0;
    int n = fat32_list(g_root_fs, cur, ents, 128);
    UINT32 sz = 0; UINT32 fc=0; int found = 0;
    for (int i = 0; i < n; i++) {
        const char *a=ents[i].name, *b=last; int ok=1;
        while (*a && *b) { char ca=*a, cb=*b; if(ca>='a'&&ca<='z') ca-=32; if(cb>='a'&&cb<='z') cb-=32; if(ca!=cb){ok=0;break;} a++; b++; }
        if (ok && *a==0 && *b==0) { sz = ents[i].size; fc = ents[i].first_cluster; found=1; break; }
    }
    if (!found) {
        /* fallback */
        fc = fat32_lookup(g_root_fs, cur, last);
        if (fc) { found = 1; sz = 16*1024*1024; }
    }
    kfree(ents);
    if (!found || sz == 0 || sz > 16*1024*1024) return 0;
    UINT8 *buf = (UINT8 *)kmalloc(sz);
    if (!buf) return 0;
    UINTN rd = 0;
    if (fat32_read_file(g_root_fs, fc, sz, buf, sz, &rd) != 0 || rd < sizeof(Elf64_Ehdr)) { kfree(buf); return 0; }
    if (out_sz) *out_sz = (UINT32)rd;
    return buf;
}
static int lemu_load_elf(UINT8 *buf, UINTN rd, UINT64 base_bias, UINT64 *out_entry, UINT64 *out_lo, UINT64 *out_hi,
                         UINT64 *out_phdr_vaddr, UINT16 *out_phent, UINT16 *out_phnum, char *interp_out, int interp_sz) {
    if (interp_out && interp_sz>0) interp_out[0]=0;
    Elf64_Ehdr *eh = (Elf64_Ehdr *)buf;
    if (!(eh->e_ident[0]==0x7f && eh->e_ident[1]=='E' && eh->e_ident[2]=='L' && eh->e_ident[3]=='F')) return -1;
    if (eh->e_ident[4] != 2 || eh->e_machine != EM_X86_64) return -2;
    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN) return -3;
    if (eh->e_phoff + (UINT64)eh->e_phnum * eh->e_phentsize > rd) return -4;
    UINT64 base = 0;
    if (eh->e_type == ET_DYN) base = base_bias;
    UINT64 lo = ~0ULL, hi = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        Elf64_Phdr *ph = (Elf64_Phdr *)(buf + eh->e_phoff + (UINT64)i * eh->e_phentsize);
        if (ph->p_type == PT_INTERP && interp_out && interp_sz>0) {
            int n = (int)ph->p_filesz; if (n > interp_sz-1) n = interp_sz-1;
            if (n > 0 && ph->p_offset + (UINT64)n <= rd) { for(int k=0;k<n;k++){ interp_out[k]=(char)buf[ph->p_offset+k]; if(interp_out[k]==0){n=k;break;} } interp_out[n]=0; }
        }
        if (ph->p_type != PT_LOAD) continue;
        UINT64 va = ph->p_vaddr + base;
        UINT64 vend = va + ph->p_memsz;
        if (vend < va || ph->p_filesz > ph->p_memsz) return -5;
        if (va < 0x100000ULL || vend > 0x50000000ULL) return -6;
        UINT8 *dst = (UINT8 *)(UINTN)va;
        if (ph->p_filesz) memcpy(dst, buf + ph->p_offset, (size_t)ph->p_filesz);
        if (ph->p_memsz > ph->p_filesz) memset(dst + ph->p_filesz, 0, (size_t)(ph->p_memsz - ph->p_filesz));
        {
            UINT64 pstart = va & ~0xFFFULL;
            UINT64 pend = (vend + 0xFFFULL) & ~0xFFFULL;
            UINTN plen = (UINTN)(pend - pstart);
            paging_make_user(pstart, plen);
            UINT64 flags = PTE_USER;
            if (ph->p_flags & 2) flags |= PTE_WRITE; /* PF_W */
            if (!(ph->p_flags & 1)) flags |= PTE_NX; /* no PF_X -> NX */
            paging_set_range_flags(pstart, plen, flags);
        }
        if (va < lo) lo = va;
        if (vend > hi) hi = vend;
    }
    if (lo == ~0ULL) return -7;
    if (out_entry) *out_entry = eh->e_entry + base;
    if (out_lo) *out_lo = lo;
    if (out_hi) *out_hi = hi;
    if (out_phdr_vaddr) *out_phdr_vaddr = base + eh->e_phoff;
    if (out_phent) *out_phent = eh->e_phentsize;
    if (out_phnum) *out_phnum = eh->e_phnum;
    /* better phdr vaddr: find segment containing phoff */
    if (out_phdr_vaddr) {
        UINT64 phv = base + eh->e_phoff;
        for (UINT16 i = 0; i < eh->e_phnum; i++) {
            Elf64_Phdr *ph = (Elf64_Phdr *)(buf + eh->e_phoff + (UINT64)i * eh->e_phentsize);
            if (ph->p_type != PT_LOAD) continue;
            if (eh->e_phoff >= ph->p_offset && eh->e_phoff < ph->p_offset + ph->p_filesz) { phv = base + ph->p_vaddr + (eh->e_phoff - ph->p_offset); break; }
        }
        *out_phdr_vaddr = phv;
    }
    return 0;
}

typedef struct { UINT64 d_tag; UINT64 d_val; } Elf64_Dyn;
#define DT_NULL    0
#define DT_NEEDED  1
#define DT_STRTAB  5
#define DT_STRSZ   10

int lemu_scan_needed(const char *path, char (*out)[64], int max, char *interp, int interp_sz)
{
    if (interp && interp_sz > 0) interp[0] = 0;
    if (out && max > 0) out[0][0] = 0;
    if (!path || !*path) return -1;
    UINT32 sz = 0;
    UINT8 *buf = lemu_read_file(path, &sz, 0, 0);
    if (!buf || sz < sizeof(Elf64_Ehdr)) { if (buf) kfree(buf); return -1; }
    Elf64_Ehdr *eh = (Elf64_Ehdr *)buf;
    if (!(eh->e_ident[0]==0x7f && eh->e_ident[1]=='E' && eh->e_ident[2]=='L' && eh->e_ident[3]=='F') || eh->e_ident[4]!=2 || eh->e_machine!=EM_X86_64) { kfree(buf); return -1; }
    if (eh->e_phoff + (UINT64)eh->e_phnum * eh->e_phentsize > sz) { kfree(buf); return -1; }

    /* PT_INTERP */
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        Elf64_Phdr *ph = (Elf64_Phdr *)(buf + eh->e_phoff + (UINT64)i * eh->e_phentsize);
        if (ph->p_type == PT_INTERP && interp && interp_sz > 0) {
            int n = (int)ph->p_filesz; if (n > interp_sz - 1) n = interp_sz - 1;
            if (n > 0 && ph->p_offset + (UINT64)n <= sz) {
                for (int k=0;k<n;k++){ interp[k]=(char)buf[ph->p_offset+k]; if(interp[k]==0){n=k;break;} }
                interp[n]=0;
            }
        }
    }

    /* find PT_DYNAMIC and map via PT_LOAD */
    UINT64 dyn_off=0, dyn_sz=0; int has_dyn=0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        Elf64_Phdr *ph = (Elf64_Phdr *)(buf + eh->e_phoff + (UINT64)i * eh->e_phentsize);
        if (ph->p_type == 2 /* PT_DYNAMIC */) { has_dyn=1; dyn_off=ph->p_offset; dyn_sz=ph->p_filesz; break; }
    }
    int count = 0;
    if (!has_dyn || dyn_sz < sizeof(Elf64_Dyn)) { kfree(buf); return 0; }

    /* locate STRTAB/STRSZ */
    UINT64 strtab_va=0, strsz=0; int has_strtab=0;
    for (UINT64 off = dyn_off; off + sizeof(Elf64_Dyn) <= dyn_off + dyn_sz && off + sizeof(Elf64_Dyn) <= sz; off += sizeof(Elf64_Dyn)) {
        Elf64_Dyn *d = (Elf64_Dyn *)(buf + off);
        if (d->d_tag == DT_NULL) break;
        if (d->d_tag == DT_STRTAB) { strtab_va = d->d_val; has_strtab=1; }
        if (d->d_tag == DT_STRSZ) strsz = d->d_val;
    }
    if (!has_strtab || strsz == 0) { kfree(buf); return 0; }

    /* map strtab VA -> file offset via PT_LOAD */
    UINT64 strtab_off = 0; int found_str = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        Elf64_Phdr *ph = (Elf64_Phdr *)(buf + eh->e_phoff + (UINT64)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD) continue;
        UINT64 va = ph->p_vaddr;
        UINT64 vend = va + ph->p_filesz;
        if (strtab_va >= va && strtab_va < vend) { strtab_off = ph->p_offset + (strtab_va - va); found_str = 1; break; }
    }
    if (!found_str || strtab_off >= sz) { kfree(buf); return 0; }
    if (strtab_off + strsz > sz) strsz = sz - strtab_off;

    for (UINT64 off = dyn_off; off + sizeof(Elf64_Dyn) <= dyn_off + dyn_sz && off + sizeof(Elf64_Dyn) <= sz; off += sizeof(Elf64_Dyn)) {
        Elf64_Dyn *d = (Elf64_Dyn *)(buf + off);
        if (d->d_tag == DT_NULL) break;
        if (d->d_tag == DT_NEEDED) {
            UINT64 so = strtab_off + d->d_val;
            if (so >= strtab_off + strsz || so >= sz) continue;
            if (count < max && out) {
                int n=0; while (so + (UINT64)n < strtab_off + strsz && so + (UINT64)n < sz && n < 63) {
                    char c = (char)buf[so + (UINT64)n]; if (!c) break; out[count][n++] = c;
                }
                out[count][n]=0;
                if (n > 0) count++;
            } else if (count < max) count++;
        }
    }
    kfree(buf);
    return count;
}

static int lemu_path_allowed(const char *path) {
    /* conservative: disallow empty and obvious kernel paths */
    if (!path || !*path) return 0;
    if (path_starts(path, "/EFI/") || path_starts(path, "/KERNEL") || path_starts(path, "/BOOT") || path_starts(path, "/SYSCONF.CFG")) return 0;
    return 1;
}

int lemu_run_args(const char *path, int argc, const char **argv) {
    if (!path || !*path) return -1;
    if (!g_root_fs) { dbg("lemu: no fs\n"); return -1; }
    char remap[160];
    int mode = 2;
    const char *orig_path = path;
    if (mode == 0) {
        if (!lemu_path_allowed(path)) { dbg("lemu: protected path\n"); return -1; }
    }

    char last[64]; last[0]=0;
    UINT32 sz = 0;
    UINT8 *buf = lemu_read_file(path, &sz, last, sizeof(last));
    if (!buf && (mode == 2 || mode == 1) && !path_starts(path, "/LAYERS/LEMU/")) {
        /* try mapped into /LAYERS/LEMU */
        const char *p = path; while (*p == '/') p++;
        int i=0; const char *pre="/LAYERS/LEMU/"; while(pre[i]&&i<159){remap[i]=pre[i];i++;}
        int j=0; while(p[j] && i<159){remap[i++]=p[j++];} remap[i]=0;
        path = remap;
        buf = lemu_read_file(path, &sz, last, sizeof(last));
    }
    if (!buf && mode == 1) {
        /* sandbox: also try leaf name under /LAYERS/LEMU */
        const char *leaf = orig_path;
        for (const char *q=orig_path; *q; q++) if (*q=='/') leaf=q+1;
        int i=0; const char *pre="/LAYERS/LEMU/"; while(pre[i]&&i<159){remap[i]=pre[i];i++;}
        int j=0; while(leaf[j]&&i<159){remap[i++]=leaf[j++];} remap[i]=0;
        path = remap;
        buf = lemu_read_file(path, &sz, last, sizeof(last));
    }
    if (!buf) { dbg("lemu: file not found/read fail\n"); return -1; }
    if (sz < sizeof(Elf64_Ehdr)) { kfree(buf); dbg("lemu: file too small\n"); return -1; }

    Elf64_Ehdr *eh = (Elf64_Ehdr *)buf;
    if (!(eh->e_ident[0]==0x7f && eh->e_ident[1]=='E' && eh->e_ident[2]=='L' && eh->e_ident[3]=='F')) {
        kfree(buf); dbg("lemu: bad ELF magic\n"); return -1;
    }
    if (eh->e_ident[4] != 2 || eh->e_machine != EM_X86_64) {
        kfree(buf); dbg("lemu: not ELF64 x86_64\n"); return -1;
    }
    if (eh->e_type != ET_EXEC && eh->e_type != ET_DYN) {
        kfree(buf); dbg("lemu: unsupported ELF type\n"); return -1;
    }

    char interp[128]; interp[0]=0;
    UINT64 entry=0, lo=~0ULL, hi=0, main_phdr=0; UINT16 main_phent=0, main_phnum=0;
    int lrc = lemu_load_elf(buf, sz, 0x20000000ULL, &entry, &lo, &hi, &main_phdr, &main_phent, &main_phnum, interp, sizeof(interp));
    if (lrc != 0) { kfree(buf); dbg("lemu: ELF load failed\n"); return -1; }
    UINT64 main_entry = entry;

    UINT64 interp_base = 0;
    if (interp[0]) {
        /* dynamic ELF: load interpreter from /LAYERS/LEMU when in FULL/SANDBOX */
        char ipath[160]; ipath[0]=0;
        const char *ip = interp;
        if (mode == 2 || mode == 1) {
            const char *pfx = "/LAYERS/LEMU"; int i=0; while(pfx[i] && i<150){ipath[i]=pfx[i]; i++;}
            const char *q = ip; while(*q=='/') q++; if(i<159) ipath[i++]='/'; while(*q && i<159) ipath[i++]=*q++; ipath[i]=0;
            ip = ipath;
        }
        dbg("lemu: interp "); dbg(ip); dbg("\n");
        UINT32 isz=0; UINT8 *ibuf = lemu_read_file(ip, &isz, 0, 0);
        if (!ibuf) { kfree(buf); dbg("lemu: interpreter not found (put in /LAYERS/LEMU)\n"); return -1; }
        UINT64 ientry=0, ilo=~0ULL, ihi=0, iphdr=0; UINT16 iphent=0, iphnum=0;
        interp_base = 0x30000000ULL;
        int irc = lemu_load_elf(ibuf, isz, interp_base, &ientry, &ilo, &ihi, &iphdr, &iphent, &iphnum, 0, 0);
        /* Interpreter self-relocates; don't pre-apply. */
        kfree(ibuf);
        if (irc != 0) { kfree(buf); dbg("lemu: interpreter load failed\n"); return -1; }
        entry = ientry;
        if (ilo < lo) lo = ilo;
        if (ihi > hi) hi = ihi;
        /* keep main_entry/main_phdr for auxv */
    }
    /* Main program is relocated by the interpreter; don't pre-apply. */
    kfree(buf);

    if (lo == ~0ULL) { dbg("lemu: no PT_LOAD\n"); return -1; }
    /* Stack: place above image (works for static and interp+main layouts). */
    UINT64 stk_limit = lo + 0x01000000ULL; /* SELF_STACK_OFF */
    if (hi + 0x200000ULL > stk_limit) stk_limit = (hi + 0x200000ULL + 0xFFFULL) & ~0xFFFULL;
    UINT64 stk_base  = stk_limit - 0x00100000ULL; /* SELF_STACK_SPAN */
    if (stk_limit > 0x50000000ULL) stk_limit = 0x50000000ULL;
    if (stk_base < hi) stk_base = (hi + 0x1000ULL + 0xFFFULL) & ~0xFFFULL;
    if (stk_limit <= stk_base || stk_limit - stk_base < 0x10000ULL) { dbg("lemu: image collides with stack\n"); return -1; }
    if (g_lemu_running) { dbg("lemu: already running\n"); return -1; }
    /* Make image+stack user-accessible and executable (clear NX) for now. */
    {
        UINT64 pstart = lo & ~0xFFFULL;
        UINT64 pend = (stk_limit + 0xFFFULL) & ~0xFFFULL;
        UINTN plen = (UINTN)(pend - pstart);
        paging_make_user(pstart, plen);
        paging_set_range_flags(pstart, plen, PTE_USER | PTE_WRITE);
    }

    /* Set up Linux ABI initial stack: argc, argv[], NULL, envp[], NULL, auxv. */
    {
        const char *av[16];
        int ac = 0;
        if (argv && argc > 0) {
            for (int i=0;i<argc && ac<16;i++) if(argv[i]) av[ac++]=argv[i];
        }
        if (ac == 0) { av[0] = last[0]?last:"elf"; ac = 1; }

        static const char *envs[] = { "PATH=/bin:/usr/bin", "HOME=/", "TERM=linux", "USER=root", "SHELL=/bin/sh", "PWD=/", "DISPLAY=:0" };
        int ec = 7;

        UINT64 top = stk_limit & ~0xFULL;
        UINT64 env_ptrs[8];
        for (int i = ec-1; i >= 0; i--) {
            int sl=0; while(envs[i][sl]) sl++;
            top -= (UINT64)(sl+1);
            for(int j=0;j<=sl;j++) ((char*)(UINTN)top)[j]=envs[i][j];
            env_ptrs[i]=top;
        }
        UINT64 arg_ptrs[16];
        for (int i = ac-1; i >= 0; i--) {
            int sl=0; while(av[i][sl]) sl++;
            top -= (UINT64)(sl+1);
            for(int j=0;j<=sl;j++) ((char*)(UINTN)top)[j]=av[i][j];
            arg_ptrs[i]=top;
        }
        top &= ~0xFULL;
        /* auxv (keep words count in sync with entries below) */
        UINT64 words = (UINT64)(1 + ac + 1 + ec + 1 + 2*16 + 2); /* +2 for 16-byte random */
        UINT64 sp = top - words * 8;
        sp &= ~0xFULL;   /* 16-byte aligned: this becomes the user RSP at _start */

        UINT64 *st = (UINT64 *)(UINTN)sp;
        int k=0;
        st[k++] = (UINT64)ac;
        for (int i=0;i<ac;i++) st[k++] = arg_ptrs[i];
        st[k++] = 0; /* argv NULL */
        for (int i=0;i<ec;i++) st[k++] = env_ptrs[i];
        st[k++] = 0; /* envp NULL */
        /* 16 bytes for AT_RANDOM */
        UINT64 rand_off = (UINT64)k;
        st[k++] = 0x243F6A8885A308D3ULL;
        st[k++] = 0x13198A2E03707344ULL;
        UINT64 random_ptr = (UINT64)(UINTN)&st[rand_off];
        /* auxv */
        st[k++] = 3;  st[k++] = main_phdr;   /* AT_PHDR */
        st[k++] = 4;  st[k++] = main_phent;  /* AT_PHENT */
        st[k++] = 5;  st[k++] = main_phnum;  /* AT_PHNUM */
        st[k++] = 6;  st[k++] = 4096;        /* AT_PAGESZ */
        st[k++] = 9;  st[k++] = main_entry;  /* AT_ENTRY */
        st[k++] = 7;  st[k++] = interp_base; /* AT_BASE */
        st[k++] = 11; st[k++] = 0;           /* AT_UID */
        st[k++] = 12; st[k++] = 0;           /* AT_EUID */
        st[k++] = 13; st[k++] = 0;           /* AT_GID */
        st[k++] = 14; st[k++] = 0;           /* AT_EGID */
        st[k++] = 17; st[k++] = 100;         /* AT_CLKTCK */
        st[k++] = 23; st[k++] = 0;           /* AT_SECURE */
        st[k++] = 25; st[k++] = random_ptr;  /* AT_RANDOM */
        st[k++] = 16; st[k++] = 0;           /* AT_HWCAP (0 = no AVX, safe) */
        st[k++] = 26; st[k++] = 0;           /* AT_HWCAP2 */
        st[k++] = 0;  st[k++] = 0;           /* AT_NULL */
        stk_limit = sp;
    }

    dbg("lemu: exec "); dbg(last); dbg("\n");
    self_lemu_set_exe(orig_path ? orig_path : (last[0]?last:"/LAYERS/LEMU/ELF"));
    g_lemu_running = 1;
    scopy(g_lemu_ctx.name, last[0]?last:"elf", 64);
    g_lemu_ctx.entry = entry; g_lemu_ctx.lo = lo; g_lemu_ctx.hi = hi;
    g_lemu_ctx.stk_base = stk_base; g_lemu_ctx.stk_limit = stk_limit;
    if (!thread_create("lemu", lemu_thread, &g_lemu_ctx)) {
        g_lemu_running = 0;
        dbg("lemu: thread create failed\n");
        return -1;
    }
    return 0;
}

int lemu_run(const char *path) {
    const char *argv[1];
    argv[0] = path;
    return lemu_run_args(path, 1, argv);
}
