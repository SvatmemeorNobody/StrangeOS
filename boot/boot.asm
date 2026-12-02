global efi_start
extern kernel_main

section .text
bits 64

efi_start:
    ; RCX = ImageHandle, RDX = SystemTable
    push rbp
    mov  rbp, rsp
    and  rsp, -16
    sub  rsp, 32
    mov  r8, rdx             ; save SystemTable
    mov  rdx, rcx            ; arg2 = ImageHandle
    mov  rcx, r8             ; arg1 = SystemTable
    call kernel_main
    mov  rsp, rbp
    pop  rbp
    ret
