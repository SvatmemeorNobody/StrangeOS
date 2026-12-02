#ifndef PAGING_H
#define PAGING_H

#include "../lib/efi.h"

/* x86_64 page-table entry flags */
#define PTE_PRESENT   (1ULL << 0)
#define PTE_WRITE     (1ULL << 1)
#define PTE_USER      (1ULL << 2)
#define PTE_PWT       (1ULL << 3)
#define PTE_PCD       (1ULL << 4)
#define PTE_ACCESSED  (1ULL << 5)
#define PTE_DIRTY     (1ULL << 6)
#define PTE_PS        (1ULL << 7)   /* page size: 2 MB at PD level */
#define PTE_GLOBAL    (1ULL << 8)
#define PTE_NX        (1ULL << 63)

 
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL

/* ---- init ---- */
void paging_init(void);

 
int  paging_fsgsbase_ok(void);
void paging_set_fsgsbase(int ok);

 
UINT64 pmem_alloc_frame(void);
int    pmem_selftest(void);
void   pmem_dump_map(void);   /* TEMPORARY diagnostic */    
void   pmem_free_frame(UINT64 phys);
 
UINTN  pmem_free_count(void);
UINTN  pmem_total_frames(void);
UINTN  pmem_used_frames(void);

/* ---- query ---- */
UINT64 paging_cr3(void);

 
int    paging_protect_ro(UINT64 virt, UINTN size);
 
int    paging_protect_rw(UINT64 virt, UINTN size);
 
void   paging_dump_addr(UINT64 virt);

 
int    paging_make_user(UINT64 virt, UINTN size);

/* ---- 4 KB mapping, the mmap primitive ----
 *
 * Unlike the identity map these can point anywhere, so this is what an mmap of
 * a frame (or of a device BAR) needs. All refuse rather than silently overwrite
 * an existing mapping.
 *
 * Splitting a 2 MB parent now comes from pmem once the two static tables are
 * spent, which is what makes 4 KB granularity usable at all -- see the note in
 * paging.c. */
int     paging_map_page(UINT64 virt, UINT64 phys, UINT64 flags);
UINT64  paging_unmap_page(UINT64 virt);        /* returns the old phys, or 0 */
int     paging_set_page_flags(UINT64 virt, UINT64 flags);

 
int     paging_set_range_flags(UINT64 virt, UINTN len, UINT64 flags);
UINT64  paging_page_phys(UINT64 virt);        /* diagnostic; 0 if unmapped */

 
int    paging_protect_ro_user(UINT64 virt, UINTN size);

 
UINT64 paging_image_base(void);

 
void   paging_dump(void);

#endif
