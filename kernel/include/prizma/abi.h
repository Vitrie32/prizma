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
#define SYS_OPEN     3  /* open(const char *path, uint32_t flags) -> fd; flags PRIZMA_O_*, 0 = read only */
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
/* v0.3: graphics, input, shared memory, messages, pipes */
#define SYS_FB_MAP   16 /* fb_map(struct prizma_fb_info *out) -> 0; maps the framebuffer and makes the caller the
                           display owner: from then on keyboard and mouse input arrive as messages (see below)
                           instead of going to the console. -PRIZMA_EBUSY if another live process owns it. */
#define SYS_SHM_CREATE 17 /* shm_create(uint64_t size) -> id (> 0); memory is zeroed, freed when no process maps it */
#define SYS_SHM_MAP  18 /* shm_map(int id) -> user address (page-aligned), or negative error */
#define SYS_SHM_UNMAP 19 /* shm_unmap(int id) -> 0 */
#define SYS_REGISTER 20 /* register(const char *name) -> 0; names this process as a service (e.g. "display") */
#define SYS_LOOKUP   21 /* lookup(const char *name) -> pid of the service, or -PRIZMA_ENOENT */
#define SYS_SEND     22 /* send(int pid, const void *msg, uint64_t len) -> 0; asynchronous, len <= PRIZMA_MSG_MAX,
                           -PRIZMA_EAGAIN if the receiver's queue is full, -PRIZMA_ESRCH if it does not exist */
#define SYS_RECV     23 /* recv(struct prizma_msg *out, int64_t timeout_ms) -> 0, -PRIZMA_ETIMEDOUT;
                           timeout_ms -1 waits forever, 0 polls */
#define SYS_PIPE     24 /* pipe(int fds[2]) -> 0; fds[0] reads, fds[1] writes; 4 KiB buffer */
#define SYS_SPAWN_FDS 25 /* spawn_fds(path, argv, const int fds[3]) -> pid; the child's fd 0/1/2 are copies of the
                           caller's fds[i] (-1 = console) */
#define SYS_KILL     26 /* kill(int pid) -> 0; the process exits with status 137 */
#define SYS_TIME     27 /* time(struct prizma_time *out) -> 0; local wall clock from the RTC */
#define SYS_SET_LAYOUT 28 /* set_layout(const char *name) -> 0; "tr" or "us"; NULL name only reports */
/* v0.4: writable file systems, power */
#define SYS_MKDIR    29 /* mkdir(const char *path) -> 0 */
#define SYS_UNLINK   30 /* unlink(const char *path) -> 0; files and empty directories */
#define SYS_RENAME   31 /* rename(const char *from, const char *to) -> 0; within one file system, replaces no existing entry */
#define SYS_SEEK     32 /* seek(int fd, int64_t offset, int whence) -> new offset; whence PRIZMA_SEEK_* */
#define SYS_POWER    33 /* power(int what) -> does not return; PRIZMA_POWER_OFF or PRIZMA_POWER_REBOOT */
#define SYS_CHDIR    34 /* chdir(const char *path) -> 0; relative paths in every call start from here */
#define SYS_GETCWD   35 /* getcwd(char *buf, uint64_t size) -> length; a child starts in its parent's directory */
/* Networking (IPv4). A TCP socket is a file descriptor: read and write work on it once connected. */
#define SYS_SOCKET   36 /* socket(int type) -> fd; type PRIZMA_SOCK_TCP */
#define SYS_CONNECT  37 /* connect(int fd, uint32_t ipv4, uint16_t port, uint32_t timeout_ms) -> 0; ipv4 in host order */
#define SYS_RESOLVE  38 /* resolve(const char *host, uint32_t *ipv4) -> 0 (DNS A record, or a dotted address) */
#define SYS_NETINFO  39 /* netinfo(struct prizma_netinfo *out) -> 0 */
#define SYS_PING     40 /* ping(uint32_t ipv4, uint32_t timeout_ms) -> round trip in ms */
#define SYS_POLL     41 /* poll(struct prizma_pollfd *fds, uint32_t n, int64_t timeout_ms) -> number ready;
                           fd PRIZMA_POLL_MAILBOX stands for "a message is waiting" */
#define SYS_MAP_FILE 42 /* map_file(const char *path, uint64_t *size) -> read-only address of the whole file.
                           Pages are shared between every process that maps the same system file, so
                           large read-only data (fonts, scripts) costs memory once. Sistem: files only. */
#define SYS_DISPLAY_MODE 43 /* display_mode(uint32_t w, uint32_t h, struct prizma_fb_info *out) -> 0; display owner
                           only: switches the resolution and remaps the framebuffer (out describes it). */
#define SYS_SET_GSBASE 44 /* set_gsbase(uint64_t base) -> 0; per thread. Windows programs reach their thread
                           block (TEB) through GS, so the PE loader points GS at the TEB it builds. */
#define SYS_COUNT   45

/* A file that starts with "MZ" (a Windows .exe) is started through Sistem:/Programlar/winexe, which
 * receives the .exe path as argv[1] followed by the original arguments. */

#define PRIZMA_O_READ   1
#define PRIZMA_O_WRITE  2
#define PRIZMA_O_CREATE 4  /* create the file if it does not exist */
#define PRIZMA_O_TRUNC  8  /* empty the file when opened for writing */
#define PRIZMA_O_APPEND 16 /* every write goes to the end */

#define PRIZMA_SEEK_SET 0
#define PRIZMA_SEEK_CUR 1
#define PRIZMA_SEEK_END 2

#define PRIZMA_POWER_OFF    0
#define PRIZMA_POWER_REBOOT 1

/* Paths name a volume first, like "Ev:/Belgeler/notlar.txt":
 *   Ev:      the user's persistent disk (FAT32; in memory when no disk is attached)
 *   Sistem:  the read-only system image: Programlar, Ayarlar, Yazı Tipleri
 *   Geçici:  memory only, empty after every start
 * A path that starts with "/" is relative to the current volume, any other path to the
 * working directory. getcwd returns the "Volume:/..." form. */
#define PRIZMA_PROGRAMS "Sistem:/Programlar"
#define PRIZMA_HOME     "Ev:/"

#define PRIZMA_EIO      5
#define PRIZMA_EEXIST  17
#define PRIZMA_EXDEV   18
#define PRIZMA_ENOSPC  28
#define PRIZMA_EROFS   30
#define PRIZMA_ENOTEMPTY 39

/* Errors added in v0.3 */
#define PRIZMA_EAGAIN  11
#define PRIZMA_EBUSY   16
#define PRIZMA_ESRCH    3
#define PRIZMA_EPIPE   32
#define PRIZMA_ETIMEDOUT 110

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

/* ---- v0.3 structures ---- */

struct prizma_fb_info {
    uint64_t address;     /* user virtual address of pixel (0,0) */
    uint32_t width, height;
    uint32_t pitch;       /* bytes per row */
    uint32_t bpp;         /* always 32: 0x00RRGGBB */
};

/* Messages. Kernel-generated messages come from pid 0. */
#define PRIZMA_MSG_MAX 4096
struct prizma_msg {
    uint32_t sender;      /* pid, 0 = kernel */
    uint32_t len;         /* bytes valid in data */
    uint8_t data[PRIZMA_MSG_MAX];
};

/* Input, delivered to the display owner as kernel messages whose data is one prizma_input_event. */
#define PRIZMA_INPUT_KEY   1
#define PRIZMA_INPUT_MOUSE 2

#define PRIZMA_MOD_SHIFT 1
#define PRIZMA_MOD_CTRL  2
#define PRIZMA_MOD_ALT   4
#define PRIZMA_MOD_ALTGR 8

/* Key codes: PS/2 set 1 make codes; extended keys (E0 prefix) have 0x100 added.
 * Useful ones: */
#define PRIZMA_KEY_ESC       0x01
#define PRIZMA_KEY_BACKSPACE 0x0E
#define PRIZMA_KEY_TAB       0x0F
#define PRIZMA_KEY_ENTER     0x1C
#define PRIZMA_KEY_LWIN      0x15B
#define PRIZMA_KEY_UP        0x148
#define PRIZMA_KEY_DOWN      0x150
#define PRIZMA_KEY_LEFT      0x14B
#define PRIZMA_KEY_RIGHT     0x14D
#define PRIZMA_KEY_HOME      0x147
#define PRIZMA_KEY_END       0x14F
#define PRIZMA_KEY_DELETE    0x153
#define PRIZMA_KEY_F4        0x3E

#define PRIZMA_MOUSE_LEFT   1
#define PRIZMA_MOUSE_RIGHT  2
#define PRIZMA_MOUSE_MIDDLE 4

struct prizma_input_event {
    uint32_t type;        /* PRIZMA_INPUT_* */
    uint32_t modifiers;   /* PRIZMA_MOD_* held at the time of the event */
    /* keys */
    uint32_t keycode;
    uint32_t pressed;     /* 1 down (and auto-repeat), 0 up */
    char text[8];         /* UTF-8 text the key produces in the current layout, "" if none (keys only, on press) */
    /* mouse: relative motion (+y is down), or an absolute position when absolute is 1 */
    int32_t dx, dy;
    uint32_t buttons;     /* PRIZMA_MOUSE_* currently held */
    int32_t wheel;
    uint32_t absolute;    /* 1: x and y hold the pointer position in framebuffer pixels */
    int32_t x, y;
};

struct prizma_time {
    uint16_t year;
    uint8_t month, day, hour, minute, second, weekday; /* weekday 0 = Sunday */
};

/* ---- networking ---- */

#define PRIZMA_SOCK_TCP 1

#define PRIZMA_POLL_IN  1   /* data to read, or the peer closed (read returns 0) */
#define PRIZMA_POLL_OUT 2   /* room to write */
#define PRIZMA_POLL_MAILBOX (-2)

struct prizma_pollfd {
    int32_t fd;
    uint16_t events, revents;
};

struct prizma_netinfo {
    uint32_t up;            /* 1 once DHCP gave us an address */
    uint32_t ip, netmask, gateway, dns; /* host order */
    uint8_t mac[6];
    uint16_t reserved;
    uint64_t rx_packets, tx_packets;
};

#define PRIZMA_ECONNREFUSED 111
#define PRIZMA_EHOSTUNREACH 113
#define PRIZMA_ENETDOWN 100
#define PRIZMA_ECONNRESET 104
