bits 64

; ===================================================================
;  Ring 3 entry / exit, syscall entry, and the ring 3 exception path.
;
;  Why there is a trampoline at all
;  --------------------------------
;  The .self ABI is a table of plain function pointers that the program
;  calls with `call`. A near call cannot change the privilege level: CPL
;  only changes on a far transfer through a gate, which x86-64 does not
;  offer for calls. So calling the kernel handler directly would execute
;  it *at ring 3*, and the first instruction of any handler that touches
;  supervisor-only memory (its own stack, its own .data) would take a page
;  fault with the "user" bit set -- and the kernel would never be entered
;  at all.
;
;  The way out is to keep the table's shape and change what the addresses
;  in it point at. Each slot now holds the address of a four-byte
;  trampoline (`int $SELF_VEC` / `ret`) on a page that is readable and
;  executable from ring 3 but not writable. `int` through a gate whose DPL
;  is 3 is a real privilege change: the CPU builds the frame on the IST
;  stack named in the TSS and lands in ring 0. The trampoline's `ret` then
;  pops the address the *program's* `call` pushed, so the program's stack
;  pointer ends up exactly where it started. Nothing leaks.
;
;  (An earlier draft of this design went through the table with a plain
;  `call` and picked up 16 bytes of stack drift per syscall on top of
;  staying at CPL 3. Both problems are why this looks the way it does.)
; ===================================================================

section .text


global self_call
global self_call_ring0
global self_user_kill
global self_syscall_entry

; ------------------------------------------------------------------
; void self_call_ring0(void *entry /*rcx*/, void *stack_top /*rdx*/)
;
; The original, pre-ring-3 entry: no privilege change, no iretq. Saves the
; callee-saved registers, switches to the program's stack, calls, and comes
; back when _start's `ret` falls off the end. This is what self_run() uses
; while the TSS/GDT work is unproven -- see STATE.md.
; ------------------------------------------------------------------

; ------------------------------------------------------------------
; Ring 0 exit target.
;
; self_call_ring0() enters a program with `call rcx`, so the matching exit is a
; plain `ret` -- there is no iretq frame to rewrite and no privilege change to
; undo. prog_exit() jumps here at ring 0 precisely because it must NOT go through
; self_user_kill(), which builds a ring 3 frame and iretq's through it; from CPL 0
; that landed on self_kill_panic (cli + hlt) and wedged the machine with the
; desktop never starting.
;
; It loads the kernel stack from the global rather than using rbx, for the same
; reason self_returned does: by the time a program's `ret` gets here, rbx holds
; whatever the program last put in it.
;
; ...and it must then JUMP PAST the epilogue's `mov rsp, rbx`, which is the whole
; subtlety. Loading rsp from the global and then landing on code that overwrites
; rsp with rbx makes the load dead, and leaves the exit depending on rbx. rbx
; looks safe -- self_call_ring0 pushes it before switching stacks and a SysV
; program hands it back -- but at ring 0 a .self calls the kernel handlers
; DIRECTLY, so every SYS->puts is a real MS-ABI call, and MS-ABI treats rbx as
; volatile. rbx is whatever the last handler returned.
;
; The first version jumped to self_call_ring0_epilogue, whose first instruction
; is exactly that mov, and t_exit still round-tripped. t_dyn did not: it makes
; more kernel calls than any earlier ring 0 program and one of them leaves rbx
; elsewhere. The symptom is the worst kind -- the program runs, prints its
; results, reports "prog_exit called", and the machine stops there forever.
; ------------------------------------------------------------------
global self_returned_ring0
self_returned_ring0:
    ; A bare `ret` would be wrong: a .self's _start has no caller -- it runs and
    ; falls off the end -- so RSP points at garbage. The eight pushes from
    ; self_call_ring0 are still there, though, and that is exactly what we want.
    mov  rsp, [rel g_self_kern_rsp]
    jmp  self_call_ring0_restore

; Split out so both the natural return and the prog_exit path reach the same code.
self_call_ring0:
    push rbx
    push rbp
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15

    mov  rbx, rsp
    ; Publish the kernel stack anchor, exactly as the ring 3 entry above does.
    ; self_returned_ring0 needs it: that path deliberately does not trust rbx,
    ; because at ring 0 the program calls the kernel handlers directly and the
    ; MS ABI lets them clobber rbx. Without this line the global still holds
    ; whatever the last ring 3 entry put there -- or 0, if no ring 3 program has
    ; run this boot -- and prog_exit at ring 0 sets rsp to that. t_exit happened
    ; to survive only because its rbx was untouched; t_dyn, which calls the
    ; kernel more, did not.
    mov  [rel g_self_kern_rsp], rsp

    ; THE THREAD POINTER, on the ring 0 path too. A library called directly at
    ; ring 0 reaches its own __thread variables through %fs exactly the same
    ; way a ring 3 one does, so setting the base only on the iretq path made
    ; "works when sandboxed, faults when privileged" -- which reads like a
    ; sandbox bug and is the opposite. wrfsbase needs CR4.FSGSBASE, which
    ; paging_init() sets; see self.c's note on g_self_tcb.
    ;
    ; Through r9 rather than a memory operand: NASM has no memory form for
    ; wrfsbase, and r9 is the one register neither entry path is using --
    ; rax holds the entry point, rbx the kernel stack anchor, r8 the selector
    ; being staged into the frame.
    cmp  qword [rel g_fsgsbase_ok], 0
    je   .no_fs_gs
    mov  r9, [rel g_self_tcb]
    wrfsbase r9
.no_fs_gs:

    mov  rsp, rdx
    and  rsp, -16
    call rcx

; The natural return only: rbx is still the entry rsp here, because we arrived
; straight back through the `call rcx` above and nothing has run in between.
self_call_ring0_epilogue:
    mov  rsp, rbx

; Both paths converge here with rsp already pointing at the eight pushed
; registers. Popping cannot clobber the stack pointer, which is what makes it
; safe for self_returned_ring0 to arrive here without trusting rbx.
self_call_ring0_restore:
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rsi
    pop  rdi
    pop  rbp
    pop  rbx
    ret

; Written by self.c before the first self_call().
extern g_self_kern_rsp          ; kernel RSP inside self_call  (rbx)
extern g_self_user_rsp          ; ring 3 RSP at iretq time
extern g_self_ss                ; ring 3 SS selector
extern g_self_cs                ; ring 3 CS selector
extern g_self_tcb               ; FS base -- the thread pointer, or 0 for none
; g_fsgsbase_ok is 0 when `wrfsbase` is NOT IMPLEMENTED on this CPU. Executing
; it anyway raises #UD (vec 6) inside self_call, three lines after the program
; printed that it loaded -- a ring-0 death with nothing in the message
; pointing at CR4, at this instruction, or at the CPU. Both host CPU models
; here accept the CR4 bit and then trap the instruction, so a successful CR4
; write is not permission to run it. paging_fsgsbase_ok() sets the flag.
extern g_fsgsbase_ok

; MS ABI void fn(UINT64 frame, UINT32 vec), see SelfCallArgs in self.c.
extern self_syscall_dispatch
extern self_exc_dispatch
extern fbcon_dbg

; ------------------------------------------------------------------
; void self_call(void *entry /*rcx*/, void *stack_top /*rdx*/)
;
; Runs a loaded .self at CPL 3 and comes back when its `ret` falls off the
; end of _start. Returns the value self_run() wants to report.
; ------------------------------------------------------------------
global g_self_user_rbx
g_self_user_rbx: dq 0

self_call:
    push rbx
    push rbp
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15

    mov  rbx, rsp                 ; kernel stack anchor, survives the round trip
    mov  [rel g_self_kern_rsp], rsp

    mov  rax, rcx                 ; rax = user entry point
    mov  rcx, rdx                 ; rcx = user stack top
    and  rcx, -16                 ; SysV wants 16-byte alignment at entry
    sub  rcx, 40                  ; room for the iretq frame

    mov  [rel g_self_user_rsp], rcx

    ; iretq pops top-down, so RIP sits at the lowest address.
    mov  r8, rax
    mov  [rcx+0],  r8             ; RIP
    mov  r8, [rel g_self_cs]
    mov  [rcx+8],  r8             ; CS   (ring 3, RPL 3)
    mov  qword [rcx+16], 0x202    ; RFLAGS: IF on (the timer must keep running
                                  ; while a .self is on the CPU), bit 1 always 1
    lea  r8, [rcx+40]
    mov  [rcx+24], r8             ; RSP  after iretq: just above consumed frame
    mov  r8, [rel g_self_ss]
    mov  [rcx+32], r8             ; SS

    ; Interrupts stay enabled on purpose. The TSS makes this safe: an
    ; interrupt taken at ring 3 switches to g_self_kern_rsp's neighbour, the
    ; TSS RSP0 stack, and iretq puts the program back on its own stack. With
    ; interrupts off instead, a .self that parked in wait_key() would stop the
    ; PIT for the whole machine and the desktop could never be driven again.
    ;
    ; FS.base, last thing before the privilege change. It has to be here and
    ; not after: this is a ring 0 instruction, and once the iretq has landed the
    ; program there is no ring 0 left to run one.
    ;
    ; CRITICAL: iretq pops the frame from RSP, not from wherever the stores
    ; above put it. Without this `mov rsp, rcx` the frame is built correctly on
    ; the user stack and then iretq reads the KERNEL stack instead, popping
    ; whatever SS-shaped value is lying there. Observed as #GP error 0xAA18 --
    ; selector index 5443 in a 16-entry GDT.
    cmp  qword [rel g_fsgsbase_ok], 0
    je   .no_fs_gs3
    mov  r9, [rel g_self_tcb]         ; no memory form of wrfsbase in NASM
    wrfsbase r9
.no_fs_gs3:
    mov  rsp, rcx
    sti
    iretq

; The .self returned. self_run()'s caller sees `ret` land here, at CPL 0,
; with RSP back on the kernel stack.
global self_returned
self_returned:
    ; NO cli HERE. We arrive by iretq with RFLAGS 0x202 -- IF already set -- and
    ; this used to `cli` immediately, leaving interrupts off for the rest of the
    ; boot. The PIT stopped firing, thread_tick() never ran, and the desktop hung
    ; after the first .self returned. Unbalanced: self_user_kill's own `cli` is
    ; undone by the iretq's RFLAGS, and this one was undone by nothing.
    ; Take the stack from the global, NOT from rbx. We are arriving here from an
    ; iretq out of ring 3, and rbx at that point holds whatever the USER
    ; PROGRAM last put there -- it is not the kernel's saved rbx. Using it made
    ; the whole epilogue run on an attacker- (or accident-) chosen stack, which
    ; is why the exit triple-faulted with nothing able to print.
    mov  rsp, [rel g_self_kern_rsp]
    mov  qword [rel g_self_user_rsp], 0
    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  rsi
    pop  rdi
    pop  rbp
    pop  rbx
    ret

; ------------------------------------------------------------------
; Terminate the running .self.
;
; The iretq frame built by self_call is still sitting on the program's
; stack, so rewriting its RIP and CS is enough: the next iretq lands at
; self_returned instead, at ring 0, on the kernel stack. That turns "kill
; the program" into "the program returns", which is the only way a
; synchronous loader can stop a program without a scheduler.
; ------------------------------------------------------------------
global self_kill_frame
self_user_kill:
    cli
    mov  rax, [rel g_self_user_rsp]
    test rax, rax
    jz   self_kill_panic          ; no .self is running: nothing to unwind to

    ; rax is ALREADY the frame base. self_call() stored the base itself:
    ;     and  rcx, -16
    ;     sub  rcx, 40          <- rcx becomes the base
    ;     mov  [rel g_self_user_rsp], rcx
    ; so the frame occupies rax+0 .. rax+39. The old `sub rax, 40` built the
    ; exit frame 40 bytes BELOW the entry frame, in memory belonging to neither
    ; the kernel nor the program.
    ;
    ; iretq pops from RSP, so RSP must point at the frame just written -- the
    ; same omission that made self_call() read the kernel stack instead of the
    ; frame it had just built.
    mov  rcx, [rel g_self_kern_rsp]
    mov  [rax+24], rcx            ; RSP -> the kernel stack self_returned wants
    mov  qword [rax+16], 0x202    ; RFLAGS: IF back on, bit 1 always 1
    mov  rcx, self_returned
    mov  [rax+0], rcx             ; RIP
    mov  rcx, cs
    mov  [rax+8], rcx             ; CS (ring 0, already loaded here)
    mov  rcx, ss
    mov  [rax+32], rcx            ; SS (ring 0, already loaded here)
    mov  rsp, rax
    iretq

self_kill_panic:
    cli
    hlt
    jmp  self_kill_panic

; ------------------------------------------------------------------
; Syscall entry: reached by `int SELF_VEC` from the trampoline, so we are
; already at ring 0, on the TSS IST stack, with RSP still pointing at the
; program's own frame.
;
; The MS ABI arguments the program set up before `call` are therefore
; exactly where a plain call would have left them: [rsp] the return address
; into the trampoline, [rsp+8..40) its shadow space, [rsp+40] argument 5.
; RCX/RDX/R8/R9 survived `int` untouched, but two of them are about to be
; used for our own call, so the register arguments are parked in a stash
; block first and the C dispatcher picks them up from there.
; ------------------------------------------------------------------
self_syscall_entry:
    mov  [rel g_self_user_rbx], rbx  ; save the PROGRAM's RBX first -- see below
    mov  rbx, rsp                 ; gate frame, pushed by the CPU on the IST1
                                   ;
                                   ; Saving it is not optional. This handler
                                   ; needs a callee-saved register for the gate
                                   ; frame pointer and RBX is the natural pick,
                                   ; because the C dispatcher preserves it. But
                                   ; RBX is *also* callee-saved in the SysV ABI
                                   ; the .self was compiled for, and iretq
                                   ; restores only RIP/CS/RFLAGS/RSP/SS. Nothing
                                   ; ever put the program's RBX back, so it
                                   ; resumed holding the kernel's gate frame
                                   ; address.
                                   ;
                                   ; Everything that caches a pointer in RBX
                                   ; across a syscall saw this, and it looked
                                   ; like a kernel bug in each case:
                                   ;
                                   ;   - printf keeps its 2-byte putc buffer
                                   ;     there, so the first character of a run
                                   ;     printed and every later one handed the
                                   ;     kernel stack to puts. That is the 48
                                   ;     `puts REJECT`.
                                   ;   - keyraw caches &k for its whole loop, so
                                   ;     the first read_key worked and every one
                                   ;     after it passed the gate frame and was
                                   ;     rejected.
                                   ;
                                   ; The program was never passing a bogus
                                   ; pointer: the compiler was right to reuse
                                   ; RBX, and the stub was wrong to keep it.
                                   ; stack: [rbx]=RIP (trampoline+2), [rbx+8]=CS,
                                   ; [rbx+16]=RFLAGS, [rbx+24]=the PROGRAM's RSP,
                                   ; [rbx+32]=SS. That is exactly the 5-qword
                                   ; frame an iretq back to ring 3 needs, and the
                                   ; frame below (which the handler builds) sits
                                   ; entirely beneath it, so it stays intact.
                                   ;
                                   ; Held in RBX because it is callee-saved: the
                                   ; C dispatcher below may clobber R10 but must
                                   ; preserve RBX. Stashing it in the struct and
                                   ; reloading after the call produced 0x1B -- the
                                   ; CS selector -- which is what every `rsp=0x1B`
                                   ; in an exception dump was actually showing.
    movzx r11, word [rsp+8]       ; CS the CPU pushed = the CALLER's CS.
                                   ; Low 2 bits are the caller's CPL. This is
                                   ; captured before the frame is reused.
    and  rsp, -16
    sub  rsp, 80                  ; 32 shadow + 8*5 stash + 8 pad -> 16-aligned
    mov  [rsp+32], rcx            ; syscall argument 1
    mov  [rsp+40], rdx            ; syscall argument 2
    mov  [rsp+48], r8             ; syscall argument 3
    mov  [rsp+56], r9             ; syscall argument 4
    mov  [rsp+64], rbx            ; the gate frame pointer -- MUST be stored.
                                   ;
                                   ; self_syscall_dispatch() reads the program's
                                   ; stack pointer out of the gate frame (slot 3,
                                   ; the RSP the CPU pushed on the privilege
                                   ; change) to fetch argument 5 and to report
                                   ; where the program was. This store used to be
                                   ; here; when the return path was changed to
                                   ; `mov rsp, rbx` instead of loading the
                                   ; pointer back out of the struct, the store was
                                   ; dropped and the C side kept reading the slot.
                                   ;
                                   ; The symptom was silent and bad: prog_rsp came
                                   ; back as 0, so argument 5 was read from address
                                   ; 0x28, and nothing ever reported which stack
                                   ; the ring 3 code was actually on. Kept in a
                                   ; register instead would be fine for the return
                                   ; path -- it does exactly that -- but the
                                   ; dispatcher needs it, so it has to cross the
                                   ; call.
    mov  [rsp+72], r11            ; the caller's CS (CPL probe)
    mov  rcx, rsp                 ; arg1 = the stash block (P, so shadow[]
                                   ;       lines up with the 32 bytes above)
    xor  edx, edx                 ; arg2 = placeholder, set below
    mov  edx, dword [rbx]         ; arg2 = the trampoline return address
    cld
    call self_syscall_dispatch
    ; After the `call`, rsp = P - 8 (the return address the call pushed).
    ; So [rsp+64] addresses P+56, which is the stash slot for ARGUMENT 4 --
    ; every four-argument syscall resumed the program on whatever the caller
    ; happened to pass in R9, and the iretq then popped its frame from there.
    ; The gate frame pointer was stashed at P+64, i.e. [rsp+72].
    ;
    ; That gate frame is a complete 5-qword iretq frame, already in the right
    ; order (the CPU pushed RIP, CS, RFLAGS, then RSP and SS because this is a
    ; privilege change). Returning through it lands on the trampoline's `ret`
    ; with the program's own RSP, and `ret` then resumes the instruction after
    ; the program's `call`.
    add  rsp, 80
    mov  rsp, rbx                 ; back onto the IST1 gate frame
    ; Put the program's RBX back before leaving. RBX is dead after this (the
    ; iretq is the next instruction), so restoring it costs nothing and cannot
    ; itself be clobbered by the return path.
    mov  rbx, [rel g_self_user_rbx]
    iretq

; ------------------------------------------------------------------
; Ring 3 exception path.
;
; kernel/cpu/isr.asm owns vectors 0..31 and halts the machine on anything
; fatal, which is right at ring 0 and wrong at ring 3: now that the user
; window is a real address range, one stray store from a .self would brick
; the boot where before it merely wrote over kernel memory. self.c
; re-points the 32 exception gates at these stubs -- same DPL 0, same code
; selector, same stack layout, so self_exc_dispatch() can forward a ring 0
; fault to the original isr_dispatch() untouched.
; ------------------------------------------------------------------
global self_exc_common
self_exc_common:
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

    mov  rbx, rsp                 ; frame pointer (callee-saved)
    and  rsp, -16
    sub  rsp, 32                  ; shadow space (MS x64 ABI)
    mov  rcx, rbx                 ; arg = &CpuRegs
    mov  rdx, cs                  ; arg = CS, so C can tell CPL 0 from CPL 3
    cld
    call self_exc_dispatch
    mov  rsp, rbx

    pop  r15
    pop  r14
    pop  r13
    pop  r12
    pop  r11
    pop  r10
    pop  r9
    pop  r8
    pop  rbp
    pop  rdi
    pop  rsi
    pop  rdx
    pop  rcx
    pop  rbx
    pop  rax

    add  rsp, 16                  ; drop vector + error_code
    iretq

; ------------------------------------------------------------------
; Linux SYSCALL entry (LSTAR). Reached from ring 3 via `syscall`.
; CPU state on entry: RCX=user RIP, R11=user RFLAGS, RSP=user RSP,
; CS=KCODE, SS=KDATA (from STAR). IF/TF cleared by SFMASK.
; We swap to a kernel stack, call linux_syscall_dispatch, return via IRETQ.
; ------------------------------------------------------------------
global linux_syscall_entry
extern linux_syscall_dispatch

section .bss
align 16
g_linux_syscall_stack: resb 16384
g_linux_syscall_stack_top:

section .text
linux_syscall_entry:
    ; Save original regs in callee-saved scratch before touching anything.
    mov [rel g_lsx_rax], rax
    mov [rel g_lsx_rdi], rdi
    mov [rel g_lsx_rsi], rsi
    mov [rel g_lsx_rdx], rdx
    mov [rel g_lsx_r10], r10
    mov [rel g_lsx_r8],  r8
    mov [rel g_lsx_r9],  r9
    mov [rel g_lsx_rcx], rcx   ; user RIP
    mov [rel g_lsx_r11], r11   ; user RFLAGS
    mov [rel g_linux_syscall_user_rsp], rsp

    lea rsp, [rel g_linux_syscall_stack_top]
    and rsp, -16

    ; Build iretq frame first (40 bytes) so C can make it killable.
    sub rsp, 40
    mov rax, [rel g_lsx_rcx]
    mov [rsp+0], rax              ; RIP
    mov qword [rsp+8], 0x1B       ; CS = UCODE|3
    mov rax, [rel g_lsx_r11]
    or rax, 0x200                 ; ensure IF on return
    mov [rsp+16], rax             ; RFLAGS
    mov rax, [rel g_linux_syscall_user_rsp]
    mov [rsp+24], rax             ; user RSP
    mov qword [rsp+32], 0x23      ; SS = UDATA|3
    mov [rel g_linux_syscall_frame], rsp

    ; LinuxSyscallArgs (10 qwords) + 32 shadow = 112
    sub rsp, 112
    mov rax, [rel g_lsx_rax]
    mov [rsp+32], rax
    mov rax, [rel g_lsx_rdi]
    mov [rsp+40], rax
    mov rax, [rel g_lsx_rsi]
    mov [rsp+48], rax
    mov rax, [rel g_lsx_rdx]
    mov [rsp+56], rax
    mov rax, [rel g_lsx_r10]
    mov [rsp+64], rax
    mov rax, [rel g_lsx_r8]
    mov [rsp+72], rax
    mov rax, [rel g_lsx_r9]
    mov [rsp+80], rax
    mov rax, [rel g_lsx_rcx]
    mov [rsp+88], rax
    mov rax, [rel g_lsx_r11]
    mov [rsp+96], rax
    mov rax, [rel g_linux_syscall_user_rsp]
    mov [rsp+104], rax

    lea rcx, [rsp+32]
    call linux_syscall_dispatch

    ; RAX = return value. Restore Linux-syscall-preserved regs (all except RAX,RCX,R11).
    mov rdi, [rel g_lsx_rdi]
    mov rsi, [rel g_lsx_rsi]
    mov rdx, [rel g_lsx_rdx]
    mov r10, [rel g_lsx_r10]
    mov r8,  [rel g_lsx_r8]
    mov r9,  [rel g_lsx_r9]
    add rsp, 112
    iretq

section .data
global g_linux_syscall_user_rsp
global g_linux_syscall_frame
g_linux_syscall_user_rsp: dq 0
g_linux_syscall_frame: dq 0
g_lsx_rax: dq 0
g_lsx_rdi: dq 0
g_lsx_rsi: dq 0
g_lsx_rdx: dq 0
g_lsx_r10: dq 0
g_lsx_r8:  dq 0
g_lsx_r9:  dq 0
g_lsx_rcx: dq 0
g_lsx_r11: dq 0

section .text
; ---------- Stubs 0..31, mirroring isr.asm's push order ----------
%macro SELF_NOERR 1
global self_isr %+ %1
self_isr %+ %1:
    push qword 0
    push qword %1
    jmp self_exc_common
%endmacro

%macro SELF_ERR 1
global self_isr %+ %1
self_isr %+ %1:
    push qword %1
    jmp self_exc_common
%endmacro

SELF_NOERR 0
SELF_NOERR 1
SELF_NOERR 2
SELF_NOERR 3
SELF_NOERR 4
SELF_NOERR 5
SELF_NOERR 6
SELF_NOERR 7
SELF_ERR   8
SELF_NOERR 9
SELF_ERR   10
SELF_ERR   11
SELF_ERR   12
SELF_ERR   13
SELF_ERR   14
SELF_NOERR 15
SELF_NOERR 16
SELF_ERR   17
SELF_NOERR 18
SELF_NOERR 19
SELF_NOERR 20
SELF_ERR   21
SELF_NOERR 22
SELF_NOERR 23
SELF_NOERR 24
SELF_NOERR 25
SELF_NOERR 26
SELF_NOERR 27
SELF_NOERR 28
SELF_ERR   29
SELF_ERR   30
SELF_NOERR 31

; ---------- Address table, so self.c can install the gates ----------
section .data
global self_isr_table
self_isr_table:
%assign vec 0
%rep 32
    dq self_isr %+ vec
%assign vec vec+1
%endrep
