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
#include "../sched/thread.h"

extern Fat32 *g_root_fs;
extern void self_syscall_entry(void);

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

static int path_starts(const char *p, const char *pre) {
    while (*pre) { if (!*p) return 0; char a=*p++, b=*pre++; if(a>='a'&&a<='z') a-=32; if(b>='a'&&b<='z') b-=32; if(a!=b) return 0; }
    return 1;
}

static UINT8 *lemu_read_file(const char *path, UINT32 *out_sz, char *leaf_out, int leafsz) {
    if (out_sz) *out_sz = 0;
    if (leaf_out && leafsz>0) leaf_out[0]=0;
    dbg("lemu: read_file "); dbg(path?path:"(null)"); dbg("\n");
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
    int mode = sysconf_lemu_mode();
    const char *orig_path = path;
    if (mode == LEMU_MODE_OFF) {
        if (!lemu_path_allowed(path)) { dbg("lemu: protected path\n"); return -1; }
    }

    char last[64]; last[0]=0;
    UINT32 sz = 0;
    UINT8 *buf = lemu_read_file(path, &sz, last, sizeof(last));
    if (!buf && (mode == LEMU_MODE_FULL || mode == LEMU_MODE_SANDBOX) && !path_starts(path, "/LAYERS/LEMU/")) {
        /* try mapped into /LAYERS/LEMU */
        const char *p = path; while (*p == '/') p++;
        int i=0; const char *pre="/LAYERS/LEMU/"; while(pre[i]&&i<159){remap[i]=pre[i];i++;}
        int j=0; while(p[j] && i<159){remap[i++]=p[j++];} remap[i]=0;
        path = remap;
        buf = lemu_read_file(path, &sz, last, sizeof(last));
    }
    if (!buf && mode == LEMU_MODE_SANDBOX) {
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
        if (mode == LEMU_MODE_FULL || mode == LEMU_MODE_SANDBOX) {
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
        kfree(ibuf);
        if (irc != 0) { kfree(buf); dbg("lemu: interpreter load failed\n"); return -1; }
        entry = ientry;
        if (ilo < lo) lo = ilo;
        if (ihi > hi) hi = ihi;
        /* keep main_entry/main_phdr for auxv */
    }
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

        static const char *envs[] = { "PATH=/bin:/usr/bin", "HOME=/", "TERM=linux", "USER=root", "SHELL=/bin/sh", "PWD=/" };
        int ec = 6;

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
        /* auxv */
        UINT64 words = (UINT64)(1 + ac + 1 + ec + 1 + 2*10);
        UINT64 sp = top - words * 8;
        sp &= ~0xFULL;
        UINT64 *st = (UINT64 *)(UINTN)sp;
        int k=0;
        st[k++] = (UINT64)ac;
        for (int i=0;i<ac;i++) st[k++] = arg_ptrs[i];
        st[k++] = 0; /* argv NULL */
        for (int i=0;i<ec;i++) st[k++] = env_ptrs[i];
        st[k++] = 0; /* envp NULL */
        /* auxv */
        st[k++] = 3;  st[k++] = main_phdr;   /* AT_PHDR */
        st[k++] = 4;  st[k++] = main_phent;  /* AT_PHENT */
        st[k++] = 5;  st[k++] = main_phnum;  /* AT_PHNUM */
        st[k++] = 6;  st[k++] = 4096;        /* AT_PAGESZ */
        st[k++] = 9;  st[k++] = main_entry;  /* AT_ENTRY */
        st[k++] = 7;  st[k++] = interp_base; /* AT_BASE */
        st[k++] = 11; st[k++] = 0;           /* AT_UID */
        st[k++] = 12; st[k++] = 0;           /* AT_EUID */
        st[k++] = 25; st[k++] = arg_ptrs[0]; /* AT_RANDOM placeholder */
        st[k++] = 0;  st[k++] = 0;           /* AT_NULL */
        stk_limit = sp;
    }

    dbg("lemu: exec "); dbg(last); dbg("\n");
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
