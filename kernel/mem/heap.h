#ifndef HEAP_H
#define HEAP_H

#include "../lib/efi.h"

 

int    heap_init(void);               /* 0 = success */
void  *kmalloc(UINTN size);
void  *kzalloc(UINTN size);            /* kmalloc + zero the payload */
void   kfree(void *p);                 

void  *kcalloc(UINTN count, UINTN size);   /* 0 on overflow or exhaustion */
void  *krealloc(void *p, UINTN size);       

 
UINTN  heap_used(void);               /* arena bytes inside blocks */
UINTN  heap_live_bytes(void);         /* payload handed out to callers */
UINTN  heap_live_blocks(void);        /* number of live allocations */
UINTN  heap_free_blocks(void);        /* number of free-list entries */
UINTN  heap_largest_free(void);        
UINTN  heap_capacity(void);

#endif
