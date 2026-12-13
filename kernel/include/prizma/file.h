#pragma once
#include <prizma/types.h>
#include <prizma/sched.h>

/* Open files are shared between processes after spawn_fds, so they are reference counted. */
enum file_kind { FILE_CONSOLE, FILE_VNODE, FILE_PIPE_READ, FILE_PIPE_WRITE, FILE_SOCKET };

#define PIPE_SIZE 4096
struct pipe {
    uint8_t buf[PIPE_SIZE];
    uint64_t head, tail;        /* head - tail = bytes buffered */
    int readers, writers;
    struct waitqueue wait;      /* both readers and writers sleep here */
};

struct vnode;
struct file {
    enum file_kind kind;
    int refs;
    struct vnode *node;
    uint64_t offset;
    uint32_t flags;             /* PRIZMA_O_* for vnode files */
    struct pipe *pipe;
    struct tcp_conn *tcp;
};

struct file *file_console(void);
struct file *file_ref(struct file *f);
void file_close(struct file *f);
int pipe_create(struct file **read_end, struct file **write_end);
int64_t pipe_read(struct pipe *p, char *buf, uint64_t len);   /* kernel buffer */
int64_t pipe_write(struct pipe *p, const char *buf, uint64_t len);
