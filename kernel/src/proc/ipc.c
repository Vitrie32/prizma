#include <prizma/proc.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/mm.h>
#include <prizma/drivers.h>

/* Asynchronous messages: every process has a mailbox; send never blocks (full queue = EAGAIN).
 * Services register a name so clients can find their pid. */

#define MAILBOX_MAX 256
#define SERVICES_MAX 16

struct kmsg {
    struct kmsg *next;
    uint32_t sender, len;
    uint8_t data[];
};

static struct { char name[32]; int pid; } services[SERVICES_MAX];

static int enqueue(struct process *p, uint32_t sender, const void *data, uint32_t len) {
    if (p->mbox_count >= MAILBOX_MAX) return -PRIZMA_EAGAIN;
    struct kmsg *m = kmalloc(sizeof(*m) + len);
    if (!m) return -PRIZMA_ENOMEM;
    m->next = NULL;
    m->sender = sender;
    m->len = len;
    memcpy(m->data, data, len);
    if (p->mbox_tail) p->mbox_tail->next = m; else p->mbox_head = m;
    p->mbox_tail = m;
    p->mbox_count++;
    waitqueue_wake_all(&p->mbox_wait);
    waitqueue_wake_all(&poll_waiters);
    return 0;
}

int ipc_send(int pid, uint32_t sender, const void *data, uint32_t len) {
    if (len > PRIZMA_MSG_MAX) return -PRIZMA_EINVAL;
    uint64_t f = irq_save();
    struct process *p = process_find(pid);
    int r = p && p->state == PROC_ALIVE ? enqueue(p, sender, data, len) : -PRIZMA_ESRCH;
    irq_restore(f);
    return r;
}

/* Kernel input events: consecutive mouse motion with the same buttons is merged so a slow
 * display server sees one larger move instead of a full queue. */
void ipc_send_input(int pid, const struct prizma_input_event *ev) {
    uint64_t f = irq_save();
    struct process *p = process_find(pid);
    if (p && p->state == PROC_ALIVE) {
        struct kmsg *t = p->mbox_tail;
        struct prizma_input_event *last = t && t->sender == 0 && t->len == sizeof(*ev) ? (void *)t->data : NULL;
        if (ev->type == PRIZMA_INPUT_MOUSE && last && last->type == PRIZMA_INPUT_MOUSE &&
            last->buttons == ev->buttons && !last->wheel && !ev->wheel && last->absolute == ev->absolute) {
            last->dx += ev->dx;
            last->dy += ev->dy;
            last->x = ev->x;
            last->y = ev->y;
        } else {
            enqueue(p, 0, ev, sizeof(*ev));
        }
    }
    irq_restore(f);
}

/* Waits for a message; returns it (caller kfrees) or NULL on timeout / kill. */
void *ipc_receive(int64_t timeout_ms, uint32_t *sender, uint32_t *len) {
    struct process *p = process_current();
    uint64_t f = irq_save();
    uint64_t deadline = timeout_ms > 0 ? timer_uptime_ms() + (uint64_t)timeout_ms : 0;
    while (!p->mbox_head) {
        if (timeout_ms == 0 || p->killed) { irq_restore(f); return NULL; }
        if (timeout_ms < 0) {
            waitqueue_sleep(&p->mbox_wait);
        } else {
            uint64_t now = timer_uptime_ms();
            if (now >= deadline) { irq_restore(f); return NULL; }
            waitqueue_sleep_timeout(&p->mbox_wait, deadline - now);
        }
    }
    struct kmsg *m = p->mbox_head;
    p->mbox_head = m->next;
    if (!p->mbox_head) p->mbox_tail = NULL;
    p->mbox_count--;
    irq_restore(f);
    *sender = m->sender;
    *len = m->len;
    return m;
}

void *ipc_message_data(void *msg) { return ((struct kmsg *)msg)->data; }

void ipc_release(struct process *p) {
    for (struct kmsg *m = p->mbox_head, *n; m; m = n) { n = m->next; kfree(m); }
    p->mbox_head = p->mbox_tail = NULL;
    p->mbox_count = 0;
    for (int i = 0; i < SERVICES_MAX; i++)
        if (services[i].pid == p->pid) services[i].pid = 0;
}

int ipc_register(struct process *p, const char *name) {
    int free_slot = -1;
    for (int i = 0; i < SERVICES_MAX; i++) {
        if (services[i].pid && strcmp(services[i].name, name) == 0)
            return services[i].pid == p->pid ? 0 : -PRIZMA_EBUSY;
        if (!services[i].pid && free_slot < 0) free_slot = i;
    }
    if (free_slot < 0) return -PRIZMA_ENOMEM;
    strncpy(services[free_slot].name, name, sizeof(services[free_slot].name) - 1);
    services[free_slot].pid = p->pid;
    return 0;
}

int ipc_lookup(const char *name) {
    for (int i = 0; i < SERVICES_MAX; i++)
        if (services[i].pid && strcmp(services[i].name, name) == 0) return services[i].pid;
    return -PRIZMA_ENOENT;
}
