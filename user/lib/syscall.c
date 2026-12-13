#include <prizma.h>

#ifdef PRIZMA_HOST
extern int64_t host_syscall(int64_t number, uintptr_t a, uintptr_t b, uintptr_t c);
#define syscall3 host_syscall
#define syscall4(n, a, b, c, d) host_syscall(n, a, b, c)
#else
static inline int64_t syscall3(int64_t number, uintptr_t a, uintptr_t b, uintptr_t c) {
    __asm__ volatile("syscall" : "+a"(number) : "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory", "cc");
    return number;
}

static inline int64_t syscall4(int64_t number, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
    register uintptr_t r10 __asm__("r10") = d;
    __asm__ volatile("syscall" : "+a"(number) : "D"(a), "S"(b), "d"(c), "r"(r10) : "rcx", "r11", "memory", "cc");
    return number;
}
#endif

_Noreturn void exit(int code) {
    syscall3(SYS_EXIT, code, 0, 0);
    __builtin_unreachable();
}

int64_t write(int fd, const void *buf, uint64_t len) {
    return syscall3(SYS_WRITE, fd, (uintptr_t)buf, len);
}

int64_t read(int fd, void *buf, uint64_t len) {
    return syscall3(SYS_READ, fd, (uintptr_t)buf, len);
}

int open(const char *path) { return syscall3(SYS_OPEN, (uintptr_t)path, PRIZMA_O_READ, 0); }
int open_flags(const char *path, uint32_t flags) { return syscall3(SYS_OPEN, (uintptr_t)path, flags, 0); }
int mkdir(const char *path) { return syscall3(SYS_MKDIR, (uintptr_t)path, 0, 0); }
int unlink(const char *path) { return syscall3(SYS_UNLINK, (uintptr_t)path, 0, 0); }
int rename(const char *from, const char *to) { return syscall3(SYS_RENAME, (uintptr_t)from, (uintptr_t)to, 0); }
int64_t seek(int fd, int64_t offset, int whence) { return syscall3(SYS_SEEK, fd, (uintptr_t)offset, whence); }
int power(int what) { return syscall3(SYS_POWER, what, 0, 0); }
int socket(int type) { return syscall3(SYS_SOCKET, type, 0, 0); }
int connect(int fd, uint32_t ip, uint16_t port, uint32_t timeout_ms) { return syscall4(SYS_CONNECT, fd, ip, port, timeout_ms); }
int resolve(const char *host, uint32_t *ip) { return syscall3(SYS_RESOLVE, (uintptr_t)host, (uintptr_t)ip, 0); }
int netinfo(struct prizma_netinfo *out) { return syscall3(SYS_NETINFO, (uintptr_t)out, 0, 0); }
int ping(uint32_t ip, uint32_t timeout_ms) { return syscall3(SYS_PING, ip, timeout_ms, 0); }
int poll(struct prizma_pollfd *fds, uint32_t count, int64_t timeout_ms) { return syscall3(SYS_POLL, (uintptr_t)fds, count, (uintptr_t)timeout_ms); }
int set_gsbase(uint64_t base) { return syscall3(SYS_SET_GSBASE, base, 0, 0); }
int display_mode(uint32_t w, uint32_t h, struct prizma_fb_info *out) { return syscall3(SYS_DISPLAY_MODE, w, h, (uintptr_t)out); }
intptr_t map_file(const char *path, uint64_t *size) { return syscall3(SYS_MAP_FILE, (uintptr_t)path, (uintptr_t)size, 0); }
int chdir(const char *path) { return syscall3(SYS_CHDIR, (uintptr_t)path, 0, 0); }
int64_t getcwd(char *buf, uint64_t size) { return syscall3(SYS_GETCWD, (uintptr_t)buf, size, 0); }

const char *strerror_tr(int64_t error) {
    switch (-error) {
    case PRIZMA_ENOENT: return "böyle bir dosya ya da klasör yok";
    case PRIZMA_EEXIST: return "bu adla bir öğe zaten var";
    case PRIZMA_EROFS: return "sistem dosyaları değiştirilemez";
    case PRIZMA_ENOTEMPTY: return "klasör boş değil";
    case PRIZMA_ENOSPC: return "diskte yer kalmadı";
    case PRIZMA_EISDIR: return "bu bir klasör";
    case PRIZMA_ENOTDIR: return "bu bir klasör değil";
    case PRIZMA_EXDEV: return "başka bir diske taşınamaz";
    case PRIZMA_EINVAL: return "geçersiz ad ya da işlem";
    case PRIZMA_ENAMETOOLONG: return "ad çok uzun";
    case PRIZMA_EIO: return "disk hatası";
    case PRIZMA_ENOMEM: return "bellek yetmedi";
    default: return "beklenmeyen hata";
    }
}
int close(int fd) { return syscall3(SYS_CLOSE, fd, 0, 0); }
int getpid(void) { return syscall3(SYS_GETPID, 0, 0, 0); }

int spawn(const char *path, const char *const *argv) {
    return syscall3(SYS_SPAWN, (uintptr_t)path, (uintptr_t)argv, 0);
}

int waitpid(int pid, int *status) { return syscall3(SYS_WAITPID, pid, (uintptr_t)status, 0); }
int sleep(uint64_t ms) { return syscall3(SYS_SLEEP, ms, 0, 0); }
int yield(void) { return syscall3(SYS_YIELD, 0, 0, 0); }

int readdir(const char *path, uint64_t index, struct prizma_dirent *out) {
    return syscall3(SYS_READDIR, (uintptr_t)path, index, (uintptr_t)out);
}

int stat(const char *path, struct prizma_stat *out) {
    return syscall3(SYS_STAT, (uintptr_t)path, (uintptr_t)out, 0);
}

intptr_t sbrk(int64_t increment) { return syscall3(SYS_SBRK, increment, 0, 0); }
int64_t uptime(void) { return syscall3(SYS_UPTIME, 0, 0, 0); }
int sysinfo(struct prizma_sysinfo *out) { return syscall3(SYS_SYSINFO, (uintptr_t)out, 0, 0); }

int64_t proclist(struct prizma_procinfo *out, uint64_t max) {
    return syscall3(SYS_PROCLIST, (uintptr_t)out, max, 0);
}

int fb_map(struct prizma_fb_info *out) { return syscall3(SYS_FB_MAP, (uintptr_t)out, 0, 0); }
int shm_create(uint64_t bytes) { return syscall3(SYS_SHM_CREATE, bytes, 0, 0); }
intptr_t shm_map(int id) { return syscall3(SYS_SHM_MAP, id, 0, 0); }
int shm_unmap(int id) { return syscall3(SYS_SHM_UNMAP, id, 0, 0); }
int service_register(const char *name) { return syscall3(SYS_REGISTER, (uintptr_t)name, 0, 0); }
int service_lookup(const char *name) { return syscall3(SYS_LOOKUP, (uintptr_t)name, 0, 0); }
int msg_send(int pid, const void *data, size_t size) {
    return syscall3(SYS_SEND, pid, (uintptr_t)data, size);
}
int msg_recv(struct prizma_msg *out, int64_t timeout) {
    return syscall3(SYS_RECV, (uintptr_t)out, timeout, 0);
}
int pipe(int fds[2]) { return syscall3(SYS_PIPE, (uintptr_t)fds, 0, 0); }
int spawn_fds(const char *path, const char *const *argv, const int fds[3]) {
    return syscall3(SYS_SPAWN_FDS, (uintptr_t)path, (uintptr_t)argv, (uintptr_t)fds);
}
int kill(int pid) { return syscall3(SYS_KILL, pid, 0, 0); }
int wall_time(struct prizma_time *out) { return syscall3(SYS_TIME, (uintptr_t)out, 0, 0); }
int set_layout(const char *name) { return syscall3(SYS_SET_LAYOUT, (uintptr_t)name, 0, 0); }
