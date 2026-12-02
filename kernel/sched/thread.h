#ifndef THREAD_H
#define THREAD_H

#include "../lib/efi.h"

typedef void (*ThreadFn)(void *arg);

#define THREAD_STACK_SIZE  (16 * 1024)
#define THREAD_MAX         32
#define BOOT_SLOT          0

enum {
    TH_STATE_UNUSED  = 0,
    TH_STATE_READY   = 1,
    TH_STATE_RUNNING = 2,
    TH_STATE_BLOCKED = 3,
    TH_STATE_DEAD    = 4,
};

typedef struct Thread {
    UINT64  rsp;             

    UINT64  stack_base;
    UINT64  stack_size;

    int     id;
    int     slot;           /* index in pool */
    int     state;
    UINT64  wake_at_ticks;

    char    name[24];

     
    UINT64  fpu_area;

    struct Thread *wq_next; /* wait-queue linkage */
} Thread;

void     thread_init(void);
Thread  *thread_create(const char *name, ThreadFn fn, void *arg);
void     thread_yield(void);
void     thread_exit(void) __attribute__((noreturn));
void     thread_sleep_ms(UINTN ms);

Thread  *thread_current(void);
int      thread_count(void);
Thread  *thread_at(int idx);

void     thread_tick(void);

typedef struct {
    Thread *head;
    Thread *tail;
} WaitQueue;

void waitq_init(WaitQueue *q);
void waitq_wait(WaitQueue *q);
void waitq_wake_one(WaitQueue *q);
void waitq_wake_all(WaitQueue *q);

#endif
