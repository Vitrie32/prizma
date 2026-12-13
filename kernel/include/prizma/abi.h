#pragma once
/* Kernel <-> userspace ABI. Shared by the kernel and user/ (no kernel-only types here).
 *
 * System calls: `syscall` instruction, number in rax, arguments in rdi, rsi, rdx, r10, r8, r9,
 * result in rax. rcx and r11 are clobbered. Errors are returned as negative PRIZMA_E* values.
 *
 * Process entry: rsp points at argc (uint64), followed by argv[0..argc-1], a NULL pointer,
 * then the argument strings. The stack is 16-byte aligned at rsp. */
#include <stdint.h>

#define SYS_EXIT     0  /* exit(int code)                                  noreturn */
#define SYS_WRITE    1  /* write(int fd, const void *buf, uint64_t len) -> bytes written */
#define SYS_READ     2  /* read(int fd, void *buf, uint64_t len) -> bytes read, 0 = EOF */
#define SYS_OPEN     3  /* open(const char *path) -> fd (read-only file systems for now) */
#define SYS_CLOSE    4  /* close(int fd) -> 0 */
#define SYS_GETPID   5  /* getpid() -> pid */
#define SYS_SPAWN    6  /* spawn(const char *path, const char *const *argv) -> pid; argv is NULL-terminated */
#define SYS_WAITPID  7  /* waitpid(int pid, int *status) -> pid; pid -1 = any child */
#define SYS_SLEEP    8  /* sleep(uint64_t ms) -> 0 */
#define SYS_YIELD    9  /* yield() -> 0 */
#define SYS_READDIR 10  /* readdir(const char *path, uint64_t index, struct prizma_dirent *out) -> 0, -PRIZMA_ENOENT past the end */
#define SYS_STAT    11  /* stat(const char *path, struct prizma_stat *out) -> 0 */
#define SYS_SBRK    12  /* sbrk(int64_t increment) -> previous break, or -PRIZMA_ENOMEM */
#define SYS_UPTIME  13  /* uptime() -> milliseconds since boot */
#define SYS_SYSINFO 14  /* sysinfo(struct prizma_sysinfo *out) -> 0 */
#define SYS_PROCLIST 15 /* proclist(struct prizma_procinfo *out, uint64_t max) -> number of entries written */
#define SYS_COUNT   16

#define PRIZMA_EPERM    1
#define PRIZMA_ENOENT   2
#define PRIZMA_ENOEXEC  8
#define PRIZMA_EBADF    9
#define PRIZMA_ECHILD  10
#define PRIZMA_ENOMEM  12
#define PRIZMA_EFAULT  14
#define PRIZMA_ENOTDIR 20
#define PRIZMA_EISDIR  21
#define PRIZMA_EINVAL  22
#define PRIZMA_EMFILE  24
#define PRIZMA_ENAMETOOLONG 36
#define PRIZMA_ENOSYS  38

#define PRIZMA_NAME_MAX 64
#define PRIZMA_PATH_MAX 256

#define PRIZMA_TYPE_FILE 1
#define PRIZMA_TYPE_DIR  2
#define PRIZMA_TYPE_DEV  3

struct prizma_dirent {
    char name[PRIZMA_NAME_MAX];
    uint32_t type;
    uint32_t reserved;
    uint64_t size;
};

struct prizma_stat {
    uint32_t type;
    uint32_t reserved;
    uint64_t size;
};

struct prizma_sysinfo {
    uint64_t mem_total;   /* bytes */
    uint64_t mem_free;    /* bytes */
    uint64_t uptime_ms;
    uint32_t nprocs;
    uint32_t reserved;
    char version[32];     /* e.g. "Prizma 0.2.0" */
};

#define PRIZMA_PROC_RUNNING 1
#define PRIZMA_PROC_SLEEPING 2
#define PRIZMA_PROC_ZOMBIE 3

struct prizma_procinfo {
    uint32_t pid, ppid;
    uint32_t state;
    uint32_t reserved;
    uint64_t mem_bytes;   /* user pages mapped */
    char name[32];
};

/* File descriptors 0, 1 and 2 are the console (stdin, stdout, stderr) in every process.
 * Reading stdin returns one edited line at a time (the kernel echoes and handles backspace). */
