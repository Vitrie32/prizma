.intel_syntax noprefix
.section .text

/* void switch_context(uint64_t *save_rsp, uint64_t new_rsp)
 * Saves the callee-saved registers on the current stack, stores rsp, and resumes the
 * other thread from the frame it left (or from the frame built by thread_create). */
.global switch_context
switch_context:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    mov [rdi], rsp
    mov rsp, rsi
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

/* First code a new thread runs: r12 = entry function, r13 = its argument. */
.global thread_trampoline
thread_trampoline:
    call sched_thread_started
    mov rdi, r13
    call r12
    call thread_exit
