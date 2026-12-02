bits 64

section .text

extern isr_dispatch

; ---------- Common handler ----------
isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rbx, rsp            ; frame pointer (callee-saved)
    and rsp, -16            ; 16-byte align
    sub rsp, 32             ; shadow space (MS x64 ABI)
    mov rcx, rbx            ; arg = &CpuRegs
    cld
    call isr_dispatch
    mov rsp, rbx            ; restore

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax

    add rsp, 16             ; drop vector + error_code
    iretq

; ---------- Stubs 0..31 ----------
%macro ISR_NOERR 1
global isr %+ %1
isr %+ %1:
    push qword 0
    push qword %1
    jmp isr_common
%endmacro

%macro ISR_ERR 1
global isr %+ %1
isr %+ %1:
    push qword %1
    jmp isr_common
%endmacro

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; ---------- Stubs 32..255 ----------
%assign vec 32
%rep 224
global isr %+ vec
isr %+ vec:
    push qword 0
    push qword vec
    jmp isr_common
%assign vec vec+1
%endrep

; ---------- Table of all stubs ----------
section .data
global isr_table
isr_table:
%assign vec 0
%rep 256
    dq isr %+ vec
%assign vec vec+1
%endrep
