/* hand/instructions.s -- the instruction forms chibicc does not emit.
 *
 * chibicc's code generator covers the integer subset a C program needs, and
 * the oracle test proves the assembler agrees with GNU as on all of it.  This
 * file covers the NEIGHBOURS: the memory addressing forms with an index and
 * a scale, the sixteen- and eight-bit forms of everything, the shift and
 * multiply and divide instructions, and every conditional jump and setcc.
 *
 * It is assembled by both and the bytes are compared, exactly like the
 * chibicc-generated cases.
 */

  .text
  .globl entry
entry:
  /* --- memory addressing: base, index, scale, displacement --- */
  mov  %rax, (%rbx)
  mov  %rax, 8(%rbx)
  mov  %rax, -8(%rbx)
  mov  %rax, (%rbx,%rcx)
  mov  %rax, (%rbx,%rcx,2)
  mov  %rax, (%rbx,%rcx,4)
  mov  %rax, (%rbx,%rcx,8)
  mov  %rax, 16(%rbx,%rcx,4)
  mov  %rax, (%rbx,%rcx,4)
  mov  (%rbx,%rcx,8), %rax
  mov  16(%rsp,%rbp,2), %rdx
  mov  %eax, (%r12,%r13,4)
  mov  %r14, (%r15)

  /* --- the rip-relative form --- */
  mov  data_sym(%rip), %rax
  lea  data_sym(%rip), %rbx
  mov  text_sym(%rip), %rcx

  /* --- sizes --- */
  movb $1, %al
  movb $1, %bl
  movb $1, %dil
  movb $1, %r10b
  movw $1, %ax
  movw $1, %di
  movl $1, %eax
  movl $1, %r8d
  movq $1, %rax
  movq $1, %r15
  mov  %al, %dil
  mov  %dil, %al
  mov  %ax, %dx
  mov  %eax, %r9d
  mov  %rax, %r10
  mov  %bl, 1(%rbx)
  mov  %r10b, 1(%rbx)

  /* --- the extend forms --- */
  movzbl %al, %eax
  movzbq %al, %rax
  movzwl %ax, %eax
  movzwq %ax, %rax
  movsbl %al, %eax
  movsbq %al, %rax
  movswl %ax, %eax
  movswq %ax, %rax
  movsxd %eax, %rax
  movsxd (%rax), %rax
  movzbq %al, %rax
  movsbq %al, %rax
  movswq %ax, %rax

  /* --- arithmetic, every width --- */
  add  %edi, %eax
  add  %rdi, %rax
  add  %edi, (%rbx)
  add  %edi, 4(%rbx)
  add  $1, %eax
  add  $1, %rax
  add  $1, %al
  add  $1, (%rbx)
  add  $0x1234, %eax
  add  $0x1234, %rax
  sub  %edi, %eax
  sub  %rdi, %rax
  and  %edi, %eax
  and  %rdi, %rax
  or   %edi, %eax
  or   %rdi, %rax
  xor  %edi, %eax
  xor  %rdi, %rax
  cmp  %edi, %eax
  cmp  %rdi, %rax
  cmp  $0, %eax
  cmp  $0, %rax
  cmp  $0x1234, %eax
  cmp  $0x1234, %rax
  test %eax, %eax
  test %rax, %rax
  test $1, %eax
  test $1, %rax
  neg  %eax
  neg  %rax
  not  %eax
  not  %rax
  inc  %eax
  inc  %rax
  dec  %eax
  dec  %rax
  imul %edi, %eax
  imul %rdi, %rax
  mul  %eax
  mul  %rax
  div  %eax
  div  %rax
  idiv %eax
  idiv %rax
  cdq
  cqo
  cwd
  cwde
  cdqe

  /* --- shifts --- */
  shl  $1, %eax
  shl  $1, %rax
  shl  $8, %eax
  shl  $8, %rax
  shl  $31, %rax
  shl  %cl, %eax
  shl  %cl, %rax
  shr  $1, %eax
  shr  $8, %rax
  shr  %cl, %rax
  sar  $1, %eax
  sar  $8, %rax
  sar  %cl, %rax

  /* --- the stack and the calls --- */
  push %rax
  push %rbp
  push %r15
  pop  %rax
  pop  %r15
  call *%rax
  call *(%rax)
  call text_sym
  jmp  *%rax
  jmp  *(%rax)
  jmp  text_sym
  leave
  ret

  /* --- the conditional jumps, short and long --- */
  je   short_target
  jne  short_target
  jl   short_target
  jle  short_target
  jg   short_target
  jge  short_target
  ja   short_target
  jae  short_target
  jb   short_target
  jbe  short_target
  js   short_target
  jns  short_target
  jp   short_target
  jnp  short_target
  jmp  short_target

  /* --- the set forms --- */
  sete %al
  setne %al
  setl %al
  setle %al
  setg %al
  setge %al
  seta %al
  setae %al
  setb %al
  setbe %al
  sets %al
  setns %al
  setp %al
  setnp %al
  sete %r10b

  /* --- the string operations --- */
  rep stosb
  rep stosw
  rep stosl
  rep stosq

  /* --- the atomic one --- */
  lock cmpxchg %rdx, (%rdi)
  xchg %rax, (%rdi)

  /* a long stretch, so that the branches above are all OUT of range of the
   * short form and have to be five bytes */
  .space 400, 0x90

long_target:
  je   long_target
  jne  long_target
  jl   long_target
  jle  long_target
  jg   long_target
  jge  long_target
  ja   long_target
  jae  long_target
  jb   long_target
  jbe  long_target
  js   long_target
  jns  long_target
  jp   long_target
  jnp  long_target
  jmp  long_target

short_target:
  ret

text_sym:
  ret

  .data
  .align 8
data_sym:
  .quad 0
  .quad 0
  .align 4
  .byte 1, 2, 3, 4
  .word 0x1234
  .long 0x12345678
  .quad 0x1122334455667788
  .zero 16
