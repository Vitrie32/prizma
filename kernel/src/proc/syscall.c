#include <prizma/proc.h>
#include <prizma/arch.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/version.h>
#include <prizma/vfs.h>
#include <prizma/file.h>
#include <prizma/net.h>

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
    /* SYSCALL loads CS=0x08, SS=0x10. SYSRET (64-bit) loads CS=base+16, SS=base+8. The base carries
     * RPL 3 itself (0x13): AMD CPUs copy it into SS as is, so 0x10 would leave user SS at RPL 0
     * and the next iretq to user mode faults. */
    wrmsr(MSR_STAR, ((uint64_t)(0x10 | 3) << 48) | ((uint64_t)GDT_KERNEL_CODE << 32));
    wrmsr(MSR_LSTAR, (uint64_t)syscall_entry);
    wrmsr(MSR_FMASK, 0x700);               /* clear TF, IF, DF on entry */
}

void syscall_set_kernel_stack(uint64_t top) { cpu_kernel_rsp = top; }

/* ---- open files ---- */

static struct file *get_file(struct process *p, int64_t fd) {
    return fd >= 0 && fd < MAX_FDS ? p->fds[fd] : NULL;
}

/* Turns a user path ("Ev:/a", "/a" on the current volume, or "a" relative to cwd) into the
 * kernel's normalized form "/Ev/a". ".." never leaves the volume, like on other systems. */
static int64_t normalize(const char *cwd, const char *path, char *out) {
    char tmp[PRIZMA_PATH_MAX * 2];
    const char *colon = NULL;
    for (const char *p = path; *p && *p != '/'; p++) if (*p == ':') { colon = p; break; }
    size_t vol_len = 0;
    int64_t n;
    if (colon) {
        vol_len = (size_t)(colon - path);
        if (!vol_len) return -PRIZMA_ENOENT;
        n = snprintf(tmp, sizeof(tmp), "/%.*s/%s", (int)vol_len, path, colon + 1);
    } else {
        const char *v = cwd + 1;
        while (v[vol_len] && v[vol_len] != '/') vol_len++;
        n = path[0] == '/' ? snprintf(tmp, sizeof(tmp), "/%.*s%s", (int)vol_len, v, path)
                           : snprintf(tmp, sizeof(tmp), "%s/%s", cwd, path);
    }
    if (n < 0 || n >= (int64_t)sizeof(tmp)) return -PRIZMA_ENAMETOOLONG;
    size_t len = 0, floor = vol_len + 1; /* "/Vol" is as high as ".." goes */
    out[0] = 0;
    for (char *p = tmp; *p;) {
        while (*p == '/') p++;
        if (!*p) break;
        char *start = p;
        while (*p && *p != '/') p++;
        size_t seg = (size_t)(p - start);
        if (seg == 1 && start[0] == '.') continue;
        if (seg == 2 && start[0] == '.' && start[1] == '.') {
            if (len > floor) {
                while (len && out[len - 1] != '/') len--;
                if (len) len--;
                out[len] = 0;
            }
            continue;
        }
        if (len + 1 + seg >= PRIZMA_PATH_MAX) return -PRIZMA_ENAMETOOLONG;
        out[len++] = '/';
        memcpy(out + len, start, seg);
        len += seg;
        out[len] = 0;
    }
    if (!len) { out[0] = '/'; out[1] = 0; len = 1; }
    return (int64_t)len;
}

static int64_t copy_path(char *dst, uint64_t user_path) {
    char raw[PRIZMA_PATH_MAX];
    int64_t n = strncpy_from_user(raw, (const char *)user_path, PRIZMA_PATH_MAX);
    if (n < 0) return n;
    if (n == 0) return -PRIZMA_ENOENT;
    return normalize(process_current()->cwd, raw, dst);
}

static int64_t sys_chdir(struct process *p, uint64_t user_path) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    struct vnode *n = vfs_lookup(path);
    if (!n) return -PRIZMA_ENOENT;
    if (n->type != PRIZMA_TYPE_DIR) return -PRIZMA_ENOTDIR;
    memcpy(p->cwd, path, sizeof(p->cwd));
    return 0;
}

static int64_t sys_getcwd(struct process *p, uint64_t user_buf, uint64_t size) {
    /* "/Ev/Belgeler" -> "Ev:/Belgeler" */
    char out[PRIZMA_PATH_MAX + 2];
    const char *v = p->cwd + 1, *slash = v;
    while (*slash && *slash != '/') slash++;
    int len = snprintf(out, sizeof(out), "%.*s:%s", (int)(slash - v), v, *slash ? slash : "/");
    if (len < 0 || size < (uint64_t)len + 1) return -PRIZMA_ENAMETOOLONG;
    int r = copy_to_user((void *)user_buf, out, (uint64_t)len + 1);
    return r ? r : len;
}

/* ---- system calls ---- */

static int64_t sys_write(struct process *p, int64_t fd, uint64_t buf, uint64_t len) {
    struct file *f = get_file(p, fd);
    if (!f) return -PRIZMA_EBADF;
    if (f->kind == FILE_PIPE_READ) return -PRIZMA_EBADF;
    if (f->kind == FILE_VNODE && !(f->flags & (PRIZMA_O_WRITE | PRIZMA_O_APPEND))) return -PRIZMA_EBADF;
    if (!user_range_ok(buf, len, false)) return -PRIZMA_EFAULT;
    char chunk[256];
    for (uint64_t done = 0; done < len;) {
        uint64_t n = len - done < sizeof(chunk) ? len - done : sizeof(chunk);
        if (copy_from_user(chunk, (const void *)(buf + done), n)) return -PRIZMA_EFAULT;
        if (f->kind == FILE_SOCKET) {
            mutex_lock(&net_lock);
            int64_t w = f->tcp ? tcp_write(f->tcp, chunk, n) : -PRIZMA_EPIPE;
            mutex_unlock(&net_lock);
            if (w < 0) return done ? (int64_t)done : w;
            done += (uint64_t)w;
            if ((uint64_t)w < n) return (int64_t)done;
            continue;
        }
        if (f->kind == FILE_VNODE) {
            if (f->flags & PRIZMA_O_APPEND) f->offset = f->node->size;
            int64_t w = vfs_write(f->node, f->offset, chunk, n);
            if (w < 0) return done ? (int64_t)done : w;
            f->offset += (uint64_t)w;
            done += (uint64_t)w;
            if ((uint64_t)w < n) return (int64_t)done;
            continue;
        }
        if (f->kind == FILE_PIPE_WRITE) {
            int64_t w = pipe_write(f->pipe, chunk, n);
            if (w < 0) return done ? (int64_t)done : w;
            done += (uint64_t)w;
            if ((uint64_t)w < n) return (int64_t)done; /* interrupted by kill */
            continue;
        }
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
    int64_t n;
    if (f->kind == FILE_CONSOLE) n = tty_read(chunk, len);
    else if (f->kind == FILE_PIPE_READ) n = pipe_read(f->pipe, chunk, len);
    else if (f->kind == FILE_SOCKET) {
        mutex_lock(&net_lock);
        n = f->tcp ? tcp_read(f->tcp, chunk, len) : 0;
        mutex_unlock(&net_lock);
    }
    else if (f->kind == FILE_VNODE && (f->flags & PRIZMA_O_READ)) n = vfs_read(f->node, f->offset, chunk, len);
    else return -PRIZMA_EBADF;
    if (n <= 0) return n;
    if (copy_to_user((void *)buf, chunk, n)) return -PRIZMA_EFAULT;
    if (f->kind == FILE_VNODE) f->offset += n;
    return n;
}

static int64_t sys_open(struct process *p, uint64_t user_path, uint64_t flags) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    if (!flags) flags = PRIZMA_O_READ;
    if (flags & ~(uint64_t)(PRIZMA_O_READ | PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC | PRIZMA_O_APPEND))
        return -PRIZMA_EINVAL;
    int fd = 0;
    while (fd < MAX_FDS && p->fds[fd]) fd++;
    if (fd == MAX_FDS) return -PRIZMA_EMFILE;
    struct file *f = kzalloc(sizeof(*f));
    if (!f) return -PRIZMA_ENOMEM;
    struct vnode *node;
    int r = vfs_open(path, (uint32_t)flags, &node);
    if (r) { kfree(f); return r; }
    f->kind = FILE_VNODE;
    f->refs = 1;
    f->node = node;
    f->flags = (uint32_t)flags;
    p->fds[fd] = f;
    return fd;
}

static int64_t sys_path_op(uint64_t user_path, int (*op)(const char *)) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    return op(path);
}

static int64_t sys_rename(uint64_t user_from, uint64_t user_to) {
    char from[PRIZMA_PATH_MAX], to[PRIZMA_PATH_MAX];
    int64_t err = copy_path(from, user_from);
    if (err >= 0) err = copy_path(to, user_to);
    if (err < 0) return err;
    return vfs_rename(from, to);
}

static int64_t sys_seek(struct process *p, int64_t fd, int64_t offset, int64_t whence) {
    struct file *f = get_file(p, fd);
    if (!f) return -PRIZMA_EBADF;
    if (f->kind != FILE_VNODE) return -PRIZMA_EINVAL;
    int64_t base = whence == PRIZMA_SEEK_SET ? 0 : whence == PRIZMA_SEEK_CUR ? (int64_t)f->offset
                 : whence == PRIZMA_SEEK_END ? (int64_t)f->node->size : -1;
    if (base < 0 || base + offset < 0) return -PRIZMA_EINVAL;
    f->offset = (uint64_t)(base + offset);
    return (int64_t)f->offset;
}

static int64_t sys_close(struct process *p, int64_t fd) {
    struct file *f = get_file(p, fd);
    if (!f) return -PRIZMA_EBADF;
    file_close(f);
    p->fds[fd] = NULL;
    return 0;
}

static int64_t sys_spawn(struct process *p, uint64_t user_path, uint64_t user_argv, uint64_t user_fds) {
    struct file *fds[3] = { NULL, NULL, NULL };
    if (user_fds) {
        int nums[3];
        if (copy_from_user(nums, (const void *)user_fds, sizeof(nums))) return -PRIZMA_EFAULT;
        for (int i = 0; i < 3; i++) {
            if (nums[i] == -1) continue;
            fds[i] = get_file(p, nums[i]);
            if (!fds[i]) return -PRIZMA_EBADF;
        }
    }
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
        result = process_spawn_fds(path, (const char *const *)argv, p, fds);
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
    /* Growing only moves the break: pages are allocated when first touched (process_fault_in).
     * Shrinking gives back whatever was allocated above the new end. */
    uint64_t old_top = ALIGN_UP(old, PAGE_SIZE), new_top = ALIGN_UP(new_brk, PAGE_SIZE);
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

static int64_t sys_fb_map(struct process *p, uint64_t user_out) {
    if (!user_range_ok(user_out, sizeof(struct prizma_fb_info), true)) return -PRIZMA_EFAULT;
    struct prizma_fb_info info;
    int64_t r = display_map(p, &info);
    if (r < 0) return r;
    return copy_to_user((void *)user_out, &info, sizeof(info));
}

static int64_t copy_name(char *dst, uint64_t user_name) {
    int64_t n = strncpy_from_user(dst, (const char *)user_name, 32);
    if (n < 0) return n;
    return n == 0 ? -PRIZMA_EINVAL : n;
}

static int64_t sys_register(struct process *p, uint64_t user_name) {
    char name[32];
    int64_t n = copy_name(name, user_name);
    if (n < 0) return n;
    uint64_t f = irq_save();
    int r = ipc_register(p, name);
    irq_restore(f);
    return r;
}

static int64_t sys_lookup(uint64_t user_name) {
    char name[32];
    int64_t n = copy_name(name, user_name);
    if (n < 0) return n;
    uint64_t f = irq_save();
    int r = ipc_lookup(name);
    irq_restore(f);
    return r;
}

static int64_t sys_send(struct process *p, int64_t pid, uint64_t user_msg, uint64_t len) {
    if (len > PRIZMA_MSG_MAX) return -PRIZMA_EINVAL;
    void *buf = kmalloc(len + 1);
    if (!buf) return -PRIZMA_ENOMEM;
    int64_t r = copy_from_user(buf, (const void *)user_msg, len);
    if (r == 0) r = ipc_send((int)pid, (uint32_t)p->pid, buf, (uint32_t)len);
    kfree(buf);
    return r;
}

static int64_t sys_recv(uint64_t user_out, int64_t timeout_ms) {
    if (!user_range_ok(user_out, sizeof(struct prizma_msg), true)) return -PRIZMA_EFAULT;
    uint32_t sender, len;
    void *m = ipc_receive(timeout_ms, &sender, &len);
    if (!m) return -PRIZMA_ETIMEDOUT;
    struct prizma_msg *out = (struct prizma_msg *)user_out;
    int64_t r = copy_to_user(&out->sender, &sender, 4);
    if (!r) r = copy_to_user(&out->len, &len, 4);
    if (!r) r = copy_to_user(out->data, ipc_message_data(m), len);
    kfree(m);
    return r;
}

static int64_t sys_pipe(struct process *p, uint64_t user_fds) {
    if (!user_range_ok(user_fds, 2 * sizeof(int), true)) return -PRIZMA_EFAULT;
    int fds[2] = { -1, -1 };
    for (int fd = 0, n = 0; fd < MAX_FDS && n < 2; fd++) if (!p->fds[fd]) fds[n++] = fd;
    if (fds[1] < 0) return -PRIZMA_EMFILE;
    struct file *r, *w;
    int err = pipe_create(&r, &w);
    if (err) return err;
    p->fds[fds[0]] = r;
    p->fds[fds[1]] = w;
    return copy_to_user((void *)user_fds, fds, sizeof(fds));
}

static int64_t sys_time(uint64_t user_out) {
    struct prizma_time t;
    rtc_read(&t);
    return copy_to_user((void *)user_out, &t, sizeof(t));
}

static int64_t sys_set_layout(uint64_t user_name) {
    if (!user_name) return 0;
    char name[8];
    int64_t n = strncpy_from_user(name, (const char *)user_name, sizeof(name));
    if (n < 0) return n;
    return keyboard_set_layout(name) ? 0 : -PRIZMA_EINVAL;
}

static int64_t sys_socket(struct process *p, uint64_t type) {
    if (type != PRIZMA_SOCK_TCP) return -PRIZMA_EINVAL;
    if (!netif.present) return -PRIZMA_ENETDOWN;
    int fd = 0;
    while (fd < MAX_FDS && p->fds[fd]) fd++;
    if (fd == MAX_FDS) return -PRIZMA_EMFILE;
    struct file *f = kzalloc(sizeof(*f));
    if (!f) return -PRIZMA_ENOMEM;
    mutex_lock(&net_lock);
    f->tcp = tcp_open();
    mutex_unlock(&net_lock);
    if (!f->tcp) { kfree(f); return -PRIZMA_ENOMEM; }
    f->kind = FILE_SOCKET;
    f->refs = 1;
    p->fds[fd] = f;
    return fd;
}

static int64_t sys_connect(struct process *p, int64_t fd, uint64_t ip, uint64_t port, uint64_t timeout) {
    struct file *f = get_file(p, fd);
    if (!f || f->kind != FILE_SOCKET) return -PRIZMA_EBADF;
    if (port == 0 || port > 65535) return -PRIZMA_EINVAL;
    mutex_lock(&net_lock);
    int r = tcp_connect(f->tcp, (uint32_t)ip, (uint16_t)port, timeout ? (uint32_t)timeout : 10000);
    mutex_unlock(&net_lock);
    return r;
}

static int64_t sys_resolve(uint64_t user_name, uint64_t user_ip) {
    char name[256];
    int64_t n = strncpy_from_user(name, (const char *)user_name, sizeof(name));
    if (n <= 0) return n ? n : -PRIZMA_EINVAL;
    if (!user_range_ok(user_ip, 4, true)) return -PRIZMA_EFAULT;
    uint32_t ip = 0;
    mutex_lock(&net_lock);
    int r = dns_resolve(name, &ip);
    mutex_unlock(&net_lock);
    if (r) return r;
    return copy_to_user((void *)user_ip, &ip, 4);
}

static int64_t sys_netinfo(uint64_t user_out) {
    struct prizma_netinfo info = { .up = netif.up, .ip = netif.ip, .netmask = netif.netmask,
                                   .gateway = netif.gateway, .dns = netif.dns, .rx_packets = netif.rx, .tx_packets = netif.tx };
    memcpy(info.mac, netif.mac, 6);
    return copy_to_user((void *)user_out, &info, sizeof(info));
}

static int64_t sys_ping(uint64_t ip, uint64_t timeout) {
    if (!netif.up) return -PRIZMA_ENETDOWN;
    mutex_lock(&net_lock);
    int r = net_ping((uint32_t)ip, timeout ? (uint32_t)timeout : 3000);
    mutex_unlock(&net_lock);
    return r;
}

/* Waits until one of the descriptors (or the mailbox) is ready. Sleeps on poll_waiters, which
 * every pipe, mailbox and socket change wakes; the 250 ms cap only covers a wake-up that lands
 * between the check and the sleep. */
static int64_t sys_poll(struct process *p, uint64_t user_fds, uint64_t count, int64_t timeout) {
    if (count > 64) return -PRIZMA_EINVAL;
    struct prizma_pollfd fds[64];
    if (copy_from_user(fds, (const void *)user_fds, count * sizeof(fds[0]))) return -PRIZMA_EFAULT;
    uint64_t deadline = timeout >= 0 ? timer_uptime_ms() + (uint64_t)timeout : UINT64_MAX;
    for (;;) {
        int ready = 0;
        for (uint64_t i = 0; i < count; i++) {
            uint16_t ev = 0;
            if (fds[i].fd == PRIZMA_POLL_MAILBOX) ev = p->mbox_head ? PRIZMA_POLL_IN : 0;
            else {
                struct file *f = get_file(p, fds[i].fd);
                if (!f) ev = PRIZMA_POLL_IN;              /* a bad fd reports ready so read returns EBADF */
                else if (f->kind == FILE_SOCKET) { mutex_lock(&net_lock); ev = tcp_poll_events(f->tcp); mutex_unlock(&net_lock); }
                else if (f->kind == FILE_PIPE_READ) ev = (f->pipe->head != f->pipe->tail || !f->pipe->writers) ? PRIZMA_POLL_IN : 0;
                else ev = PRIZMA_POLL_IN | PRIZMA_POLL_OUT;
            }
            fds[i].revents = ev & (fds[i].events | PRIZMA_POLL_IN);
            if (fds[i].revents) ready++;
        }
        if (ready || timer_uptime_ms() >= deadline || p->killed) {
            if (copy_to_user((void *)user_fds, fds, count * sizeof(fds[0]))) return -PRIZMA_EFAULT;
            return ready;
        }
        uint64_t now = timer_uptime_ms(), wait = deadline - now < 250 ? deadline - now : 250;
        uint64_t fl = irq_save();
        waitqueue_sleep_timeout(&poll_waiters, wait ? wait : 1);
        irq_restore(fl);
    }
}

static int64_t sys_map_file(struct process *p, uint64_t user_path, uint64_t user_size) {
    char path[PRIZMA_PATH_MAX];
    int64_t err = copy_path(path, user_path);
    if (err < 0) return err;
    if (user_size && !user_range_ok(user_size, 8, true)) return -PRIZMA_EFAULT;
    struct vnode *node = vfs_lookup(path);
    if (!node) return -PRIZMA_ENOENT;
    if (node->type != PRIZMA_TYPE_FILE) return -PRIZMA_EISDIR;
    if (!node->data) return -PRIZMA_EPERM;   /* only immutable system files can be shared safely */
    if (!p->mapf_next) p->mapf_next = MAPF_USER_BASE;
    uint64_t addr = p->mapf_next, pages = DIV_ROUND_UP(node->size, PAGE_SIZE);
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t frame = pagecache_get(node, i);
        if (!frame || !vmm_map_in(p->space, addr + i * PAGE_SIZE, frame, VMM_USER | VMM_NX)) {
            if (frame) pmm_free(frame);
            for (uint64_t j = 0; j < i; j++) pmm_free(vmm_unmap_in(p->space, addr + j * PAGE_SIZE));
            return -PRIZMA_ENOMEM;
        }
    }
    p->mapf_next += (pages + 1) * PAGE_SIZE;
    uint64_t size = node->size;
    if (user_size && copy_to_user((void *)user_size, &size, 8)) return -PRIZMA_EFAULT;
    return (int64_t)addr;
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
    case SYS_OPEN:     r = sys_open(p, f->rdi, f->rsi); break;
    case SYS_DISPLAY_MODE: {
        struct prizma_fb_info info;
        if (!user_range_ok(f->rdx, sizeof(info), true)) { r = -PRIZMA_EFAULT; break; }
        r = display_set_mode(p, (uint32_t)f->rdi, (uint32_t)f->rsi, &info);
        if (!r) r = copy_to_user((void *)f->rdx, &info, sizeof(info));
        break;
    }
    case SYS_SET_GSBASE:
        if (f->rdi >= USER_TOP) { r = -PRIZMA_EINVAL; break; }
        thread_current()->gs_base = f->rdi;
        __asm__ volatile("wrmsr" :: "c"(0xC0000101), "a"((uint32_t)f->rdi), "d"((uint32_t)(f->rdi >> 32)));
        r = 0;
        break;
    case SYS_MAP_FILE: r = sys_map_file(p, f->rdi, f->rsi); break;
    case SYS_SOCKET:   r = sys_socket(p, f->rdi); break;
    case SYS_CONNECT:  r = sys_connect(p, (int64_t)f->rdi, f->rsi, f->rdx, f->r10); break;
    case SYS_RESOLVE:  r = sys_resolve(f->rdi, f->rsi); break;
    case SYS_NETINFO:  r = sys_netinfo(f->rdi); break;
    case SYS_PING:     r = sys_ping(f->rdi, f->rsi); break;
    case SYS_POLL:     r = sys_poll(p, f->rdi, f->rsi, (int64_t)f->rdx); break;
    case SYS_CHDIR:    r = sys_chdir(p, f->rdi); break;
    case SYS_GETCWD:   r = sys_getcwd(p, f->rdi, f->rsi); break;
    case SYS_MKDIR:    r = sys_path_op(f->rdi, vfs_mkdir); break;
    case SYS_UNLINK:   r = sys_path_op(f->rdi, vfs_unlink); break;
    case SYS_RENAME:   r = sys_rename(f->rdi, f->rsi); break;
    case SYS_SEEK:     r = sys_seek(p, (int64_t)f->rdi, (int64_t)f->rsi, (int64_t)f->rdx); break;
    case SYS_POWER:    if (f->rdi == PRIZMA_POWER_REBOOT) power_reboot(); else if (f->rdi == PRIZMA_POWER_OFF) power_off(); r = -PRIZMA_EINVAL; break;
    case SYS_CLOSE:    r = sys_close(p, (int64_t)f->rdi); break;
    case SYS_GETPID:   r = p->pid; break;
    case SYS_SPAWN:    r = sys_spawn(p, f->rdi, f->rsi, 0); break;
    case SYS_SPAWN_FDS: r = sys_spawn(p, f->rdi, f->rsi, f->rdx); break;
    case SYS_WAITPID:  r = sys_waitpid((int64_t)(int32_t)f->rdi, f->rsi); break;
    case SYS_SLEEP:    thread_sleep_ms(f->rdi); r = 0; break;
    case SYS_YIELD:    thread_yield(); r = 0; break;
    case SYS_READDIR:  r = sys_readdir(f->rdi, f->rsi, f->rdx); break;
    case SYS_STAT:     r = sys_stat(f->rdi, f->rsi); break;
    case SYS_SBRK:     r = sys_sbrk(p, (int64_t)f->rdi); break;
    case SYS_UPTIME:   r = (int64_t)timer_uptime_ms(); break;
    case SYS_SYSINFO:  r = sys_sysinfo(f->rdi); break;
    case SYS_PROCLIST: r = sys_proclist(f->rdi, f->rsi); break;
    case SYS_FB_MAP:   r = sys_fb_map(p, f->rdi); break;
    case SYS_SHM_CREATE: r = shm_create(p, f->rdi); break;
    case SYS_SHM_MAP:  r = shm_map(p, (int)f->rdi); break;
    case SYS_SHM_UNMAP: r = shm_unmap(p, (int)f->rdi); break;
    case SYS_REGISTER: r = sys_register(p, f->rdi); break;
    case SYS_LOOKUP:   r = sys_lookup(f->rdi); break;
    case SYS_SEND:     r = sys_send(p, (int64_t)(int32_t)f->rdi, f->rsi, f->rdx); break;
    case SYS_RECV:     r = sys_recv(f->rdi, (int64_t)f->rsi); break;
    case SYS_PIPE:     r = sys_pipe(p, f->rdi); break;
    case SYS_KILL:     r = process_kill((int)f->rdi); break;
    case SYS_TIME:     r = sys_time(f->rdi); break;
    case SYS_SET_LAYOUT: r = sys_set_layout(f->rdi); break;
    default:           r = -PRIZMA_ENOSYS; break;
    }
    process_check_killed();
    cli();
    f->rax = (uint64_t)r;
}
