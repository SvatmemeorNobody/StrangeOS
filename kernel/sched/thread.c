#include "thread.h"
#include "../kernel.h"
#include "../cpu/pit.h"
#include "../lib/console/fbcon.h"

extern void switch_to(Thread *prev, Thread *next);
extern void thread_entry_trampoline(void);

static Thread  g_pool[THREAD_MAX];
static Thread *g_current;
static int     g_next_id;

static UINT64 g_stack_pool[THREAD_MAX][THREAD_STACK_SIZE / 8]
    __attribute__((aligned(16)));

 
static UINT8 g_fpu_pool[THREAD_MAX][512] __attribute__((aligned(64)));

 
static void fpu_area_init(UINT8 *a) {
    for (int i = 0; i < 512; i++) a[i] = 0;
    a[0] = 0x7F; a[1] = 0x03;            /* FCW  at offset 0 */
    a[4] = 0x80; a[5] = 0x1F;            /* MXCSR at offset 4: 0x1F80 */
    a[6] = 0x00; a[7] = 0x00;
}

static void fpu_save(void *area) {
    __asm__ __volatile__("fxsave64 (%0)" :: "r"(area) : "memory");
}

static void fpu_restore(void *area) {
    __asm__ __volatile__("fxrstor64 (%0)" :: "r"(area) : "memory");
}

 
static void switch_to_fpu(Thread *prev, Thread *next) {
    fpu_save((void *)prev->fpu_area);
    switch_to(prev, next);
    fpu_restore((void *)next->fpu_area);
}

static void name_set(Thread *t, const char *name) {
    int i = 0;
    while (name && name[i] && i < 23) { t->name[i] = name[i]; i++; }
    t->name[i] = 0;
}

 
static Thread *pick_next(void) {
    if (!g_current) return 0;
    int start = (g_current->slot + 1) % THREAD_MAX;
    for (int i = 0; i < THREAD_MAX; i++) {
        int idx = (start + i) % THREAD_MAX;
        Thread *t = &g_pool[idx];
        if (t->state == TH_STATE_READY) return t;
    }
    return 0;
}

void thread_init(void) {
    for (int i = 0; i < THREAD_MAX; i++) {
        g_pool[i].state = TH_STATE_UNUSED;
        g_pool[i].slot  = i;
    }
    g_next_id = 0;

    Thread *b = &g_pool[BOOT_SLOT];
    b->rsp           = 0;              /* saved on first switch away */
    b->stack_base    = 0;              /* boot reuses the firmware stack */
    b->stack_size    = 0;
    b->id            = g_next_id++;
    b->state         = TH_STATE_RUNNING;
    b->wake_at_ticks = 0;
    b->wq_next       = 0;
    b->fpu_area      = (UINT64)(UINTN)&g_fpu_pool[BOOT_SLOT][0];
    fpu_area_init((UINT8 *)(UINTN)b->fpu_area);
    name_set(b, "boot");

    g_current = b;
}

static Thread *alloc_slot(void) {
    for (int i = 1; i < THREAD_MAX; i++) {   /* skip 0, reserved for boot */
        if (g_pool[i].state == TH_STATE_UNUSED ||
            g_pool[i].state == TH_STATE_DEAD)
            return &g_pool[i];
    }
    return 0;
}

Thread *thread_create(const char *name, ThreadFn fn, void *arg) {
    Thread *t = alloc_slot();
    if (!t) return 0;

    int slot = t->slot;
    UINT64 *stk = &g_stack_pool[slot][THREAD_STACK_SIZE / 8];

     
    *--stk = 0;                                    /* pad */
    *--stk = 0;                                    /* pad */
    *--stk = (UINT64)(UINTN)arg;                   /* arg -> rcx */
    *--stk = (UINT64)(UINTN)fn;                    /* fn  -> rax */
    *--stk = (UINT64)(UINTN)thread_entry_trampoline;
    *--stk = 0;                                    /* rbp */
    *--stk = 0;                                    /* rbx */
    *--stk = 0;                                    /* rdi */
    *--stk = 0;                                    /* rsi */
    *--stk = 0;                                    /* r12 */
    *--stk = 0;                                    /* r13 */
    *--stk = 0;                                    /* r14 */
    *--stk = 0;                                    /* r15 */
    *--stk = 0x202;                                /* rflags: IF=1 */

    t->rsp           = (UINT64)(UINTN)stk;
    t->stack_base    = (UINT64)(UINTN)&g_stack_pool[slot][0];
    t->stack_size    = THREAD_STACK_SIZE;
    t->id            = g_next_id++;
    t->state         = TH_STATE_READY;
    t->wake_at_ticks = 0;
    t->wq_next       = 0;
    t->fpu_area      = (UINT64)(UINTN)&g_fpu_pool[slot][0];
    fpu_area_init((UINT8 *)(UINTN)t->fpu_area);
    name_set(t, name);

    return t;
}

void thread_yield(void) {
    Thread *prev = g_current;
    if (!prev) return;

    /* Present any console output that has piled up, on a rate limit.
     *
     * The scheduler is the right place to drive this: it runs in every phase of
     * the boot and it is the only thing that keeps ticking while the kernel is
     * busy doing something else. Without it the console sits unflushed between
     * fbcon_puts calls, which is exactly what "the log does not appear" looks
     * like from the other side. */
    extern void fbcon_tick(void);
    fbcon_tick();

    Thread *next = pick_next();
    if (!next || next == prev) return;

    if (prev->state == TH_STATE_RUNNING) prev->state = TH_STATE_READY;
    next->state = TH_STATE_RUNNING;
    g_current = next;

    switch_to_fpu(prev, next);
}

void thread_exit(void) {
    Thread *t = g_current;
    if (!t || t->slot == BOOT_SLOT) {
        /* Boot does not exit. */
        for (;;) __asm__ __volatile__("hlt");
    }

    t->state = TH_STATE_DEAD;

     
    Thread *next;
    while ((next = pick_next()) == 0)
        __asm__ __volatile__("hlt");

    next->state = TH_STATE_RUNNING;
    g_current = next;

    switch_to_fpu(t, next);
    for (;;) __asm__ __volatile__("hlt");
}

void thread_sleep_ms(UINTN ms) {
    Thread *t = g_current;
    if (!t) return;

    UINT64 ticks = ((UINT64)ms * PIT_HZ) / 1000;
    if (ticks == 0) ticks = 1;

    t->wake_at_ticks = pit_ticks() + ticks;
    t->state = TH_STATE_BLOCKED;
    thread_yield();

     
    if (t->state == TH_STATE_BLOCKED) {
        while (pit_ticks() < t->wake_at_ticks)
            __asm__ __volatile__("hlt");
        t->state = TH_STATE_RUNNING;
    }
    t->wake_at_ticks = 0;
}

Thread *thread_current(void) { return g_current; }

int thread_count(void) {
    int n = 0;
    for (int i = 0; i < THREAD_MAX; i++)
        if (g_pool[i].state != TH_STATE_UNUSED) n++;
    return n;
}

Thread *thread_at(int idx) {
    int n = 0;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (g_pool[i].state == TH_STATE_UNUSED) continue;
        if (n == idx) return &g_pool[i];
        n++;
    }
    return 0;
}

void thread_tick(void) {
    pit_tick();

    UINT64 now = pit_ticks();
    for (int i = 0; i < THREAD_MAX; i++) {
        Thread *t = &g_pool[i];
        if (t->state == TH_STATE_BLOCKED &&
            t->wake_at_ticks && now >= t->wake_at_ticks) {
            t->wake_at_ticks = 0;
            t->state = TH_STATE_READY;
        }
    }
}

void waitq_init(WaitQueue *q) { q->head = q->tail = 0; }

void waitq_wait(WaitQueue *q) {
    Thread *t = g_current;
    if (!t) return;

    t->wq_next = 0;
    if (q->tail) q->tail->wq_next = t;
    else         q->head = t;
    q->tail = t;

    t->state = TH_STATE_BLOCKED;
    thread_yield();
    t->wq_next = 0;
    t->state = TH_STATE_RUNNING;
}

void waitq_wake_one(WaitQueue *q) {
    Thread *t = q->head;
    if (!t) return;
    q->head = t->wq_next;
    if (!q->head) q->tail = 0;
    t->wq_next = 0;
    t->state = TH_STATE_READY;
}

void waitq_wake_all(WaitQueue *q) {
    while (q->head) waitq_wake_one(q);
}
