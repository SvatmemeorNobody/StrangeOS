#ifndef DBG_H
#define DBG_H

#include "../../lib/efi.h"

/* Kernel debug dump.
 *
 * Written because "rip=0x40000b70" on its own says almost nothing, and the
 * diagnostics that did exist were actively misleading:
 *
 *   - `puts REJECT` named the failure but not the address, so there was nothing
 *     to act on.
 *   - CR2 was printed for faults that do not set it (a #DE leaves whatever the
 *     last page fault wrote), which sent debugging in the wrong direction twice.
 *
 * Everything here goes straight to COM1 via fbcon_dbg() and never touches the
 * GUI back buffer: a dump that depends on the thing that just crashed is not a
 * dump.
 *
 * Frame pointers: the kernel builds at -O2 without -fno-omit-frame-pointer, so
 * backtrace() needs one to be added to CFLAGS to walk the chain. Until then it
 * degrades to printing the single frame it was given rather than pretending.
 */

 
void dbg_dump_regs(const char *ctx);

 
void dbg_backtrace(UINTN rbp, int max_frames);

 
void dbg_note(const char *fmt, ...);

 
void dbg_panic(const char *why) __attribute__((noreturn));

 
void dbg_init(void);

 

typedef struct { UINT32 rva; UINT32 name_off; UINT32 sec; } DbgSym;

extern const char      dbg_sym_blob[];
extern const DbgSym    dbg_sym_tab[];
extern const unsigned  dbg_sym_count;
extern const unsigned  dbg_sym_table_bytes;
 
#define DBG_SEC_TEXT   1
#define DBG_SEC_RDATA  2
#define DBG_SEC_DATA   3

 
int dbg_sym_anchor(const char *name, UINT64 runtime_addr);

 
const char *dbg_sym(UINT64 addr, char *out, int max);

 
void dbg_sym_print(UINT64 addr);

 
int dbg_sym_ready(void);

 
void dbg_sym_status(void);

#endif