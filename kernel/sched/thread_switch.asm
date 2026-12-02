bits 64
section .text

extern thread_exit

; void switch_to(Thread *prev, Thread *next)
; rcx = prev, rdx = next
global switch_to
switch_to:
    push rbp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15
    pushfq

    mov [rcx], rsp
    mov rsp, [rdx]

    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rdi
    pop rbx
    pop rbp
    ret

; Entry point for a freshly-created thread.
; After switch_to's 9 pops + ret, rsp points at [fn][arg][pad][pad].
global thread_entry_trampoline
thread_entry_trampoline:
    pop rax                 ; fn
    pop rcx                 ; arg  (MS x64 ABI first arg)
    sub rsp, 32             ; shadow space + 16-byte alignment for call
    call rax
    call thread_exit
    hlt
