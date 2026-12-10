#ifndef CPU_H
#define CPU_H

#include "../lib/efi.h"

 
typedef struct {
    UINT64 r15, r14, r13, r12, r11, r10, r9, r8;
    UINT64 rbp, rdi, rsi, rdx, rcx, rbx, rax;
    UINT64 vector;
    UINT64 error_code;
    UINT64 rip, cs, rflags, rsp, ss;
} CpuRegs;

void cpu_init(void);
void cpu_fpu_init(void);
void cpu_syscall_init(void);
void cpu_enable_irq0(void);
void cpu_test_breakpoint(void);
void cpu_test_undefined(void);
void cpu_test_page_fault(void);

#endif
