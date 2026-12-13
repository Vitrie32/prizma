#pragma once
#include <prizma/types.h>
#include <prizma/abi.h>
#include <prizma/sched.h>

#define USER_TOP        0x0000800000000000UL
#define USER_STACK_TOP  0x00007ffffffff000UL
/* The stack may grow to USER_STACK_SIZE; only its top USER_STACK_EAGER bytes exist at start,
 * the rest is allocated page by page when touched (demand paging). */
#define USER_STACK_SIZE (8UL * 1024 * 1024)
#define USER_STACK_EAGER (16 * 1024)
#define MAPF_USER_BASE  0x0000580000000000UL
#define USER_HEAP_MAX   (512UL * 1024 * 1024)
#define MAX_FDS 16
#define MAX_ARGS 32
#define MAX_SHM 64
#define WINEXE_PATH "/Sistem/Programlar/winexe"
#define SHM_USER_BASE   0x0000500000000000UL
#define FB_USER_BASE    0x0000600000000000UL

enum proc_state { PROC_ALIVE, PROC_ZOMBIE };

struct file;
struct kmsg;

struct shm_ref { int id; uint64_t addr, pages; };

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
    uint64_t lazy_start;         /* demand-zero pages from here (.bss tail) up to brk */
    uint64_t mapf_next;          /* next free address for map_file */
    uint64_t user_pages;
    struct file *fds[MAX_FDS];
    struct waitqueue child_exit; /* woken when a child of this process exits */
    bool killed;                 /* kill() pending: exit at the next kernel exit point */
    /* messages (ipc.c) */
    struct kmsg *mbox_head, *mbox_tail;
    uint32_t mbox_count;
    struct waitqueue mbox_wait;
    /* shared memory (shm.c) and display (display.c) */
    struct shm_ref shm[MAX_SHM];
    uint64_t shm_next;
    bool fb_mapped;
    char cwd[PRIZMA_PATH_MAX];   /* absolute, normalized */
    struct process *next;        /* global process list */
};

void proc_init(void);
/* Starts the program at path. argv is NULL-terminated and may be NULL. parent may be NULL (kernel).
 * Returns the pid or a negative PRIZMA_E* error. */
int process_spawn(const char *path, const char *const *argv, struct process *parent);
/* Same, with the child's fd 0-2 taken from fds (NULL entries = console). */
int process_spawn_fds(const char *path, const char *const *argv, struct process *parent, struct file *const fds[3]);
struct process *process_find(int pid);        /* call with interrupts disabled */
int process_kill(int pid);
/* Exits the current process if kill() was requested; call at kernel exit points. */
void process_check_killed(void);
NORETURN void process_exit(int code);
/* Kernel-side wait for a process spawned with parent NULL; returns its exit code. */
int process_kernel_wait(int pid);
int process_waitpid(int pid, int *status);
struct process *process_current(void);
size_t process_list(struct prizma_procinfo *out, size_t max);
size_t process_count(void);
/* Kills the current process after a CPU exception in user mode. */
NORETURN void process_fault(uint64_t vector, const char *name, uint64_t rip, uint64_t addr);
/* Supplies a missing page of the current process's stack or heap; false if addr is not one. */
bool process_fault_in(uint64_t addr);
void process_free(struct process *p); /* frees a zombie's remaining memory */

/* elf.c */
struct vnode;
int elf_load(struct process *p, const uint8_t *image, uint64_t size, struct vnode *node);

/* syscall.c */
void syscall_init(void);
void syscall_set_kernel_stack(uint64_t top);

/* usercopy.c: validate and copy between user and kernel memory in the current address space */
bool user_range_ok(uint64_t addr, uint64_t len, bool write);
int copy_from_user(void *dst, const void *user_src, uint64_t len);
int copy_to_user(void *user_dst, const void *src, uint64_t len);
/* Copies a NUL-terminated string; returns its length or a negative error (EFAULT, ENAMETOOLONG). */
int64_t strncpy_from_user(char *dst, const char *user_src, uint64_t max);

/* ipc.c */
int ipc_send(int pid, uint32_t sender, const void *data, uint32_t len);
void ipc_send_input(int pid, const struct prizma_input_event *ev);
void *ipc_receive(int64_t timeout_ms, uint32_t *sender, uint32_t *len);
void *ipc_message_data(void *msg);
void ipc_release(struct process *p);
int ipc_register(struct process *p, const char *name);
int ipc_lookup(const char *name);

/* shm.c */
int shm_create(struct process *p, uint64_t size);
int64_t shm_map(struct process *p, int id);
int shm_unmap(struct process *p, int id);
void shm_release_all(struct process *p);

/* display.c */
int64_t display_map(struct process *p, struct prizma_fb_info *info);
int64_t display_set_mode(struct process *p, uint32_t w, uint32_t h, struct prizma_fb_info *info);
void display_release(struct process *p);

/* tty.c: console line discipline for stdin */
int64_t tty_read(char *buf, uint64_t len);
