#pragma once
#include <stddef.h>
#include <prizma/abi.h>

_Noreturn void exit(int code);
int64_t write(int fd, const void *buf, uint64_t len);
int64_t read(int fd, void *buf, uint64_t len);
int open(const char *path);
int close(int fd);
int getpid(void);
int spawn(const char *path, const char *const *argv);
int waitpid(int pid, int *status);
int sleep(uint64_t ms);
int yield(void);
int readdir(const char *path, uint64_t index, struct prizma_dirent *out);
int stat(const char *path, struct prizma_stat *out);
/* The raw ABI returns the previous address or a negative error. */
intptr_t sbrk(int64_t increment);
int64_t uptime(void);
int sysinfo(struct prizma_sysinfo *out);
int64_t proclist(struct prizma_procinfo *out, uint64_t max);

int fb_map(struct prizma_fb_info *out);
int shm_create(uint64_t bytes);
intptr_t shm_map(int id);
int shm_unmap(int id);
int service_register(const char *name);
int service_lookup(const char *name);
int msg_send(int pid, const void *data, size_t size);
int msg_recv(struct prizma_msg *out, int64_t timeout);
int pipe(int fds[2]);
int spawn_fds(const char *path, const char *const *argv, const int fds[3]);
int kill(int pid);
int wall_time(struct prizma_time *out);
int set_layout(const char *name);
