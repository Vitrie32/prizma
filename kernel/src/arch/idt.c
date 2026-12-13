#include <prizma/arch.h>
#include <prizma/drivers.h>
#include <prizma/log.h>
#include <prizma/proc.h>
#include <prizma/sched.h>

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} PACKED;

struct idtr { uint16_t limit; uint64_t base; } PACKED;

static struct idt_entry idt[256];
static interrupt_handler_t handlers[256];
extern const uint64_t isr_stub_table[256];

static const char *const exception_names[32] = {
    "Divide Error", "Debug", "NMI", "Breakpoint", "Overflow", "BOUND Range Exceeded",
    "Invalid Opcode", "Device Not Available", "Double Fault", "Coprocessor Segment Overrun",
    "Invalid TSS", "Segment Not Present", "Stack-Segment Fault", "General Protection Fault",
    "Page Fault", "Reserved", "x87 Floating-Point", "Alignment Check", "Machine Check",
    "SIMD Floating-Point", "Virtualization", "Control Protection", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved", "Hypervisor Injection", "VMM Communication",
    "Security", "Reserved",
};

static void set_gate(uint8_t vec, uint64_t handler, uint8_t ist, uint8_t type_attr) {
    idt[vec] = (struct idt_entry){
        .offset_low = handler & 0xFFFF,
        .selector = GDT_KERNEL_CODE,
        .ist = ist,
        .type_attr = type_attr,
        .offset_mid = (handler >> 16) & 0xFFFF,
        .offset_high = handler >> 32,
    };
}

void idt_init(void) {
    for (int v = 0; v < 256; v++) {
        uint8_t ist = v == 8 ? 1 : v == 2 ? 2 : 0;
        set_gate(v, isr_stub_table[v], ist, 0x8E); /* present, DPL0, interrupt gate */
    }
    struct idtr idtr = { sizeof(idt) - 1, (uint64_t)idt };
    __asm__ volatile("lidt %0" :: "m"(idtr));
}

void interrupt_register(uint8_t vector, interrupt_handler_t handler) { handlers[vector] = handler; }

void irq_register(uint8_t irq, interrupt_handler_t handler) {
    handlers[IRQ_BASE + irq] = handler;
    pic_unmask(irq);
}

static NORETURN void exception_panic(struct interrupt_frame *f) {
    kprintf("\n\x1b[91m*** CPU exception %lu: %s (error 0x%lx)\x1b[0m\n",
            f->vector, exception_names[f->vector], f->error_code);
    if (f->vector == 14) {
        kprintf("    fault address 0x%016lx (%s, %s, %s%s)\n", read_cr2(),
                f->error_code & 1 ? "protection" : "not present",
                f->error_code & 2 ? "write" : "read",
                f->error_code & 4 ? "user" : "kernel",
                f->error_code & 16 ? ", instruction fetch" : "");
    }
    kprintf("    RIP %016lx  CS %04lx  RFLAGS %016lx\n", f->rip, f->cs, f->rflags);
    kprintf("    RSP %016lx  SS %04lx\n", f->rsp, f->ss);
    kprintf("    RAX %016lx  RBX %016lx  RCX %016lx\n", f->rax, f->rbx, f->rcx);
    kprintf("    RDX %016lx  RSI %016lx  RDI %016lx\n", f->rdx, f->rsi, f->rdi);
    kprintf("    RBP %016lx  R8  %016lx  R9  %016lx\n", f->rbp, f->r8, f->r9);
    kprintf("    R10 %016lx  R11 %016lx  R12 %016lx\n", f->r10, f->r11, f->r12);
    kprintf("    R13 %016lx  R14 %016lx  R15 %016lx\n", f->r13, f->r14, f->r15);
    kprintf("    CR2 %016lx  CR3 %016lx\n", read_cr2(), read_cr3());
    if (!(f->cs & 3)) {
        uint64_t *sp = (uint64_t *)f->rsp;
        kprintf("    stack: %lx %lx %lx %lx %lx\n", sp[0], sp[1], sp[2], sp[3], sp[4]);
    }
    panic("unhandled CPU exception");
}

void interrupt_dispatch(struct interrupt_frame *f);
void interrupt_dispatch(struct interrupt_frame *f) {
    uint64_t v = f->vector;
    if (v >= IRQ_BASE && v < IRQ_BASE + 16) {
        uint8_t irq = v - IRQ_BASE;
        /* Spurious IRQ7/IRQ15: check the in-service register before acknowledging. */
        if (irq == 7 || irq == 15) {
            uint16_t cmd = irq == 7 ? 0x20 : 0xA0;
            uint8_t isr;
            __asm__ volatile("outb %0, %1" :: "a"((uint8_t)0x0B), "Nd"(cmd));
            __asm__ volatile("inb %1, %0" : "=a"(isr) : "Nd"(cmd));
            if (!(isr & 0x80)) { if (irq == 15) pic_eoi(0); return; }
        }
        if (handlers[v]) handlers[v](f);
        pic_eoi(irq);
        sched_preempt_point();
        if (f->cs & 3) process_check_killed();
        return;
    }
    if (handlers[v]) { handlers[v](f); return; }
    if (v == 14 && (f->cs & 3) && !(f->error_code & 1) && process_fault_in(read_cr2())) return;
    if (v < 32 && (f->cs & 3)) process_fault(v, exception_names[v], f->rip, read_cr2());
    if (v < 32) exception_panic(f);
    kprintf("unexpected interrupt vector %lu\n", v);
}
