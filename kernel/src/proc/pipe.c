#include <prizma/file.h>
#include <prizma/abi.h>
#include <prizma/cpu.h>
#include <prizma/mm.h>
#include <prizma/proc.h>
#include <prizma/net.h>

static struct file console = { .kind = FILE_CONSOLE, .refs = 1 };

struct file *file_console(void) { return &console; }

struct file *file_ref(struct file *f) {
    if (f != &console) f->refs++;
    return f;
}

void file_close(struct file *f) {
    if (f == &console) return;
    uint64_t fl = irq_save();
    bool last = --f->refs == 0;
    if (last && f->pipe) {
        struct pipe *p = f->pipe;
        if (f->kind == FILE_PIPE_READ) p->readers--; else p->writers--;
        waitqueue_wake_all(&p->wait);
    waitqueue_wake_all(&poll_waiters);
        if (p->readers == 0 && p->writers == 0) kfree(p);
    }
    irq_restore(fl);
    if (last && f->kind == FILE_SOCKET && f->tcp) {
        mutex_lock(&net_lock);
        tcp_close(f->tcp);
        mutex_unlock(&net_lock);
    }
    if (last) kfree(f);
}

int pipe_create(struct file **read_end, struct file **write_end) {
    struct pipe *p = kzalloc(sizeof(*p));
    struct file *r = kzalloc(sizeof(*r)), *w = kzalloc(sizeof(*w));
    if (!p || !r || !w) { kfree(p); kfree(r); kfree(w); return -PRIZMA_ENOMEM; }
    p->readers = p->writers = 1;
    *r = (struct file){ .kind = FILE_PIPE_READ, .refs = 1, .pipe = p };
    *w = (struct file){ .kind = FILE_PIPE_WRITE, .refs = 1, .pipe = p };
    *read_end = r;
    *write_end = w;
    return 0;
}

static bool killed(void) {
    struct process *p = process_current();
    return p && p->killed;
}

int64_t pipe_read(struct pipe *p, char *buf, uint64_t len) {
    uint64_t f = irq_save();
    while (p->head == p->tail) {
        if (p->writers == 0 || killed()) { irq_restore(f); return 0; }
        waitqueue_sleep(&p->wait);
    }
    uint64_t n = 0;
    while (n < len && p->tail != p->head) buf[n++] = p->buf[p->tail++ % PIPE_SIZE];
    waitqueue_wake_all(&p->wait);
    waitqueue_wake_all(&poll_waiters);
    irq_restore(f);
    return (int64_t)n;
}

int64_t pipe_write(struct pipe *p, const char *buf, uint64_t len) {
    uint64_t f = irq_save();
    uint64_t done = 0;
    while (done < len) {
        if (p->readers == 0) { irq_restore(f); return done ? (int64_t)done : -PRIZMA_EPIPE; }
        if (killed()) break;
        if (p->head - p->tail == PIPE_SIZE) { waitqueue_sleep(&p->wait); continue; }
        while (done < len && p->head - p->tail < PIPE_SIZE) p->buf[p->head++ % PIPE_SIZE] = buf[done++];
        waitqueue_wake_all(&p->wait);
    waitqueue_wake_all(&poll_waiters);
    }
    irq_restore(f);
    return (int64_t)done;
}
