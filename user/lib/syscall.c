#include <prizma.h>

static inline int64_t syscall3(int64_t number, uintptr_t a, uintptr_t b, uintptr_t c) {
    __asm__ volatile("syscall" : "+a"(number) : "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory", "cc");
    return number;
}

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

int open(const char *path) { return syscall3(SYS_OPEN, (uintptr_t)path, 0, 0); }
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
