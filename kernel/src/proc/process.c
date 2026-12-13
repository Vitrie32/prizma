#include <prizma/proc.h>
#include <prizma/arch.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/vfs.h>

#include <prizma/file.h>

void enter_user_mode(uint64_t rip, uint64_t rsp); /* proc/syscall.S */

static struct process *processes;
static int next_pid = 1;
static struct waitqueue kernel_waiters; /* processes spawned by the kernel (parent NULL) */

void proc_init(void) {}

struct process *process_current(void) {
    struct thread *t = thread_current();
    return t ? t->proc : NULL;
}

static void user_thread_entry(void *arg) {
    struct process *p = arg;
    enter_user_mode(p->entry, p->user_rsp);
}

/* Builds the initial user stack (argc, argv pointers, strings) while p's address space is active.
 * Interrupts stay off so the scheduler cannot switch CR3 underneath us. */
static int setup_stack(struct process *p, const char *const *argv) {
    uint64_t base = USER_STACK_TOP - USER_STACK_EAGER;
    for (uint64_t page = base; page < USER_STACK_TOP; page += PAGE_SIZE) {
        uint64_t frame = pmm_alloc();
        if (!frame || !vmm_map_in(p->space, page, frame, VMM_USER | VMM_WRITE | VMM_NX)) {
            if (frame) pmm_free(frame);
            return -PRIZMA_ENOMEM;
        }
        p->user_pages++;
    }

    size_t argc = 0, strings = 0;
    while (argv && argv[argc] && argc < MAX_ARGS) strings += strlen(argv[argc++]) + 1;
    uint64_t need = ALIGN_UP(strings, 16) + (argc + 2) * 8 + 16;
    if (need > USER_STACK_EAGER / 2) return -PRIZMA_EINVAL;

    uint64_t flags = irq_save();
    uint64_t old = read_cr3();
    write_cr3(p->space);
    char *str = (char *)USER_STACK_TOP;
    uint64_t ptrs[MAX_ARGS];
    for (size_t i = argc; i-- > 0;) {
        size_t n = strlen(argv[i]) + 1;
        str -= n;
        memcpy(str, argv[i], n);
        ptrs[i] = (uint64_t)str;
    }
    uint64_t *sp = (uint64_t *)ALIGN_DOWN((uint64_t)str, 16);
    if ((argc + 2) % 2) sp--;      /* keep rsp 16-byte aligned once argc and argv are pushed */
    *--sp = 0;                     /* argv[argc] */
    for (size_t i = argc; i-- > 0;) *--sp = ptrs[i];
    *--sp = argc;
    p->user_rsp = (uint64_t)sp;
    write_cr3(old);
    irq_restore(flags);
    return 0;
}

int process_spawn(const char *path, const char *const *argv, struct process *parent) {
    return process_spawn_fds(path, argv, parent, NULL);
}

int process_spawn_fds(const char *path, const char *const *argv, struct process *parent, struct file *const fds[3]) {
    struct vnode *node = vfs_lookup(path);
    if (!node) return -PRIZMA_ENOENT;
    if (node->type != PRIZMA_TYPE_FILE) return -PRIZMA_EISDIR;
    char magic[2] = { 0, 0 };
    if (vfs_read(node, 0, magic, 2) == 2 && magic[0] == 'M' && magic[1] == 'Z' && strcmp(path, WINEXE_PATH)) {
        /* A Windows program: run the PE loader with the .exe as its first argument. */
        const char *wargv[MAX_ARGS + 1] = { "winexe", path };
        size_t n = 2;
        for (size_t i = 1; argv && argv[0] && argv[i] && n < MAX_ARGS; i++) wargv[n++] = argv[i];
        wargv[n] = NULL;
        if (!vfs_lookup(WINEXE_PATH)) return -PRIZMA_ENOEXEC;
        return process_spawn_fds(WINEXE_PATH, wargv, parent, fds);
    }

    struct process *p = kzalloc(sizeof(*p));
    if (!p) return -PRIZMA_ENOMEM;
    p->space = vmm_space_create();
    if (!p->space) { kfree(p); return -PRIZMA_ENOMEM; }

    const char *name = argv && argv[0] ? argv[0] : path;
    const char *slash = name;
    for (const char *s = name; *s; s++) if (*s == '/') slash = s + 1;
    strncpy(p->name, slash, sizeof(p->name) - 1);

    /* Programs on the initrd are used in place; others are read into a temporary buffer. */
    const uint8_t *image = node->data;
    uint8_t *loaded = NULL;
    int err = 0;
    if (!image) {
        loaded = kmalloc(node->size ? node->size : 1);
        if (!loaded) err = -PRIZMA_ENOMEM;
        else if (vfs_read(node, 0, loaded, node->size) != (int64_t)node->size) err = -PRIZMA_ENOEXEC;
        image = loaded;
    }
    if (!err) err = elf_load(p, image, node->size, node->data ? node : NULL);
    kfree(loaded);
    if (!err) err = setup_stack(p, argv);
    if (!err) {
        p->thread = thread_create(p->name, user_thread_entry, p, p);
        if (!p->thread) err = -PRIZMA_ENOMEM;
    }
    if (err) {
        vmm_space_destroy(p->space);
        kfree(p);
        return err;
    }

    uint64_t f = irq_save();
    p->pid = next_pid++;
    p->parent = parent;
    for (int i = 0; i < 3; i++) p->fds[i] = file_ref(fds && fds[i] ? fds[i] : file_console());
    strncpy(p->cwd, parent ? parent->cwd : "/" VOL_HOME, sizeof(p->cwd) - 1);
    p->next = processes;
    processes = p;
    irq_restore(f);
    return p->pid;
}

static void unlink_process(struct process *p) {
    for (struct process **pp = &processes; *pp; pp = &(*pp)->next)
        if (*pp == p) { *pp = p->next; return; }
}

void process_free(struct process *p) {
    uint64_t f = irq_save();
    unlink_process(p);
    irq_restore(f);
    kfree(p);
}

/* A zombie nobody will wait for any more. Its thread may still be on the run list (the scheduler
 * frees dead threads one switch later); then reap_dead() frees the process with it. */
static void release_zombie(struct process *c) {
    c->parent = NULL;
    c->orphan = true;
    if (!c->thread) process_free(c);
}

void process_exit(int code) {
    struct process *p = process_current();
    if (!p) panic("process_exit from a kernel thread");

    for (int i = 0; i < MAX_FDS; i++)
        if (p->fds[i]) { file_close(p->fds[i]); p->fds[i] = NULL; }

    shm_release_all(p);
    display_release(p);
    cli();
    ipc_release(p);
    /* Leave the dying address space before freeing it; we keep running on the kernel stack. */
    vmm_switch(vmm_kernel_space());
    vmm_space_destroy(p->space);
    p->space = vmm_kernel_space();
    p->user_pages = 0;

    /* Children that are already zombies can go now; the rest free themselves on exit. */
    for (struct process *c = processes, *next; c; c = next) {
        next = c->next;
        if (c->parent != p) continue;
        if (c->state == PROC_ZOMBIE) release_zombie(c);
        else { c->parent = NULL; c->orphan = true; }
    }

    p->exit_code = code;
    p->state = PROC_ZOMBIE;
    if (p->parent) waitqueue_wake_all(&p->parent->child_exit);
    else waitqueue_wake_all(&kernel_waiters);
    thread_exit();
}

int process_waitpid(int pid, int *status) {
    struct process *self = process_current();
    uint64_t f = irq_save();
    for (;;) {
        if (self->killed) { irq_restore(f); return -PRIZMA_ECHILD; }
        bool any = false;
        for (struct process *c = processes; c; c = c->next) {
            if (c->parent != self || (pid != -1 && c->pid != pid)) continue;
            any = true;
            if (c->state != PROC_ZOMBIE) continue;
            int found = c->pid;
            if (status) *status = c->exit_code;
            release_zombie(c);
            irq_restore(f);
            return found;
        }
        if (!any) { irq_restore(f); return -PRIZMA_ECHILD; }
        waitqueue_sleep(&self->child_exit);
    }
}

int process_kernel_wait(int pid) {
    uint64_t f = irq_save();
    for (;;) {
        struct process *c = processes;
        while (c && c->pid != pid) c = c->next;
        if (!c) { irq_restore(f); return -PRIZMA_ECHILD; }
        if (c->state == PROC_ZOMBIE) {
            int code = c->exit_code;
            release_zombie(c);
            irq_restore(f);
            return code;
        }
        waitqueue_sleep(&kernel_waiters);
    }
}

size_t process_count(void) {
    size_t n = 0;
    for (struct process *p = processes; p; p = p->next) n++;
    return n;
}

size_t process_list(struct prizma_procinfo *out, size_t max) {
    size_t n = 0;
    uint64_t f = irq_save();
    for (struct process *p = processes; p && n < max; p = p->next, n++) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].pid = p->pid;
        out[n].ppid = p->parent ? p->parent->pid : 0;
        out[n].state = p->state == PROC_ZOMBIE ? PRIZMA_PROC_ZOMBIE
                     : (p->thread->state == THREAD_READY || p->thread->state == THREAD_RUNNING) ? PRIZMA_PROC_RUNNING
                     : PRIZMA_PROC_SLEEPING;
        out[n].mem_bytes = p->user_pages * PAGE_SIZE;
        strncpy(out[n].name, p->name, sizeof(out[n].name) - 1);
    }
    irq_restore(f);
    return n;
}

void process_fault(uint64_t vector, const char *name, uint64_t rip, uint64_t addr) {
    struct process *p = process_current();
    if (vector == 14)
        kprintf("\x1b[91m%s[%d]: %s at 0x%lx (rip 0x%lx), killed\x1b[0m\n", p->name, p->pid, name, addr, rip);
    else
        kprintf("\x1b[91m%s[%d]: %s (rip 0x%lx), killed\x1b[0m\n", p->name, p->pid, name, rip);
    process_exit(128 + (int)vector);
}

struct process *process_find(int pid) {
    for (struct process *p = processes; p; p = p->next)
        if (p->pid == pid) return p;
    return NULL;
}

int process_kill(int pid) {
    if (pid == 1) return -PRIZMA_EPERM;
    uint64_t f = irq_save();
    struct process *p = process_find(pid);
    if (!p || p->state != PROC_ALIVE) { irq_restore(f); return -PRIZMA_ESRCH; }
    if (p == process_current()) { irq_restore(f); process_exit(137); }
    p->killed = true;
    if (p->thread) thread_interrupt(p->thread);
    irq_restore(f);
    return 0;
}

void process_check_killed(void) {
    struct process *p = process_current();
    if (p && p->killed) process_exit(137);
}

bool process_fault_in(uint64_t addr) {
    struct process *p = process_current();
    if (!p || addr >= USER_TOP) return false;
    uint64_t page = ALIGN_DOWN(addr, PAGE_SIZE);
    bool stack = page >= USER_STACK_TOP - USER_STACK_SIZE && page < USER_STACK_TOP;
    bool heap = page >= p->lazy_start && page < ALIGN_UP(p->brk, PAGE_SIZE);
    if (!stack && !heap) return false;
    if (vmm_query(p->space, page)) return false;   /* present: a protection fault, not ours */
    uint64_t frame = pmm_alloc();
    if (!frame) return false;
    if (!vmm_map_in(p->space, page, frame, VMM_USER | VMM_WRITE | VMM_NX)) { pmm_free(frame); return false; }
    p->user_pages++;
    return true;
}
