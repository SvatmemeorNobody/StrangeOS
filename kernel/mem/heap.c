#include "heap.h"
#include <string.h>           
#include "../kernel.h"

 

#define HEAP_SIZE       (8 * 1024 * 1024)
#define HEAP_HDR_SIZE   16
#define HEAP_MIN_PAYLOAD 16    /* must hold the free-list link */
#define HEAP_ALIGN      16
#define HEAP_MIN_BLOCK  (HEAP_HDR_SIZE + HEAP_MIN_PAYLOAD)

 
#define HEAP_NMAX         (~(UINTN)0)

#define HEAP_MAGIC_LIVE   0x4B4850314C564531ULL   /* "KHP1LVE1" */
#define HEAP_MAGIC_FREE   0x4B48503146524531ULL   /* "KHP1FRE1" */
#define HEAP_MAGIC_POISON 0x4B485031504F534EULL   /* "KHP1POSN" */

typedef struct HeapBlock {
    UINTN size;               /* total bytes, header included */
    UINTN magic;
    struct HeapBlock *next;   /* only meaningful while free */
} HeapBlock;

static UINT8 g_heap_area[HEAP_SIZE] __attribute__((aligned(16)));

static HeapBlock *g_free_head  = 0;
static UINTN g_live_bytes  = 0;   /* payload handed out to callers   */
static UINTN g_free_bytes  = 0;    
static UINTN g_live_blocks = 0;
static UINTN g_free_blocks_n = 0;

static UINTN align_up(UINTN v, UINTN a) { return (v + a - 1) & ~(a - 1); }

static UINT8 *block_end(HeapBlock *b) { return (UINT8 *)b + b->size; }

 
static HeapBlock *block_of(void *p) {
    UINTN ua = (UINTN)p, ub = (UINTN)&g_heap_area[0];
    if (ua < ub) return 0;
    UINTN off = ua - ub;
    if (off < HEAP_HDR_SIZE) return 0;
    if (off >= HEAP_SIZE) return 0;
    if (off & (HEAP_ALIGN - 1)) return 0;

    HeapBlock *b = (HeapBlock *)(g_heap_area + off - HEAP_HDR_SIZE);
    if (b->magic != HEAP_MAGIC_LIVE) return 0;

     
    if (b->size < HEAP_MIN_BLOCK) return 0;
    if (b->size & (HEAP_ALIGN - 1)) return 0;
    if (b->size > HEAP_SIZE - off + HEAP_HDR_SIZE) return 0;

    return b;
}

 

static void free_insert(HeapBlock *b) {
     
    b->magic = HEAP_MAGIC_POISON;

    HeapBlock **slot = &g_free_head;
    while (*slot && *slot < b) slot = &(*slot)->next;
    b->next = *slot;
    *slot = b;
    g_free_bytes += b->size - HEAP_HDR_SIZE;
    g_free_blocks_n++;

     
    HeapBlock *fwd = b->next;
    if (fwd && block_end(b) == (UINT8 *)fwd) {
        b->size    += fwd->size;
        b->next     = fwd->next;
        fwd->magic  = HEAP_MAGIC_POISON;
        g_free_blocks_n--;
    }

     
    HeapBlock *cur = g_free_head;
    while (cur && cur->next != b) cur = cur->next;
    if (cur && block_end(cur) == (UINT8 *)b) {
        cur->size   += b->size;
        cur->next    = b->next;
        b->magic     = HEAP_MAGIC_POISON;
        g_free_blocks_n--;
    }

     

    b->magic = HEAP_MAGIC_FREE;
}

 

int heap_init(void) {
     
    HeapBlock *b = (HeapBlock *)g_heap_area;

    b->size  = HEAP_SIZE;
    b->magic = HEAP_MAGIC_FREE;
    b->next  = 0;

    g_free_head    = b;
    g_live_bytes   = 0;
    g_free_bytes   = HEAP_SIZE - HEAP_HDR_SIZE;
    g_live_blocks  = 0;
    g_free_blocks_n = 1;
    return 0;
}

 

void *kmalloc(UINTN size) {
    if (size == 0) return 0;

     
    if (size > HEAP_NMAX - HEAP_HDR_SIZE) return 0;
    UINTN want = align_up(size, HEAP_ALIGN) + HEAP_HDR_SIZE;

     
    HeapBlock *best = 0;
    UINTN best_rest = 0;
    for (HeapBlock *b = g_free_head; b; b = b->next) {
        if (b->size < want) continue;
        UINTN rest = b->size - want;
        if (!best || rest < best_rest) {
            best = b;
            best_rest = rest;
        }
        if (best_rest >= want) break;
    }
    if (!best) return 0;

    /* Unlink the block we picked. */
    HeapBlock **slot = &g_free_head;
    while (*slot && *slot != best) slot = &(*slot)->next;
    if (*slot != best) return 0;         /* list changed underneath us */
    *slot = best->next;
    g_free_bytes    -= best->size - HEAP_HDR_SIZE;
    g_free_blocks_n--;

     
    UINTN leftover = best->size - want;
    if (leftover >= HEAP_MIN_BLOCK) {
         
        HeapBlock *rest = (HeapBlock *)((UINT8 *)best + want);
        rest->size  = leftover;
        rest->magic = HEAP_MAGIC_FREE;
        rest->next  = *slot;              /* still the old best->next */
        *slot = rest;
         
        g_free_bytes    += leftover - HEAP_HDR_SIZE;
        g_free_blocks_n++;
        best->size = want;
    }

    best->magic = HEAP_MAGIC_LIVE;
    g_live_bytes  += best->size - HEAP_HDR_SIZE;
    g_live_blocks++;
    return (UINT8 *)best + HEAP_HDR_SIZE;
}

void *kzalloc(UINTN size) {
    if (size == 0) return 0;
    void *p = kmalloc(size);
    if (!p) return 0;
    UINT8 *b = (UINT8 *)p;
    for (UINTN i = 0; i < size; i++) b[i] = 0;
    return p;
}

void *kcalloc(UINTN count, UINTN size) {
    if (count == 0 || size == 0) return 0;
    if (count > HEAP_NMAX / size) return 0;       /* the product would wrap */
    return kzalloc(count * size);
}

void kfree(void *p) {
    if (!p) return;                               /* kfree(NULL) is a no-op */
    HeapBlock *b = block_of(p);
    if (!b) return;                 
    g_live_bytes  -= b->size - HEAP_HDR_SIZE;
    g_live_blocks--;
    free_insert(b);
}

void *krealloc(void *p, UINTN size) {
    if (!p) return kmalloc(size);
    if (size == 0) { kfree(p); return 0; }

    HeapBlock *b = block_of(p);
    if (!b) return 0;                   /* not a live heap pointer */

    UINTN payload = b->size - HEAP_HDR_SIZE;
    UINTN want    = align_up(size, HEAP_ALIGN);

    if (want <= payload) {
         
        if (payload - want >= HEAP_MIN_PAYLOAD) {
            UINTN old_total = b->size;
            HeapBlock *tail = (HeapBlock *)((UINT8 *)b + want);
            tail->size  = old_total - want;
            tail->magic = HEAP_MAGIC_FREE;
            b->size     = want;
            g_live_bytes -= old_total - want;
            free_insert(tail);
        }
        return p;
    }

     
    void *q = kmalloc(size);
    if (!q) return 0;                   
    memcpy(q, p, payload);
    kfree(p);
    return q;
}

 

UINTN heap_used(void)         { return HEAP_SIZE - g_free_bytes; }
UINTN heap_live_bytes(void)   { return g_live_bytes; }
UINTN heap_live_blocks(void)  { return g_live_blocks; }
UINTN heap_free_blocks(void)  { return g_free_blocks_n; }
UINTN heap_capacity(void)     { return HEAP_SIZE; }

UINTN heap_largest_free(void) {
    UINTN best = 0;
    for (HeapBlock *b = g_free_head; b; b = b->next) {
        UINTN payload = b->size - HEAP_HDR_SIZE;
        if (payload > best) best = payload;
    }
    return best;
}
