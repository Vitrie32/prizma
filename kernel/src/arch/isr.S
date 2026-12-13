/* Interrupt entry stubs. Every vector pushes (error_code, vector) and jumps to isr_common,
 * which saves the general registers in the order of struct interrupt_frame. */

.intel_syntax noprefix
.section .text

.global gdt_load_segments
gdt_load_segments:
    push 0x08
    lea rax, [rip + 1f]
    push rax
    retfq
1:  mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor ax, ax
    mov fs, ax
    mov gs, ax
    ret

isr_common:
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
    cld
    mov rdi, rsp
    mov rbx, rsp
    and rsp, -16
    call interrupt_dispatch
    mov rsp, rbx
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16
    iretq

/* Vectors 8, 10-14, 17, 21, 29, 30 have a CPU-pushed error code. */
.macro ISR n
isr_stub_\n:
.if (\n == 8) || (\n >= 10 && \n <= 14) || (\n == 17) || (\n == 21) || (\n == 29) || (\n == 30)
.else
    push 0
.endif
    push \n
    jmp isr_common
.endm

.altmacro
.set i, 0
.rept 256
    ISR %i
    .set i, i + 1
.endr

.macro STUB_ADDR n
    .quad isr_stub_\n
.endm

.section .rodata
.global isr_stub_table
isr_stub_table:
.set i, 0
.rept 256
    STUB_ADDR %i
    .set i, i + 1
.endr
