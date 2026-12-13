/* Windows x64 setjmp/longjmp with the msvcrt jmp_buf layout (256 bytes):
 *   0 frame, 8 rbx, 16 rsp, 24 rbp, 32 rsi, 40 rdi, 48 r12, 56 r13, 64 r14, 72 r15, 80 rip,
 *   88 mxcsr, 92 x87 control word, 96.. xmm6-xmm15.
 * Both functions use the Microsoft convention: buffer in rcx, second argument in rdx. */
.text
.globl winx_setjmp
.type winx_setjmp,@function
winx_setjmp:
    mov %rdx, 0(%rcx)
    mov %rbx, 8(%rcx)
    lea 8(%rsp), %rax           /* stack pointer after the return */
    mov %rax, 16(%rcx)
    mov %rbp, 24(%rcx)
    mov %rsi, 32(%rcx)
    mov %rdi, 40(%rcx)
    mov %r12, 48(%rcx)
    mov %r13, 56(%rcx)
    mov %r14, 64(%rcx)
    mov %r15, 72(%rcx)
    mov (%rsp), %rax
    mov %rax, 80(%rcx)
    stmxcsr 88(%rcx)
    fnstcw 92(%rcx)
    movups %xmm6, 96(%rcx)
    movups %xmm7, 112(%rcx)
    movups %xmm8, 128(%rcx)
    movups %xmm9, 144(%rcx)
    movups %xmm10, 160(%rcx)
    movups %xmm11, 176(%rcx)
    movups %xmm12, 192(%rcx)
    movups %xmm13, 208(%rcx)
    movups %xmm14, 224(%rcx)
    movups %xmm15, 240(%rcx)
    xor %eax, %eax
    ret
.size winx_setjmp, .-winx_setjmp

.globl winx_longjmp
.type winx_longjmp,@function
winx_longjmp:
    mov %edx, %eax
    test %eax, %eax
    jnz 1f
    inc %eax                    /* longjmp(env, 0) makes setjmp return 1 */
1:  mov 8(%rcx), %rbx
    mov 24(%rcx), %rbp
    mov 32(%rcx), %rsi
    mov 40(%rcx), %rdi
    mov 48(%rcx), %r12
    mov 56(%rcx), %r13
    mov 64(%rcx), %r14
    mov 72(%rcx), %r15
    ldmxcsr 88(%rcx)
    fldcw 92(%rcx)
    movups 96(%rcx), %xmm6
    movups 112(%rcx), %xmm7
    movups 128(%rcx), %xmm8
    movups 144(%rcx), %xmm9
    movups 160(%rcx), %xmm10
    movups 176(%rcx), %xmm11
    movups 192(%rcx), %xmm12
    movups 208(%rcx), %xmm13
    movups 224(%rcx), %xmm14
    movups 240(%rcx), %xmm15
    mov 16(%rcx), %rsp
    jmp *80(%rcx)
.size winx_longjmp, .-winx_longjmp
.section .note.GNU-stack,"",@progbits
