/* Windows x64 exception support, the parts that need raw registers: capturing and restoring a
 * CONTEXT, and RaiseException (which hands the captured context to seh.c).
 * CONTEXT offsets: flags 0x30, mxcsr 0x34, eflags 0x44, rax 0x78 .. r15 0xF0 (register number
 * order: rax rcx rdx rbx rsp rbp rsi rdi r8-r15), rip 0xF8, xmm0 at 0x1A0, size 0x4D0. */
.text

.globl winx_capture_context
.type winx_capture_context,@function
winx_capture_context:                   /* RtlCaptureContext(rcx = CONTEXT *) */
    pushfq
    mov %rax, 0x78(%rcx)
    mov %rcx, 0x80(%rcx)
    mov %rdx, 0x88(%rcx)
    mov %rbx, 0x90(%rcx)
    lea 16(%rsp), %rax                  /* the caller's stack pointer after our return */
    mov %rax, 0x98(%rcx)
    mov %rbp, 0xA0(%rcx)
    mov %rsi, 0xA8(%rcx)
    mov %rdi, 0xB0(%rcx)
    mov %r8, 0xB8(%rcx)
    mov %r9, 0xC0(%rcx)
    mov %r10, 0xC8(%rcx)
    mov %r11, 0xD0(%rcx)
    mov %r12, 0xD8(%rcx)
    mov %r13, 0xE0(%rcx)
    mov %r14, 0xE8(%rcx)
    mov %r15, 0xF0(%rcx)
    mov 8(%rsp), %rax
    mov %rax, 0xF8(%rcx)                /* rip: where the caller continues */
    mov (%rsp), %rax
    mov %eax, 0x44(%rcx)
    movups %xmm0, 0x1A0(%rcx)
    movups %xmm1, 0x1B0(%rcx)
    movups %xmm2, 0x1C0(%rcx)
    movups %xmm3, 0x1D0(%rcx)
    movups %xmm4, 0x1E0(%rcx)
    movups %xmm5, 0x1F0(%rcx)
    movups %xmm6, 0x200(%rcx)
    movups %xmm7, 0x210(%rcx)
    movups %xmm8, 0x220(%rcx)
    movups %xmm9, 0x230(%rcx)
    movups %xmm10, 0x240(%rcx)
    movups %xmm11, 0x250(%rcx)
    movups %xmm12, 0x260(%rcx)
    movups %xmm13, 0x270(%rcx)
    movups %xmm14, 0x280(%rcx)
    movups %xmm15, 0x290(%rcx)
    stmxcsr 0x34(%rcx)
    movl $0x10001F, 0x30(%rcx)
    popfq
    ret
.size winx_capture_context, .-winx_capture_context

.globl winx_restore_context
.type winx_restore_context,@function
winx_restore_context:                   /* RtlRestoreContext(rcx = CONTEXT *, rdx = EXCEPTION_RECORD *): does not return */
    movups 0x1A0(%rcx), %xmm0
    movups 0x1B0(%rcx), %xmm1
    movups 0x1C0(%rcx), %xmm2
    movups 0x1D0(%rcx), %xmm3
    movups 0x1E0(%rcx), %xmm4
    movups 0x1F0(%rcx), %xmm5
    movups 0x200(%rcx), %xmm6
    movups 0x210(%rcx), %xmm7
    movups 0x220(%rcx), %xmm8
    movups 0x230(%rcx), %xmm9
    movups 0x240(%rcx), %xmm10
    movups 0x250(%rcx), %xmm11
    movups 0x260(%rcx), %xmm12
    movups 0x270(%rcx), %xmm13
    movups 0x280(%rcx), %xmm14
    movups 0x290(%rcx), %xmm15
    ldmxcsr 0x34(%rcx)
    mov 0x98(%rcx), %r11                /* new stack pointer */
    mov 0xF8(%rcx), %rax
    mov %rax, -8(%r11)                  /* the return address `ret` will pop */
    mov 0x78(%rcx), %rax
    mov 0x88(%rcx), %rdx
    mov 0x90(%rcx), %rbx
    mov 0xA0(%rcx), %rbp
    mov 0xA8(%rcx), %rsi
    mov 0xB0(%rcx), %rdi
    mov 0xB8(%rcx), %r8
    mov 0xC0(%rcx), %r9
    mov 0xC8(%rcx), %r10
    mov 0xD8(%rcx), %r12
    mov 0xE0(%rcx), %r13
    mov 0xE8(%rcx), %r14
    mov 0xF0(%rcx), %r15
    lea -8(%r11), %rsp
    mov 0xD0(%rcx), %r11
    mov 0x80(%rcx), %rcx
    ret
.size winx_restore_context, .-winx_restore_context

/* RaiseException(code, flags, nargs, args): capture the caller's registers (nothing has been
 * touched yet, so the callee-saved ones are the caller's), then call seh_raise(code, flags,
 * nargs, args, context) in seh.c. Frame: 32 shadow bytes, the fifth argument, the CONTEXT. */
.globl winx_raise_exception
.type winx_raise_exception,@function
winx_raise_exception:
    sub $1288, %rsp
    mov %rcx, 1296(%rsp)                /* keep the arguments in the caller's home slots */
    mov %rdx, 1304(%rsp)
    mov %r8, 1312(%rsp)
    mov %r9, 1320(%rsp)
    lea 48(%rsp), %rcx
    call winx_capture_context
    lea 1296(%rsp), %rax                /* rsp as it was before the call */
    mov %rax, 48+0x98(%rsp)
    mov 1288(%rsp), %rax                /* the return address */
    mov %rax, 48+0xF8(%rsp)
    mov 1296(%rsp), %rcx
    mov 1304(%rsp), %rdx
    mov 1312(%rsp), %r8
    mov 1320(%rsp), %r9
    lea 48(%rsp), %rax
    mov %rax, 32(%rsp)
    call seh_raise
    add $1288, %rsp
    ret
.size winx_raise_exception, .-winx_raise_exception
/* RtlUnwindEx(target_frame, target_ip, record, retval, context, history): like RaiseException, the
 * registers at entry are captured, so the unwinder can step over this host code when a handler
 * called from here raises again. Calls seh_unwind_ex(..., entry_context); never returns.
 * Frame: 32 shadow bytes, arguments 5-7, then the CONTEXT at 64. */
.globl winx_unwind_ex
.type winx_unwind_ex,@function
winx_unwind_ex:
    sub $1304, %rsp
    mov %rcx, 1312(%rsp)
    mov %rdx, 1320(%rsp)
    mov %r8, 1328(%rsp)
    mov %r9, 1336(%rsp)
    lea 64(%rsp), %rcx
    call winx_capture_context
    lea 1312(%rsp), %rax
    mov %rax, 64+0x98(%rsp)
    mov 1304(%rsp), %rax
    mov %rax, 64+0xF8(%rsp)
    mov 1312(%rsp), %rcx
    mov 1320(%rsp), %rdx
    mov 1328(%rsp), %r8
    mov 1336(%rsp), %r9
    mov 1344(%rsp), %rax                /* the caller's fifth argument */
    mov %rax, 32(%rsp)
    mov 1352(%rsp), %rax                /* and the sixth */
    mov %rax, 40(%rsp)
    lea 64(%rsp), %rax
    mov %rax, 48(%rsp)
    call seh_unwind_ex
    ud2
.size winx_unwind_ex, .-winx_unwind_ex
.section .note.GNU-stack,"",@progbits
