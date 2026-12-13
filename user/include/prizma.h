#pragma once
#include <stddef.h>
#include <prizma/abi.h>

_Noreturn void exit(int code);
int64_t write(int fd, const void *buf, uint64_t len);
int64_t read(int fd, void *buf, uint64_t len);
int open(const char *path);                      /* read only */
int open_flags(const char *path, uint32_t flags); /* PRIZMA_O_* */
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
int mkdir(const char *path);
int unlink(const char *path);
int rename(const char *from, const char *to);
int64_t seek(int fd, int64_t offset, int whence);
int power(int what);
int chdir(const char *path);
/* networking (IPv4, host byte order addresses) */
int socket(int type);
int connect(int fd, uint32_t ip, uint16_t port, uint32_t timeout_ms);
int resolve(const char *host, uint32_t *ip);
int netinfo(struct prizma_netinfo *out);
int ping(uint32_t ip, uint32_t timeout_ms);
int poll(struct prizma_pollfd *fds, uint32_t count, int64_t timeout_ms);
/* Maps a Sistem: file read-only and shared; returns its address (or a negative error) and its size. */
intptr_t map_file(const char *path, uint64_t *size);
/* Display owner only: switch the screen resolution; out describes the new framebuffer. */
int display_mode(uint32_t w, uint32_t h, struct prizma_fb_info *out);
int set_gsbase(uint64_t base);
int64_t getcwd(char *buf, uint64_t size);
/* Short Turkish description of a negative error code, for messages to the user. */
const char *strerror_tr(int64_t error);
