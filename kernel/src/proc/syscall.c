#include <prizma/proc.h>
#include <prizma/arch.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/version.h>
#include <prizma/vfs.h>

struct syscall_frame {
    uint64_t rax, r9, r8, r10, rdx, rsi, rdi, rip, rflags, rsp;
};

extern uint64_t cpu_kernel_rsp;
void syscall_entry(void);

#define MSR_EFER  0xC0000080
#define MSR_STAR  0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_FMASK 0xC0000084

static inline void wrmsr(uint32_t msr, uint64_t v) {
    __asm__ volatile("wrmsr" :: "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

void syscall_init(void) {
    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | 1);  /* SCE */
    /* SYSCALL loads CS=0x08, SS=0x10. SYSRET (64-bit) loads CS=0x10+16=0x20, SS=0x10+8=0x18, RPL 3. */
    wrmsr(MSR_STAR, ((uint64_t)0x10 << 48) | ((uint64_t)GDT_KERNEL_CODE << 32));
    wrmsr(MSR_LSTAR, (uint64_t)syscall_entry);
    wrmsr(MSR_FMASK, 0x700);               /* clear TF, IF, DF on entry */
}

void syscall_set_kernel_stack(uint64_t top) { cpu_kernel_rsp = top; }

/* ---- open files ---- */

enum file_kind { FILE_CONSOLE, FILE_VNODE };
struct file {
    enum file_kind kind;
    struct vnode *node;
    uint64_t offset;
};

static struct file console = { .kind = FILE_CONSOLE };

struct file *file_console(void) { return &console; }
void file_close(struct file *f) { if (f != &console) kfree(f); }

static struct file *get_file(struct process *p, int64_t fd) {
    return fd >= 0 && fd < MAX_FDS ? p->fds[fd] : NULL;
}

static int64_t copy_path(char *dst, uint64_t user_path) {
    int64_t n = strncpy_from_user(dst, (const char *)user_path, PRIZMA_PATH_MAX);
    if (n < 0) return n;
    if (dst[0] != '/') return -PRIZMA_ENOENT;
    return n;
}

/* ---- system calls ---- */

static int64_t sys_write(struct process *p, int64_t fd, uint64_t buf, uint64_t len) {
    struct file *f = get_file(p, fd);
    if (!f) return -PRIZMA_EBADF;
    if (f->kind != FILE_CONSOLE) return -PRIZMA_EBADF; /* read-only file system */
    if (!user_range_ok(buf, len, false)) return -PRIZMA_EFAULT;
    char chunk[256];
    for (uint64_t done = 0; done < len;) {
        uint64_t n = len - done < sizeof(chunk) ? len - done : sizeof(chunk);
        if (copy_from_user(chunk, (const void *)(buf + done), n)) return -PRIZMA_EFAULT;
        uint64_t fl = irq_save();
        for (uint64_t i = 0; i < n; i++) kputc(chunk[i]);
        irq_restore(fl);
        done += n;
    }
    return (int64_t)len;
}

static int64_t sys_read(struct process *p, int64_t fd, uint64_t buf, uint64_t len) {
    struct file *f = get_file(p, fd);
    if (!f) return -PRIZMA_EBADF;
    if (!user_range_ok(buf, len, true)) return -PRIZMA_EFAULT;
    char chunk[512];
    if (len > sizeof(chunk)) len = sizeof(chunk);
    int64_t n = f->kind == FILE_CONSOLE ? tty_read(chunk, len) : vfs_read(f->node, f->offset, chunk, len);
    if (n <= 0) return n;
    if (copy_to_user((void *)buf, chunk, n)) return -PRIZMA_EFAULT;
    if (f->kind == FILE_VNODE) f->offset += n;
    return n;
}

static int64_t sys_open(struct process *p, uint64_t user_path) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    struct vnode *node = vfs_lookup(path);
    if (!node) return -PRIZMA_ENOENT;
    if (node->type == PRIZMA_TYPE_DIR) return -PRIZMA_EISDIR;
    for (int fd = 0; fd < MAX_FDS; fd++) {
        if (p->fds[fd]) continue;
        struct file *f = kzalloc(sizeof(*f));
        if (!f) return -PRIZMA_ENOMEM;
        f->kind = FILE_VNODE;
        f->node = node;
        p->fds[fd] = f;
        return fd;
    }
    return -PRIZMA_EMFILE;
}

static int64_t sys_close(struct process *p, int64_t fd) {
    struct file *f = get_file(p, fd);
    if (!f) return -PRIZMA_EBADF;
    file_close(f);
    p->fds[fd] = NULL;
    return 0;
}

static int64_t sys_spawn(struct process *p, uint64_t user_path, uint64_t user_argv) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;

    char *argv[MAX_ARGS + 1] = { 0 };
    char *strings = kmalloc(MAX_ARGS * 128);
    if (!strings) return -PRIZMA_ENOMEM;
    int64_t result = 0;
    size_t argc = 0;
    while (user_argv && argc < MAX_ARGS) {
        uint64_t ptr;
        if (copy_from_user(&ptr, (const void *)(user_argv + argc * 8), 8)) { result = -PRIZMA_EFAULT; break; }
        if (!ptr) break;
        int64_t n = strncpy_from_user(strings + argc * 128, (const char *)ptr, 128);
        if (n < 0) { result = n; break; }
        argv[argc] = strings + argc * 128;
        argc++;
    }
    if (result == 0) {
        if (argc == 0) argv[0] = path;
        result = process_spawn(path, (const char *const *)argv, p);
    }
    kfree(strings);
    return result;
}

static int64_t sys_waitpid(int64_t pid, uint64_t user_status) {
    if (user_status && !user_range_ok(user_status, sizeof(int), true)) return -PRIZMA_EFAULT;
    int status = 0;
    int r = process_waitpid((int)pid, &status);
    if (r > 0 && user_status && copy_to_user((void *)user_status, &status, sizeof(status))) return -PRIZMA_EFAULT;
    return r;
}

static int64_t sys_readdir(uint64_t user_path, uint64_t index, uint64_t user_out) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    struct vnode *node = vfs_lookup(path);
    if (!node) return -PRIZMA_ENOENT;
    struct prizma_dirent d;
    int r = vfs_readdir(node, index, &d);
    if (r < 0) return r;
    return copy_to_user((void *)user_out, &d, sizeof(d));
}

static int64_t sys_stat(uint64_t user_path, uint64_t user_out) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    struct vnode *node = vfs_lookup(path);
    if (!node) return -PRIZMA_ENOENT;
    struct prizma_stat st = { .type = node->type, .size = node->size };
    return copy_to_user((void *)user_out, &st, sizeof(st));
}

static int64_t sys_sbrk(struct process *p, int64_t incr) {
    uint64_t old = p->brk;
    if (incr == 0) return (int64_t)old;
    uint64_t new_brk = old + incr;
    if ((incr > 0 && new_brk < old) || new_brk < p->brk_start || new_brk - p->brk_start > USER_HEAP_MAX)
        return -PRIZMA_ENOMEM;
    uint64_t old_top = ALIGN_UP(old, PAGE_SIZE), new_top = ALIGN_UP(new_brk, PAGE_SIZE);
    for (uint64_t page = old_top; page < new_top; page += PAGE_SIZE) {
        uint64_t frame = pmm_alloc();
        if (!frame || !vmm_map_in(p->space, page, frame, VMM_USER | VMM_WRITE | VMM_NX)) {
            if (frame) pmm_free(frame);
            for (uint64_t undo = old_top; undo < page; undo += PAGE_SIZE) {
                pmm_free(vmm_unmap_in(p->space, undo));
                p->user_pages--;
            }
            return -PRIZMA_ENOMEM;
        }
        p->user_pages++;
    }
    for (uint64_t page = new_top; page < old_top; page += PAGE_SIZE) {
        uint64_t frame = vmm_unmap_in(p->space, page);
        if (frame) { pmm_free(frame); p->user_pages--; }
    }
    p->brk = new_brk;
    return (int64_t)old;
}

static int64_t sys_sysinfo(uint64_t user_out) {
    struct prizma_sysinfo info = {
        .mem_total = pmm_total_pages() * PAGE_SIZE,
        .mem_free = pmm_free_pages() * PAGE_SIZE,
        .uptime_ms = timer_uptime_ms(),
        .nprocs = (uint32_t)process_count(),
    };
    snprintf(info.version, sizeof(info.version), "%s %s", PRIZMA_NAME, PRIZMA_VERSION);
    return copy_to_user((void *)user_out, &info, sizeof(info));
}

static int64_t sys_proclist(uint64_t user_out, uint64_t max) {
    if (max > 64) max = 64;
    if (!user_range_ok(user_out, max * sizeof(struct prizma_procinfo), true)) return -PRIZMA_EFAULT;
    struct prizma_procinfo *tmp = kmalloc(max * sizeof(*tmp) + 1);
    if (!tmp) return -PRIZMA_ENOMEM;
    size_t n = process_list(tmp, max);
    int64_t r = copy_to_user((void *)user_out, tmp, n * sizeof(*tmp));
    kfree(tmp);
    return r < 0 ? r : (int64_t)n;
}

void syscall_dispatch(struct syscall_frame *f);
void syscall_dispatch(struct syscall_frame *f) {
    struct process *p = process_current();
    sti();
    int64_t r;
    switch (f->rax) {
    case SYS_EXIT:     process_exit((int)f->rdi);
    case SYS_WRITE:    r = sys_write(p, (int64_t)f->rdi, f->rsi, f->rdx); break;
    case SYS_READ:     r = sys_read(p, (int64_t)f->rdi, f->rsi, f->rdx); break;
    case SYS_OPEN:     r = sys_open(p, f->rdi); break;
    case SYS_CLOSE:    r = sys_close(p, (int64_t)f->rdi); break;
    case SYS_GETPID:   r = p->pid; break;
    case SYS_SPAWN:    r = sys_spawn(p, f->rdi, f->rsi); break;
    case SYS_WAITPID:  r = sys_waitpid((int64_t)(int32_t)f->rdi, f->rsi); break;
    case SYS_SLEEP:    thread_sleep_ms(f->rdi); r = 0; break;
    case SYS_YIELD:    thread_yield(); r = 0; break;
    case SYS_READDIR:  r = sys_readdir(f->rdi, f->rsi, f->rdx); break;
    case SYS_STAT:     r = sys_stat(f->rdi, f->rsi); break;
    case SYS_SBRK:     r = sys_sbrk(p, (int64_t)f->rdi); break;
    case SYS_UPTIME:   r = (int64_t)timer_uptime_ms(); break;
    case SYS_SYSINFO:  r = sys_sysinfo(f->rdi); break;
    case SYS_PROCLIST: r = sys_proclist(f->rdi, f->rsi); break;
    default:           r = -PRIZMA_ENOSYS; break;
    }
    cli();
    f->rax = (uint64_t)r;
}
