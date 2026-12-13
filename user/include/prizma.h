#pragma once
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
