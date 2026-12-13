#pragma once
#include <prizma/types.h>
#include <prizma/cpu.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   0x18
#define GDT_USER_CODE   0x20
#define GDT_TSS         0x28

void gdt_init(void);
void idt_init(void);
void tss_set_rsp0(uint64_t rsp0);

typedef void (*interrupt_handler_t)(struct interrupt_frame *frame);
void interrupt_register(uint8_t vector, interrupt_handler_t handler);
void irq_register(uint8_t irq, interrupt_handler_t handler);
