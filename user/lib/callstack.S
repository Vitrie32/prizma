/* void *call_on_stack(void *stack, size_t size, void *(*fn)(void *), void *arg)
 * Calls fn(arg) with the stack pointer at the top of the given block and returns its result. */
.text
.globl call_on_stack
.type call_on_stack,@function
call_on_stack:
    push %rbp
    mov %rsp, %rbp
    lea (%rdi,%rsi), %rax
    and $-16, %rax
    mov %rax, %rsp
    mov %rcx, %rdi
    call *%rdx
    mov %rbp, %rsp
    pop %rbp
    ret
.size call_on_stack, .-call_on_stack
.section .note.GNU-stack,"",@progbits
