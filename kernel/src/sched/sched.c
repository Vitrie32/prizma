#include <prizma/sched.h>
#include <prizma/arch.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/proc.h>

#define TIMESLICE_TICKS 2 /* 20 ms at 100 Hz */

void switch_context(uint64_t *save_rsp, uint64_t new_rsp);
void thread_trampoline(void);
void sched_thread_started(void);

extern char kernel_stack_top[]; /* arch/entry.S */

static struct thread boot_thread;
static struct thread *current, *idle;
static uint32_t next_tid = 1;
static uint64_t slice_left = TIMESLICE_TICKS;
static bool need_resched, running;

bool sched_running(void) { return running; }
struct thread *thread_current(void) { return current; }

void sched_init(void) {
    boot_thread = (struct thread){ .kstack_top = (uint64_t)kernel_stack_top, .tid = 0,
                                   .state = THREAD_RUNNING, .name = "idle" };
    boot_thread.next_all = &boot_thread;
    current = idle = &boot_thread;
    running = true;
}

static void link_thread(struct thread *t) {
    t->next_all = current->next_all;
    current->next_all = t;
}

struct thread *thread_create(const char *name, void (*fn)(void *), void *arg, struct process *proc) {
    struct thread *t = kzalloc(sizeof(*t));
    if (!t) return NULL;
    t->kstack = kmalloc(KSTACK_SIZE);
    if (!t->kstack) { kfree(t); return NULL; }
    t->kstack_top = (uint64_t)t->kstack + KSTACK_SIZE;
    strncpy(t->name, name, sizeof(t->name) - 1);
    t->proc = proc;

    /* Frame consumed by switch_context: r15 r14 r13 r12 rbx rbp, then the return address. */
    uint64_t *sp = (uint64_t *)t->kstack_top;
    *--sp = (uint64_t)thread_trampoline; /* after ret, rsp = kstack_top: 16-byte aligned */
    *--sp = 0;                          /* rbp */
    *--sp = 0;                          /* rbx */
    *--sp = (uint64_t)fn;               /* r12 */
    *--sp = (uint64_t)arg;              /* r13 */
    *--sp = 0;                          /* r14 */
    *--sp = 0;                          /* r15 */
    t->rsp = (uint64_t)sp;

    uint64_t f = irq_save();
    t->tid = next_tid++;
    t->state = THREAD_READY;
    link_thread(t);
    irq_restore(f);
    return t;
}

/* Frees threads that died since the last switch. Never the current one: we may be on its stack. */
static void reap_dead(void) {
    for (struct thread *prev = current, *t = current->next_all; t != current;) {
        if (t->state == THREAD_DEAD && t != idle) {
            prev->next_all = t->next_all;
            struct process *p = t->proc;
            kfree(t->kstack);
            kfree(t);
            if (p) {
                p->thread = NULL;
                if (p->orphan && p->state == PROC_ZOMBIE) process_free(p);
            }
            t = prev->next_all;
        } else {
            prev = t;
            t = t->next_all;
        }
    }
}

static struct thread *pick_next(void) {
    for (struct thread *t = current->next_all; t != current; t = t->next_all)
        if (t->state == THREAD_READY && t != idle) return t;
    if (current->state == THREAD_RUNNING && current != idle) return current;
    return idle;
}

/* Interrupts must be disabled. */
static void schedule(void) {
    need_resched = false;
    slice_left = TIMESLICE_TICKS;
    struct thread *prev = current, *next = pick_next();
    if (next == prev) {
        if (prev->state == THREAD_READY) prev->state = THREAD_RUNNING;
        return;
    }
    if (prev->state == THREAD_RUNNING) prev->state = THREAD_READY;
    next->state = THREAD_RUNNING;
    current = next;
    tss_set_rsp0(next->kstack_top);
    syscall_set_kernel_stack(next->kstack_top);
    vmm_switch(next->proc ? next->proc->space : vmm_kernel_space());
    switch_context(&prev->rsp, next->rsp);
    reap_dead();
}

void sched_thread_started(void) {
    reap_dead();
    sti();
}

void thread_yield(void) {
    uint64_t f = irq_save();
    schedule();
    irq_restore(f);
}

void thread_sleep_ms(uint64_t ms) {
    uint64_t f = irq_save();
    current->wake_tick = timer_ticks() + DIV_ROUND_UP(ms * TIMER_HZ, 1000);
    current->state = THREAD_SLEEPING;
    schedule();
    irq_restore(f);
}

void thread_exit(void) {
    cli();
    if (current == idle) panic("the idle thread tried to exit");
    current->state = THREAD_DEAD;
    schedule();
    panic("dead thread was scheduled");
}

void sched_tick(uint64_t now) {
    if (!running) return;
    for (struct thread *t = current->next_all;; t = t->next_all) {
        if (t->state == THREAD_SLEEPING && t->wake_tick <= now) { t->state = THREAD_READY; need_resched = true; }
        if (t == current) break;
    }
    if (current == idle || --slice_left == 0) need_resched = true;
}

void sched_preempt_point(void) {
    if (running && need_resched) schedule();
}

void waitqueue_sleep(struct waitqueue *wq) {
    current->state = THREAD_BLOCKED;
    current->next_wait = wq->head;
    wq->head = current;
    schedule();
}

void waitqueue_wake_all(struct waitqueue *wq) {
    uint64_t f = irq_save();
    for (struct thread *t = wq->head; t; t = t->next_wait)
        if (t->state == THREAD_BLOCKED) { t->state = THREAD_READY; need_resched = true; }
    wq->head = NULL;
    irq_restore(f);
}
