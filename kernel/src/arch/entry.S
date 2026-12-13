/* Kernel entry point. Limine hands over on a bootloader-owned stack; switch to our own first. */
.intel_syntax noprefix

.section .bss
.align 16
kernel_stack_bottom:
    .skip 65536
.global kernel_stack_top
kernel_stack_top:

.section .text
.global _start
_start:
    lea rsp, [rip + kernel_stack_top]
    xor ebp, ebp
    call kmain
1:  cli
    hlt
    jmp 1b
