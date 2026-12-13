.section .text.start,"ax",@progbits
.globl _start
.type _start,@function
_start:
    xor %ebp, %ebp
    mov (%rsp), %rdi
    lea 8(%rsp), %rsi
    call main
    mov %eax, %edi
    call exit
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
