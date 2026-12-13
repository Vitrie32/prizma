#pragma once
#include <prizma/types.h>
#include <prizma/abi.h>
#include <prizma/sched.h>

#define USER_TOP        0x0000800000000000UL
#define USER_STACK_TOP  0x00007ffffffff000UL
#define USER_STACK_SIZE (256 * 1024)
#define USER_HEAP_MAX   (512UL * 1024 * 1024)
#define MAX_FDS 16
#define MAX_ARGS 32

enum proc_state { PROC_ALIVE, PROC_ZOMBIE };

struct file;

struct process {
    int pid;
    char name[32];
    uint64_t space;             /* physical address of the PML4 */
    struct process *parent;
    bool orphan;                /* no parent will wait: free on exit */
    enum proc_state state;
    int exit_code;
    struct thread *thread;
    uint64_t entry, user_rsp;
    uint64_t brk_start, brk;
    uint64_t user_pages;
    struct file *fds[MAX_FDS];
    struct waitqueue child_exit; /* woken when a child of this process exits */
    struct process *next;        /* global process list */
};

void proc_init(void);
/* Starts the program at path. argv is NULL-terminated and may be NULL. parent may be NULL (kernel).
 * Returns the pid or a negative PRIZMA_E* error. */
int process_spawn(const char *path, const char *const *argv, struct process *parent);
NORETURN void process_exit(int code);
/* Kernel-side wait for a process spawned with parent NULL; returns its exit code. */
int process_kernel_wait(int pid);
int process_waitpid(int pid, int *status);
struct process *process_current(void);
size_t process_list(struct prizma_procinfo *out, size_t max);
size_t process_count(void);
/* Kills the current process after a CPU exception in user mode. */
NORETURN void process_fault(uint64_t vector, const char *name, uint64_t rip, uint64_t addr);
void process_free(struct process *p); /* frees a zombie's remaining memory */

/* elf.c */
int elf_load(struct process *p, const uint8_t *image, uint64_t size);

/* syscall.c */
void syscall_init(void);
void syscall_set_kernel_stack(uint64_t top);

/* usercopy.c: validate and copy between user and kernel memory in the current address space */
bool user_range_ok(uint64_t addr, uint64_t len, bool write);
int copy_from_user(void *dst, const void *user_src, uint64_t len);
int copy_to_user(void *user_dst, const void *src, uint64_t len);
/* Copies a NUL-terminated string; returns its length or a negative error (EFAULT, ENAMETOOLONG). */
int64_t strncpy_from_user(char *dst, const char *user_src, uint64_t max);

/* tty.c: console line discipline for stdin */
int64_t tty_read(char *buf, uint64_t len);
