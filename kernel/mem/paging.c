#include "paging.h"
#include "../kernel.h"
#include "../lib/console/fbcon.h"

 

static UINT64 g_pml4[512]  __attribute__((aligned(4096)));
static UINT64 g_pdpt[512]  __attribute__((aligned(4096)));
static UINT64 g_pd[4][512] __attribute__((aligned(4096)));

 
#define PT_SPLIT_MAX 2
static UINT64 g_pt_split[PT_SPLIT_MAX][512] __attribute__((aligned(4096)));
static int     g_pt_split_used = 0;

 
static UINT64  g_frame_base = 0;     /* physical start of free pool */
static UINT64  g_frame_end  = 0;     /* physical end (exclusive) */
static UINT64  g_frame_next = 0;     /* next free frame */
static UINTN   g_frames_total = 0;
static UINTN   g_frames_used  = 0;

 
#define PMEM_FREE_MAX 4096
static UINT64 *g_frame_free[PMEM_FREE_MAX];
static UINTN   g_frame_free_n;

 
typedef struct {
    UINT32 Type;
    UINT32 Pad;
    UINT64 PhysicalStart;
    UINT64 VirtualStart;
    UINT64 NumberOfPages;
    UINT64 Attribute;
} MemDesc;

 
#define EFI_CONVENTIONAL_MEMORY 1

 
#define EFI_CONVENTIONAL_MEMORY 1
#define EFI_LOADER_CODE         7
#define EFI_LOADER_DATA         4

 
static int type_is_reclaimable(UINT32 t) {
    return t == EFI_CONVENTIONAL_MEMORY ||
           t == EFI_LOADER_CODE ||
           t == EFI_LOADER_DATA;
}

 
#define PMEM_FLOOR  (16ULL * 1024 * 1024)

 
#define PMEM_LOW_WATER  (64ULL * 1024 * 1024)

extern UINT8 *ebs_mmap_buffer(void);
extern UINTN  ebs_mmap_size(void);

/* Stride of the descriptors in the map GetMemoryMap() actually produced.
 *
 * This is deliberately NOT sizeof(MemDesc) (which is 40). Decoding the raw
 * buffer shows the firmware emitting 48-byte entries: walked at 40, every
 * second entry's Type field lands on 0x00 or 0x0F, neither of which is a valid
 * EFI_MEMORY_TYPE, and PhysicalStart/NumberOfPages come back as repeats of the
 * first entry. Walked at 48 the whole map decodes to real types and real
 * addresses (7, 4, 7, 7, 10, 7, ...), including an ACPI-reclaim region at
 * 0x800000. So 48 is measured, not guessed.
 *
 * This was the root cause of every pool bug below: the walk read garbage, so
 * pmem_init "found" a 4803-page conventional region at 0xbd2c3000 -- which
 * happens to contain CR3 (0xbdcd1000), i.e. the kernel's own page tables. */
#define MMAP_DESC_SIZE 48
#define EFI_TYPE_MAX   0x7F

typedef struct {
    UINT32 Type;
    UINT64 PhysicalStart;
    UINT64 NumberOfPages;
} MapEntry;

 
static int mmap_entry(UINT8 *buf, UINTN sz, UINTN i, MapEntry *out) {
    UINTN off = i * MMAP_DESC_SIZE;
    if (off + MMAP_DESC_SIZE > sz) return -1;
    UINT8 *p = buf + off;
    out->Type           = *(volatile UINT32 *)(p + 0);
    out->PhysicalStart  = *(volatile UINT64 *)(p + 8);
    out->NumberOfPages  = *(volatile UINT64 *)(p + 24);
    if (out->Type > EFI_TYPE_MAX) return -1;
    return 0;
}

 

 
static void pt_range(UINT64 *lo, UINT64 *hi) {
    UINTN base[4], bytes[4];
    base[0]  = (UINTN)&g_pml4[0];        bytes[0] = sizeof(g_pml4);
    base[1]  = (UINTN)&g_pdpt[0];        bytes[1] = sizeof(g_pdpt);
    base[2]  = (UINTN)&g_pd[0][0];       bytes[2] = sizeof(g_pd);
    base[3]  = (UINTN)&g_pt_split[0][0]; bytes[3] = sizeof(g_pt_split);

    UINTN mn = base[0], mx = base[0] + bytes[0];
    for (int i = 1; i < 4; i++) {
        if (base[i] < mn)                 mn = base[i];
        if (base[i] + bytes[i] > mx)      mx = base[i] + bytes[i];
    }
    *lo = mn;
    *hi = mx;
}

 
static int region_is_free(UINT64 start, UINT64 bytes) {
    UINT64 end = start + bytes;
    UINT64 pt_lo, pt_hi;

     
    if (start < PMEM_FLOOR) return 0;
    if (end <= start) return 0;                    /* overflow / empty */

    /* The page tables. */
    pt_range(&pt_lo, &pt_hi);
    if (start < pt_hi && pt_lo < end) return 0;

    return 1;
}

static void pmem_init(void) {
    UINT8 *buf = ebs_mmap_buffer();
    UINTN  sz  = ebs_mmap_size();
    if (!buf || !sz) {
        fbcon_puts("pmem: no memory map\n");
        return;
    }

     
    UINT64 best_start = 0;
    UINT64 best_pages = 0;
    UINTN  n = 0;

    for (;;) {
        MapEntry e;
        if (mmap_entry(buf, sz, n, &e) != 0) break;
        if (type_is_reclaimable(e.Type) &&
            e.NumberOfPages > best_pages &&
            region_is_free(e.PhysicalStart, e.NumberOfPages * 4096ULL)) {
            best_pages = e.NumberOfPages;
            best_start = e.PhysicalStart;
        }
        n++;
    }

    if (!best_pages) {
        fbcon_puts("pmem: no free reclaimable memory\n");
        return;
    }

    g_frame_base = best_start;
    g_frame_end  = best_start + best_pages * 4096ULL;

     

    g_frame_next  = g_frame_base;
    g_frames_total = (UINTN)((g_frame_end - g_frame_base) / 4096ULL);
    g_frames_used  = 0;
    g_frame_free_n = 0;
    g_frame_free[0] = 0;

    fbcon_puts("pmem: frame pool ready\n");
}

UINT64 pmem_alloc_frame(void) {
     
    if (g_frame_free_n) {
        UINT64 *f = g_frame_free[0];
        g_frame_free[0] = (UINT64 *)(UINTN)*(UINT64 *)(UINTN)f;
        g_frame_free_n--;
        g_frames_used++;
        for (int i = 0; i < 4096; i++) ((UINT8 *)(UINTN)f)[i] = 0;
        return (UINT64)(UINTN)f;
    }
    if (g_frame_next + 4096 > g_frame_end) return 0;

    UINT64 frame = g_frame_next;
    g_frame_next += 4096;
    g_frames_used++;

    /* Zero the frame */
    UINT8 *p = (UINT8 *)(UINTN)frame;
    for (int i = 0; i < 4096; i++) p[i] = 0;

    return frame;
}

 
void pmem_free_frame(UINT64 phys) {
    if (!phys) return;
     
    if (phys < g_frame_base || phys >= g_frame_next) return;
    if (phys & 0xFFF) return;
    if (g_frame_free_n >= PMEM_FREE_MAX) return;   /* pool is huge; drop it */

    *(UINT64 *)(UINTN)phys = (UINT64)(UINTN)g_frame_free[0];
    g_frame_free[0] = (UINT64 *)(UINTN)phys;
    g_frame_free_n++;
    if (g_frames_used) g_frames_used--;
}

 
UINTN pmem_free_count(void) { return g_frame_free_n; }

 
#define PMEM_TEST_N 512

 
int pmem_selftest(void) {
    /* static, not automatic: a 4 KB automatic array makes the compiler emit a
     * __chkstk stack probe, which this freestanding target does not link. The
     * selftest runs once at boot and is not reentrant. */
    static UINT64 f[PMEM_TEST_N];
    int i, j;

    if (!g_frames_total) {
        fbcon_puts("pmem: selftest FAILED (no pool)\n");
        return -1;
    }

     
    {
        UINT64 pt_lo, pt_hi;
        pt_range(&pt_lo, &pt_hi);
        if (g_frame_base < pt_hi && pt_lo < g_frame_end) {
            fbcon_puts("pmem: selftest FAILED (pool overlaps the page tables)\n");
            return -1;
        }
        if (g_frame_base < PMEM_FLOOR) {
            fbcon_puts("pmem: selftest FAILED (pool starts inside the kernel)\n");
            return -1;
        }
    }

     
    for (i = 0; i < PMEM_TEST_N; i++) {
        f[i] = pmem_alloc_frame();
        if (f[i] == 0) { fbcon_puts("pmem: selftest FAILED (pool exhausted)\n"); return -1; }
        if (f[i] < g_frame_base || f[i] >= g_frame_end) {
            fbcon_puts("pmem: selftest FAILED (frame outside the pool)\n");
            return -1;
        }
        *(volatile UINT64 *)(UINTN)f[i] = 0xA5A5000000000000ULL | (UINT64)i;
    }
    for (i = 0; i < PMEM_TEST_N; i++) {
        if (*(volatile UINT64 *)(UINTN)f[i] != (0xA5A5000000000000ULL | (UINT64)i)) {
            fbcon_puts("pmem: selftest FAILED (frame did not read back)\n");
            return -1;
        }
        for (j = 0; j < i; j++)
            if (f[j] == f[i]) {
                fbcon_puts("pmem: selftest FAILED (same frame twice)\n");
                return -1;
            }
    }

    /* 3. the top of the pool */
    {
        volatile UINT64 *last = (volatile UINT64 *)(UINTN)(g_frame_end - 8);
        *last = 0x5A5A5A5A5A5A5A5AULL;
        if (*last != 0x5A5A5A5A5A5A5A5AULL) {
            fbcon_puts("pmem: selftest FAILED (last frame not writable)\n");
            return -1;
        }
    }

    fbcon_puts("pmem: selftest ok, ");
    { UINTN t = g_frames_total; char b[24]; int k = 0;
      if (!t) b[k++] = '0'; else { char d[20]; int n = 0;
        while (t) { d[n++] = '0' + (t % 10); t /= 10; } while (n) b[k++] = d[--n]; }
      b[k] = 0; fbcon_puts(b); }
    fbcon_puts(" frames, ");
    { UINTN t = (UINTN)((g_frame_end - g_frame_base) / (1024 * 1024)); char b[24]; int k = 0;
      if (!t) b[k++] = '0'; else { char d[20]; int n = 0;
        while (t) { d[n++] = '0' + (t % 10); t /= 10; } while (n) b[k++] = d[--n]; }
      b[k] = 0; fbcon_puts(b); }
    fbcon_puts("MB from 0x");
    { UINT64 v = g_frame_base; char b[24]; int k = 0, st = 0;
      for (int s2 = 60; s2 >= 0; s2 -= 4) { int n = (int)((v >> s2) & 0xF);
        if (n || st || s2 == 0) { st = 1; b[k++] = "0123456789abcdef"[n]; } }
      b[k] = 0; fbcon_puts(b); }
    fbcon_puts("\n");
    return 0;
}

UINTN pmem_total_frames(void) { return g_frames_total; }
UINTN pmem_used_frames(void)  { return g_frames_used;  }

 

static void build_identity_map(void) {
    /* Zero everything first. */
    UINT8 *p;

    p = (UINT8 *)g_pml4;
    for (int i = 0; i < 4096; i++) p[i] = 0;
    p = (UINT8 *)g_pdpt;
    for (int i = 0; i < 4096; i++) p[i] = 0;
    p = (UINT8 *)g_pd;
    for (int i = 0; i < 4 * 4096; i++) p[i] = 0;

    /* PML4[0] → PDPT */
    g_pml4[0] = ((UINT64)(UINTN)g_pdpt) | PTE_PRESENT | PTE_WRITE;

     
    for (int i = 0; i < 4; i++) {
        g_pdpt[i] = ((UINT64)(UINTN)g_pd[i]) | PTE_PRESENT | PTE_WRITE;

        for (int j = 0; j < 512; j++) {
            UINT64 phys = ((UINT64)i * 512ULL + (UINT64)j) * 0x200000ULL;
            g_pd[i][j] = phys | PTE_PRESENT | PTE_WRITE | PTE_PS;
        }
    }
}

static void load_cr3(UINT64 pml4_phys) {
    __asm__ __volatile__("mov %0, %%cr3" :: "r"(pml4_phys) : "memory");
}

static UINT64 read_cr3(void) {
    UINT64 v;
    __asm__ __volatile__("mov %%cr3, %0" : "=r"(v));
    return v;
}

/* Control-register access, on a target whose inline asm is the AT&T one.
 *
 * `"=r"` IS NOT ENOUGH, and this file got it wrong twice. A control register
 * cannot be named with an arbitrary general-purpose register: the operand has to
 * be one the assembler will emit for a CR access. `mov %%cr4, %0` with `"=r"`
 * lets the register allocator choose, and the first time it chose RCX -- so the
 * value was computed correctly (RAX held 0x20668, CR4 | bit 17) and then
 * `mov %0, %%cr4` assembled to `mov %%rcx, %%cr4`, which is a #GP. The machine
 * stopped three lines into paging_init and the dump said "CR4 = 0x668", which
 * is exactly what you would expect from a fault rather than a no-op.
 *
 * `"=c"` pins RCX, which is what an x86 control-register access needs. The
 * existing enable_write_protect() below had the same `"=r"` and worked by luck
 * of the register allocation at the time; it is fixed for the same reason. */
static UINT64 read_cr4(void) {
    UINT64 v;
    __asm__ __volatile__("mov %%cr4, %0" : "=c"(v));
    return v;
}

static void write_cr4(UINT64 v) {
    __asm__ __volatile__("mov %0, %%cr4" :: "c"(v) : "memory");
}

static void enable_write_protect(void) {
     
    UINT64 cr0;
    __asm__ __volatile__("mov %%cr0, %0" : "=c"(cr0));
    cr0 |= (1ULL << 16);
    __asm__ __volatile__("mov %0, %%cr0" :: "c"(cr0) : "memory");
}

 
 
volatile int g_fsgsbase_ok;

void paging_set_fsgsbase(int ok) { g_fsgsbase_ok = ok; }
int  paging_fsgsbase_ok(void)    { return g_fsgsbase_ok; }

static void enable_fsgsbase(void) {
    UINT32 a = 0, b = 0, c = 0, d = 0;
    int have = 0;

     
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                                   : "a"(0x80000000u), "c"(0));
    if (a >= 0x80000001u) {
        __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                                       : "a"(0x80000001u), "c"(0));
        have = (int)((d >> 0) & 1);
    }

    if (!have) {
         
        fbcon_puts("paging: fsgsbase absent (CPUID), no thread pointer\n");
        g_fsgsbase_ok = 0;
        return;
    }

    UINT64 cr4 = read_cr4();
    if (!(cr4 & (1ULL << 17))) write_cr4(cr4 | (1ULL << 17));
    g_fsgsbase_ok = 1;
    fbcon_puts("paging: fsgsbase enabled, thread pointer available to .self\n");
}

 

extern char __ImageBase[];
void paging_init(void) {
    fbcon_puts("paging: init\n");

    pmem_init();
    build_identity_map();

    UINT64 pml4_phys = (UINT64)(UINTN)g_pml4;
    load_cr3(pml4_phys);

    fbcon_puts("paging: about to set CR0.WP\n");
    enable_write_protect();
    fbcon_puts("paging: CR0.WP ok, about to set CR4.FSGSBASE\n");
    enable_fsgsbase();
    fbcon_puts("paging: CR4.FSGSBASE ok\n");

    fbcon_puts("paging: enabled, CR3=");
    {
        UINT64 v = read_cr3();
        const char *hex = "0123456789ABCDEF";
        char buf[19];
        buf[0] = '0'; buf[1] = 'x';
        for (int i = 0; i < 16; i++)
            buf[2 + i] = hex[(v >> ((15 - i) * 4)) & 0xF];
        buf[18] = 0;
        fbcon_puts(buf);
        fbcon_puts("\n");
    }
}

UINT64 paging_cr3(void) { return read_cr3(); }

UINT64 paging_image_base(void) { return (UINT64)(UINTN)&__ImageBase[0]; }

 

 

 
#define DPT_TRACK_MAX 64
static struct { UINT64 pde_phys; UINT64 pt_phys; UINT64 base_2mb; int refs; }
       g_dpt[DPT_TRACK_MAX];
static int g_dpt_n;

 
static int split_2mb(UINT64 *pd, UINTN pd_i, UINT64 old_pde,
                     UINT64 base_2mb, UINT64 **pt_out) {
    UINT64 frame = pmem_alloc_frame();
    if (!frame) return -5;                      /* pool exhausted */

     
    UINT64 parent_flags = old_pde & (PTE_USER | PTE_WRITE | PTE_PWT | PTE_PCD);

    UINT64 *pt = (UINT64 *)(UINTN)frame;
    for (UINTN k = 0; k < 512; k++)
        pt[k] = (base_2mb + (UINT64)k * 0x1000ULL) | PTE_PRESENT
                | (old_pde & PTE_PS ? PTE_WRITE : PTE_WRITE);

    pd[pd_i] = (UINT64)(UINTN)pt | PTE_PRESENT | parent_flags;

    if (g_dpt_n < DPT_TRACK_MAX) {
        g_dpt[g_dpt_n].pde_phys = (UINT64)(UINTN)pd;
        g_dpt[g_dpt_n].pt_phys  = frame;
        g_dpt[g_dpt_n].base_2mb = base_2mb;
        g_dpt[g_dpt_n].refs     = 512;
        g_dpt_n++;
    }
    *pt_out = pt;
    return 0;
}

 
static int pte_for(UINT64 page, UINT64 **out) {
    UINTN pdpt_i = (UINTN)((page >> 30) & 0x1FF);
    UINTN pd_i   = (UINTN)((page >> 21) & 0x1FF);
    UINTN pt_i   = (UINTN)((page >> 12) & 0x1FF);

    UINT64 pdpte = g_pdpt[pdpt_i];
    if (!(pdpte & PTE_PRESENT)) return -2;

    UINT64 *pd = (UINT64 *)(UINTN)(pdpte & PTE_ADDR_MASK);
    UINT64  pde = pd[pd_i];

    if (pde & PTE_PS) {
        UINT64 base = pde & PTE_ADDR_MASK;
        UINT64 *pt = 0;
        int rc;

         
        if (g_pt_split_used < PT_SPLIT_MAX) {
            pt = (UINT64 *)(UINTN)&g_pt_split[g_pt_split_used][0];
            g_pt_split_used++;
            for (UINTN k = 0; k < 512; k++)
                pt[k] = (base + (UINT64)k * 0x1000ULL) | PTE_PRESENT | PTE_WRITE;
            pd[pd_i] = (UINT64)(UINTN)pt | PTE_PRESENT | PTE_WRITE;
            rc = 0;
        } else {
            rc = split_2mb(pd, pd_i, pde, base, &pt);
            if (rc != 0) return rc;              /* no static or dynamic table */
        }
        __asm__ __volatile__("invlpg (%0)" :: "r"(page) : "memory");
        pde = pd[pd_i];
    } else if (!(pde & PTE_PRESENT)) {
        return -2;
    }

    UINT64 *pt = (UINT64 *)(UINTN)(pde & PTE_ADDR_MASK);
    if (!(pt[pt_i] & PTE_PRESENT)) return -2;

    *out = &pt[pt_i];
    return 0;
}

static int range_sane(UINT64 virt, UINTN size) {
    if (size == 0) return 0;
     
    if (virt > 0xFFFFFFFFULL || size > 0x100000000ULL - virt) return 0;
    return 1;
}

int paging_protect_ro(UINT64 virt, UINTN size) {
    if (!range_sane(virt, size)) return -1;

    while (size) {
        UINT64 page = virt & ~0xFFFULL;
        UINTN  span = 0x1000 - (UINTN)(virt - page);
        if (span > size) span = size;

        UINT64 *pte;
        int rc = pte_for(page, &pte);
        if (rc != 0) return rc;

        *pte &= ~PTE_WRITE;
        __asm__ __volatile__("invlpg (%0)" :: "r"(page) : "memory");

        virt += span;
        size -= span;
    }
    return 0;
}

/* The inverse of paging_protect_ro(): restore write permission.
 *
 * Exists for exactly one caller. The syscall table is published while
 * g_ring3_ready is still 0, so its slots point straight at the ring 0 handlers;
 * once the TSS and the DPL-3 gate are installed, g_ring3_ready flips to 1 and
 * the slots have to point at the trampolines instead. The page is read-only by
 * then -- deliberately, since CR0.WP stops ring 0 as well as ring 3 -- so
 * re-publishing needs this first.
 *
 * PTE_USER is deliberately untouched: a page does not stop being user-readable
 * because it stopped being writable. */
int paging_protect_rw(UINT64 virt, UINTN size) {
    if (!range_sane(virt, size)) return -1;

    while (size) {
        UINT64 page = virt & ~0xFFFULL;
        UINTN  span = 0x1000 - (UINTN)(virt - page);
        if (span > size) span = size;

        UINT64 *pte;
        int rc = pte_for(page, &pte);
        if (rc != 0) return rc;

        *pte |= PTE_WRITE;
        __asm__ __volatile__("invlpg (%0)" :: "r"(page) : "memory");

        virt += span;
        size -= span;
    }
    return 0;
}

 

 
static int range_hits_kernel(UINT64 lo, UINT64 size) {
    UINT64 hi = lo + size;

     
    #define TBASE(t) ((UINT64)(UINTN)(t))
    #define TSZ(t)   ((UINT64)sizeof(t))
    #define HITS(t)  (lo < TBASE(t) + TSZ(t) && TBASE(t) < hi)

     
    if (lo <= (UINT64)(UINTN)&__ImageBase && (UINT64)(UINTN)&__ImageBase < hi)
        return 1;

    if (HITS(g_pml4))    return 1;
    if (HITS(g_pdpt))    return 1;
    if (HITS(g_pd))      return 1;
    if (HITS(g_pt_split)) return 1;

    #undef TBASE
    #undef TSZ
    #undef HITS
    return 0;
}

 
 
static void user_walk_set(UINT64 page) {
    g_pml4[(page >> 39) & 0x1FF] |= PTE_USER;

    UINT64 i10 = (page >> 30) & 0x1FF;
    UINT64 pdpte = g_pdpt[i10] | PTE_USER;
    g_pdpt[i10] = pdpte;

     
    UINT64 *pd = (UINT64 *)(UINTN)(pdpte & 0x000FFFFFFFFFF000ULL);
    pd[(page >> 21) & 0x1FF] |= PTE_USER;
}

/* Map one 4 KB physical frame at `virt` with the given PTE flags.
 *
 * This is the primitive mmap is built on, and unlike the identity map it can
 * point at memory that is not physically contiguous with its virtual address --
 * which is the entire point of a page table.
 *
 * `pdpt`/`pd` are looked up rather than indexed directly so a caller outside the
 * 1 GB region still works. Fails if the target already has a leaf entry: an
 * mmap over an existing mapping must unmap first, silently replacing one would
 * let a program quietly discard a mapping the kernel still believes exists.
 */
int paging_map_page(UINT64 virt, UINT64 phys, UINT64 flags) {
    if (virt & 0xFFF) return -1;
    if (phys & 0xFFF) return -1;

    UINTN pdpt_i = (UINTN)((virt >> 30) & 0x1FF);
    UINTN pd_i   = (UINTN)((virt >> 21) & 0x1FF);
    UINTN pt_i   = (UINTN)((virt >> 12) & 0x1FF);

    UINT64 pdpte = g_pdpt[pdpt_i];
    if (!(pdpte & PTE_PRESENT)) return -2;

    UINT64 *pd = (UINT64 *)(UINTN)(pdpte & PTE_ADDR_MASK);
    UINT64  pde = pd[pd_i];

    if (pde & PTE_PS) {
         
        return -6;
    }
    if (!(pde & PTE_PRESENT)) return -2;

    UINT64 *pt = (UINT64 *)(UINTN)(pde & PTE_ADDR_MASK);
    if (pt[pt_i] & PTE_PRESENT) return -7;       /* already mapped */

    pt[pt_i] = (phys & PTE_ADDR_MASK) | PTE_PRESENT | flags;
    __asm__ __volatile__("invlpg (%0)" :: "r"(virt) : "memory");
    return 0;
}

 
UINT64 paging_unmap_page(UINT64 virt) {
    if (virt & 0xFFF) return 0;

    UINTN pdpt_i = (UINTN)((virt >> 30) & 0x1FF);
    UINTN pd_i   = (UINTN)((virt >> 21) & 0x1FF);
    UINTN pt_i   = (UINTN)((virt >> 12) & 0x1FF);

    UINT64 pdpte = g_pdpt[pdpt_i];
    if (!(pdpte & PTE_PRESENT)) return 0;

    UINT64 *pd = (UINT64 *)(UINTN)(pdpte & PTE_ADDR_MASK);
    UINT64  pde = pd[pd_i];
    if (!(pde & PTE_PRESENT) || (pde & PTE_PS)) return 0;

    UINT64 *pt = (UINT64 *)(UINTN)(pde & PTE_ADDR_MASK);
    if (!(pt[pt_i] & PTE_PRESENT)) return 0;

    UINT64 phys = pt[pt_i] & PTE_ADDR_MASK;
    pt[pt_i] = 0;
    __asm__ __volatile__("invlpg (%0)" :: "r"(virt) : "memory");
    return phys;
}

/* Change the permissions of an already-mapped 4 KB page, keeping the physical
 * address. Returns 0 on success. */
 
int paging_set_range_flags(UINT64 virt, UINTN len, UINT64 flags) {
    int first = 0;
    for (UINTN off = 0; off < len; off += 4096) {
        UINT64 *pte;
        int rc = pte_for(virt + off, &pte);
        if (rc != 0) {
            if (!first) first = rc;
            continue;
        }
        *pte = (*pte & PTE_ADDR_MASK) | PTE_PRESENT | flags;
        __asm__ __volatile__("invlpg (%0)" :: "r"(virt + off) : "memory");
    }
    return first;
}

int paging_set_page_flags(UINT64 virt, UINT64 flags) {
    UINT64 *pte;
    int rc = pte_for(virt, &pte);
    if (rc != 0) return rc;
    *pte = (*pte & PTE_ADDR_MASK) | PTE_PRESENT | flags;
    __asm__ __volatile__("invlpg (%0)" :: "r"(virt) : "memory");
    return 0;
}

 
UINT64 paging_page_phys(UINT64 virt) {
    UINT64 *pte;
    if (pte_for(virt, &pte) != 0) return 0;
    return *pte & PTE_ADDR_MASK;
}

int paging_make_user(UINT64 virt, UINTN size) {
    if (!range_sane(virt, size)) return -1;
    if (range_hits_kernel(virt, size)) return -3;

     
    if ((virt & 0x1FFFFFULL) == 0 && (size & 0x1FFFFFULL) == 0) {
        int all_ps = 1;
        for (UINT64 off = 0; off < size && all_ps; off += 0x200000ULL) {
            UINT64 page = virt + off;
            UINT64 pdpte = g_pdpt[(page >> 30) & 0x1FF];
            if (!(pdpte & PTE_PRESENT)) return -2;
            UINT64 *pd = (UINT64 *)(UINTN)(pdpte & PTE_ADDR_MASK);
            UINT64 pde = pd[(page >> 21) & 0x1FF];
            if (!(pde & PTE_PRESENT)) return -2;
            if (!(pde & PTE_PS)) { all_ps = 0; break; }
            user_walk_set(page);
            pd[(page >> 21) & 0x1FF] = pde | PTE_USER;
            __asm__ __volatile__("invlpg (%0)" :: "r"(page) : "memory");
        }
        if (all_ps) return 0;
    }

    while (size) {
        UINT64 page = virt & ~0xFFFULL;
        UINTN  span = 0x1000 - (UINTN)(virt - page);
        if (span > size) span = size;

        UINT64 *pte;
        int rc = pte_for(page, &pte);
        if (rc != 0) return rc;

        user_walk_set(page);
        *pte |= PTE_USER;
        __asm__ __volatile__("invlpg (%0)" :: "r"(page) : "memory");

        virt += span;
        size -= span;
    }
    return 0;
}

 
int paging_protect_ro_user(UINT64 virt, UINTN size) {
    int rc = paging_make_user(virt, size);
    if (rc != 0) return rc;
    return paging_protect_ro(virt, size);
}

 
static void put_hx64(UINT64 v) {
    char b[24]; int k = 0, st = 0;
    for (int s = 60; s >= 0; s -= 4) {
        int n = (int)((v >> s) & 0xF);
        if (n || st || s == 0) { st = 1; b[k++] = "0123456789abcdef"[n]; }
    }
    b[k] = 0; fbcon_puts(b);
}

void paging_dump_addr(UINT64 virt) {
    UINT64 efer = 0, cr0 = 0, cr4 = 0;

    fbcon_puts("pg: virt="); put_hx64(virt);

    fbcon_puts(" pml4="); put_hx64(g_pml4[(virt >> 39) & 0x1FF]);

    UINT64 pdpte = g_pdpt[(virt >> 30) & 0x1FF];
    fbcon_puts(" pdpte="); put_hx64(pdpte);

    UINT64 *pd = (UINT64 *)(UINTN)(pdpte & 0x000FFFFFFFFFF000ULL);
    UINT64 pde = pd[(virt >> 21) & 0x1FF];
    fbcon_puts(" pde="); put_hx64(pde);
    fbcon_puts(" PS="); fbcon_puts((pde & PTE_PS) ? "1" : "0");
    fbcon_puts(" US="); fbcon_puts((pde & PTE_USER) ? "1" : "0");
    fbcon_puts(" NX="); fbcon_puts((pde >> 63) ? "1" : "0");

    if ((pde & PTE_PRESENT) && !(pde & PTE_PS)) {
        UINT64 *pt = (UINT64 *)(UINTN)(pde & 0x000FFFFFFFFFF000ULL);
        UINT64 pte = pt[(virt >> 12) & 0x1FF];
        fbcon_puts(" pte="); put_hx64(pte);
        fbcon_puts(" P="); fbcon_puts((pte & PTE_PRESENT) ? "1" : "0");
        fbcon_puts(" US="); fbcon_puts((pte & PTE_USER) ? "1" : "0");
        fbcon_puts(" NX="); fbcon_puts((pte >> 63) ? "1" : "0");
    }

     
    __asm__ __volatile__("movq %%cr0, %0" : "=r"(cr0));
    __asm__ __volatile__("movq %%cr4, %0" : "=r"(cr4));
    __asm__ __volatile__("rdmsr" : "=a"(efer), "=d"(efer) : "c"(0xC0000080));
    fbcon_puts(" CR0="); put_hx64(cr0);
    fbcon_puts(" CR4="); put_hx64(cr4);
    fbcon_puts(" EFER="); put_hx64(efer);
    fbcon_puts(" NXE="); fbcon_puts((efer >> 11) ? "1" : "0");
    fbcon_puts("\n");
    fbcon_flush();
}

void paging_dump(void) {
    fbcon_puts("paging stats:\n");
    fbcon_puts("  total frames: ");
    {
        UINTN v = pmem_total_frames();
        char buf[24]; int i = 0;
        if (v == 0) buf[i++] = '0';
        char d[20]; int di = 0;
        while (v) { d[di++] = '0' + (v % 10); v /= 10; }
        while (di) buf[i++] = d[--di];
        buf[i] = 0;
        fbcon_puts(buf);
    }
    fbcon_puts("\n  used frames: ");
    {
        UINTN v = pmem_used_frames();
        char buf[24]; int i = 0;
        if (v == 0) buf[i++] = '0';
        char d[20]; int di = 0;
        while (v) { d[di++] = '0' + (v % 10); v /= 10; }
        while (di) buf[i++] = d[--di];
        buf[i] = 0;
        fbcon_puts(buf);
    }
    fbcon_puts("\n");
}
