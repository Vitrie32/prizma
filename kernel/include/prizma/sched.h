#pragma once
#include <prizma/types.h>

/* Preemptive round-robin scheduler for kernel threads. A user process is a kernel thread
 * that spends most of its life in ring 3 (see proc.h). Single CPU; critical sections
 * disable interrupts. */

enum thread_state { THREAD_READY, THREAD_RUNNING, THREAD_SLEEPING, THREAD_BLOCKED, THREAD_DEAD };

struct process;

struct thread {
    uint64_t rsp;               /* saved kernel stack pointer while switched out */
    uint8_t *kstack;            /* kmalloc'd kernel stack, NULL for the boot thread */
    uint64_t kstack_top;
    uint32_t tid;
    enum thread_state state;
    uint64_t wake_tick;
    char name[32];
    struct process *proc;       /* NULL for kernel threads */
    struct thread *next_all;    /* circular list of every thread */
    struct thread *next_wait;   /* wait queue link */
};

struct waitqueue { struct thread *head; };

#define KSTACK_SIZE (16 * 1024)

void sched_init(void);                    /* the calling (boot) thread becomes the idle thread */
bool sched_running(void);
struct thread *thread_current(void);
struct thread *thread_create(const char *name, void (*fn)(void *), void *arg, struct process *proc);
void thread_yield(void);
void thread_sleep_ms(uint64_t ms);
NORETURN void thread_exit(void);

/* Called from the timer IRQ and at the end of every IRQ. */
void sched_tick(uint64_t now);
void sched_preempt_point(void);

/* Call with interrupts disabled; returns with them disabled. Re-check the condition after waking. */
void waitqueue_sleep(struct waitqueue *wq);
void waitqueue_wake_all(struct waitqueue *wq);
