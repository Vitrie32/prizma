#include <prizma/drivers.h>
#include <prizma/arch.h>
#include <prizma/io.h>
#include <prizma/sched.h>

#define PIT_FREQ 1193182

static volatile uint64_t ticks;

static void pit_irq(struct interrupt_frame *f) {
    UNUSED(f);
    ticks++;
    sched_tick(ticks);
}

void pit_init(void) {
    uint16_t divisor = PIT_FREQ / TIMER_HZ;
    outb(0x43, 0x36); /* channel 0, lobyte/hibyte, mode 3 */
    outb(0x40, divisor & 0xFF);
    outb(0x40, divisor >> 8);
    irq_register(0, pit_irq);
}

uint64_t timer_ticks(void) { return ticks; }

uint64_t timer_uptime_ms(void) { return ticks * (1000 / TIMER_HZ); }

void timer_sleep_ms(uint64_t ms) {
    if (sched_running() && read_rflags() & (1 << 9)) { thread_sleep_ms(ms); return; }
    uint64_t end = ticks + DIV_ROUND_UP(ms * TIMER_HZ, 1000);
    while (ticks < end) hlt();
}
