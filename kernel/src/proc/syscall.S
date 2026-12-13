.intel_syntax noprefix

.section .bss
.align 8
.global cpu_kernel_rsp
cpu_kernel_rsp: .quad 0     /* kernel stack top of the running thread, set by the scheduler */
cpu_user_rsp:   .quad 0     /* scratch: user rsp between entry and the first push */

.section .text

/* `syscall` lands here with interrupts off (FMASK clears IF), rcx = user rip, r11 = user rflags.
 * Single CPU: the scratch slot is safe because nothing can run before the user rsp is pushed. */
.global syscall_entry
syscall_entry:
    mov [rip + cpu_user_rsp], rsp
    mov rsp, [rip + cpu_kernel_rsp]
    push qword ptr [rip + cpu_user_rsp]
    push r11
    push rcx
    push rdi
    push rsi
    push rdx
    push r10
    push r8
    push r9
    push rax
    mov rdi, rsp            /* struct syscall_frame *, 16-byte aligned (10 pushes) */
    call syscall_dispatch   /* runs with interrupts enabled, returns with them disabled */
    pop rax
    pop r9
    pop r8
    pop r10
    pop rdx
    pop rsi
    pop rdi
    pop rcx
    pop r11
    pop rsp
    sysretq

/* void enter_user_mode(uint64_t rip, uint64_t rsp): first entry into ring 3 for a new process. */
.global enter_user_mode
enter_user_mode:
    cli
    push 0x1B               /* ss: user data | RPL 3 */
    push rsi                /* rsp */
    push 0x202              /* rflags: IF */
    push 0x23               /* cs: user code | RPL 3 */
    push rdi                /* rip */
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq
