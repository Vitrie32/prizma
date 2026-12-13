/* Linux implementation of the published ABI for screenshots. Each ELF runs in a
 * separate host process. The working directory is private to one harness run. */
#define _GNU_SOURCE
#include <prizma/abi.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int mailbox=-1;
static char exec_root[PATH_MAX],vfs_root[PATH_MAX];
static int64_t clock_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return t.tv_sec*1000+t.tv_nsec/1000000;
}
/* The FIFO carries atomic references into each sender's append-only spool. */
struct envelope { uint32_t sender, len; int64_t offset; };
static int spool;
static int64_t tail;
static void setup(void) {
    if (mailbox>=0) return;
    if (!getenv("PZ_HOST_BIN") || !getenv("PZ_HOST_ROOT")) abort();
    snprintf(exec_root,sizeof(exec_root),"%s",getenv("PZ_HOST_BIN"));
    snprintf(vfs_root,sizeof(vfs_root),"%s",getenv("PZ_HOST_ROOT"));
    char name[64];
    snprintf(name,sizeof(name),"pid.%d",getpid());
    if (mkfifo(name,0600)) abort();
    mkdirat(AT_FDCWD,"ev",0700); /* not mkdir: libhost.a has a Prizma mkdir that calls back here */
    mailbox=open(name,O_RDWR|O_CLOEXEC);
    snprintf(name,sizeof(name),"out.%d",getpid());
    spool=open(name,O_CREAT|O_EXCL|O_RDWR|O_CLOEXEC,0600);
    if (mailbox<0 || spool<0) abort();
}
/* Sistem: is the staged initrd directory. Ev: is a private "ev" directory in the working directory,
 * so apps that save settings (the browser's bookmarks) work in the harness. */
static int file_path(const char *vfs,char out[PATH_MAX]) {
    char path[PATH_MAX];
    if (vfs && !strncmp(vfs,"Ev:",3)) {
        vfs+=3;
        while (*vfs=='/') vfs++;
        if (strstr(vfs,"..") || snprintf(out,PATH_MAX,"ev/%s",vfs)>=PATH_MAX) return -EPERM;
        return 0;
    }
    if (!vfs || strncmp(vfs,"Sistem:",7)) return -ENOENT;
    vfs+=7;
    if (snprintf(path,sizeof(path),"%s/%s",vfs_root,vfs)>=(int)sizeof(path))
        return -EINVAL;
    if (!realpath(path,out)) return -errno;
    size_t n=strlen(vfs_root);
    return strncmp(out,vfs_root,n) || (out[n] && out[n]!='/') ? -EPERM:0;
}
static int send_msg(int pid,const void *p,size_t n) {
    if (n>PRIZMA_MSG_MAX) return -EINVAL;
    char name[64];
    snprintf(name,sizeof(name),"pid.%d",pid);
    int fd=open(name,O_WRONLY|O_NONBLOCK|O_CLOEXEC);
    if (fd<0) return errno==ENOENT || errno==ENXIO ? -ESRCH:-errno;
    struct envelope msg={getpid(),n,tail};
    if (pwrite(spool,p,n,tail)!=(ssize_t)n) abort();
    int rc=write(fd,&msg,sizeof(msg))==sizeof(msg)?0:-errno;
    if (!rc) tail+=n;
    close(fd);
    return rc;
}
static int recv_msg(struct prizma_msg *out,int64_t ms) {
    struct pollfd fd={mailbox,POLLIN,0};
    int rc=poll(&fd,1,ms<0?-1:ms>INT_MAX?INT_MAX:(int)ms);
    if (rc<=0) return rc==0?-ETIMEDOUT:-errno;
    struct envelope msg;
    if (read(mailbox,&msg,sizeof(msg))!=sizeof(msg) || msg.len>PRIZMA_MSG_MAX) return -EINVAL;
    char name[64];
    snprintf(name,sizeof(name),"out.%u",msg.sender);
    int data=open(name,O_RDONLY|O_CLOEXEC);
    if (data<0) return -errno;
    ssize_t n=pread(data,out->data,msg.len,msg.offset);
    close(data);
    if (n!=msg.len) return -EINVAL;
    out->sender=msg.sender; out->len=msg.len;
    return 0;
}

struct mapping { int id; void *addr; size_t n; struct mapping *next; };
static struct mapping *maps;
static int shared_create(size_t size) {
    static unsigned seq;
    char name[64];
    int fd,id;
    do {
        id=(getpid()*127U+ ++seq)&INT_MAX;
        snprintf(name,sizeof(name),"shm.%d",id);
        fd=open(name,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    } while (fd<0 && errno==EEXIST);
    if (fd<0) return -errno;
    int rc=ftruncate(fd,size);
    close(fd);
    return rc?-ENOMEM:id;
}
static intptr_t shared_map(int id) {
    char name[64];
    snprintf(name,sizeof(name),"shm.%d",id);
    int fd=open(name,O_RDWR|O_CLOEXEC);
    if (fd<0) return -errno;
    struct stat st;
    if (fstat(fd,&st)) abort();
    void *p=mmap(NULL,st.st_size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    close(fd);
    if (p==MAP_FAILED) return -ENOMEM;
    struct mapping *m=malloc(sizeof(*m));
    *m=(struct mapping){id,p,st.st_size,maps};
    maps=m;
    return (intptr_t)p;
}
static int shared_unmap(int id) {
    for (struct mapping **at=&maps;*at;at=&(*at)->next) if ((*at)->id==id) {
        struct mapping *m=*at;
        munmap(m->addr,m->n); *at=m->next; free(m); return 0;
    }
    return -EINVAL;
}

/* Like the kernel: the whole file read-only, backed by the page cache so processes share it. */
static intptr_t map_file(const char *vfs,uint64_t *size) {
    char path[PATH_MAX];
    int rc=file_path(vfs,path);
    if (rc) return rc;
    int fd=open(path,O_RDONLY|O_CLOEXEC);
    struct stat st;
    if (fd<0 || fstat(fd,&st) || !S_ISREG(st.st_mode) || !st.st_size) { rc=-errno; close(fd); return rc?rc:-EINVAL; }
    void *p=mmap(NULL,st.st_size,PROT_READ,MAP_SHARED,fd,0);
    close(fd);
    if (p==MAP_FAILED) return -ENOMEM;
    if (size) *size=st.st_size;
    return (intptr_t)p;
}
static int poll_fds(struct prizma_pollfd *fds,uint32_t n,int64_t ms) {
    struct pollfd host[64];
    if (n>64) return -EINVAL;
    for (uint32_t i=0;i<n;i++)
        host[i]=(struct pollfd){fds[i].fd==PRIZMA_POLL_MAILBOX?mailbox:fds[i].fd,
            (fds[i].events&PRIZMA_POLL_IN?POLLIN:0)|(fds[i].events&PRIZMA_POLL_OUT?POLLOUT:0),0};
    int ready=poll(host,n,ms<0?-1:ms>INT_MAX?INT_MAX:(int)ms);
    if (ready<0) return -errno;
    for (uint32_t i=0;i<n;i++)
        fds[i].revents=(host[i].revents&(POLLIN|POLLHUP|POLLERR|POLLNVAL)?PRIZMA_POLL_IN:0)|
            (host[i].revents&POLLOUT?PRIZMA_POLL_OUT:0);
    return ready;
}

static int processes(struct prizma_procinfo *out,size_t cap) {
    DIR *dir=opendir(".");
    if (!dir) return -errno;
    size_t n=0;
    struct dirent *entry;
    while (n<cap && (entry=readdir(dir))) {
        int pid,ppid;
        if (sscanf(entry->d_name,"pid.%d",&pid)!=1 || pid<=0) continue;
        char path[64],name[32],state;
        snprintf(path,sizeof(path),"/proc/%d/stat",pid);
        FILE *fp=fopen(path,"r");
        if (!fp) continue;
        int read_fields=fscanf(fp,"%*d (%31[^)]) %c %d",name,&state,&ppid);
        fclose(fp);
        if (read_fields!=3) continue;
        snprintf(path,sizeof(path),"/proc/%d/statm",pid);
        fp=fopen(path,"r");
        unsigned long rss=0;
        if (fp) { if (fscanf(fp,"%*u %lu",&rss)!=1) rss=0; fclose(fp); }
        out[n]=(struct prizma_procinfo){.pid=pid,.ppid=ppid,.mem_bytes=rss*4096,
            .state=state=='Z'?PRIZMA_PROC_ZOMBIE:state=='R'?PRIZMA_PROC_RUNNING:PRIZMA_PROC_SLEEPING};
        snprintf(out[n++].name,sizeof(out->name),"%s",name);
    }
    closedir(dir);
    return n;
}
static int child(const char *path,char *const *args,const int *fds) {
    char exe[PATH_MAX];
    static const char prefix[]="Sistem:/Programlar/";
    size_t n=sizeof(prefix)-1;
    if (strncmp(path,prefix,n) || strchr(path+n,'/') ||
        snprintf(exe,sizeof(exe),"%s/%s",exec_root,path+n)>=(int)sizeof(exe) || access(exe,X_OK))
        return -ENOENT;
    pid_t pid=fork();
    if (pid<0) return -errno;
    if (!pid) {
        for (int i=0;fds && i<3;i++) {
            if (fds[i]>=0 && dup2(fds[i],i)<0) _exit(126);
        }
        execv(exe,args);
        _exit(126);
    }
    return pid;
}

int64_t host_syscall(int64_t number,uintptr_t a,uintptr_t b,uintptr_t c) {
    setup();
    char path[PATH_MAX];
    struct stat st;
    int rc;
    switch (number) {
    case SYS_EXIT: _exit(a);
    case SYS_WRITE: case SYS_READ: {
        ssize_t n=number==SYS_READ?read(a,(void *)b,c):write(a,(const void *)b,c);
        return n<0?-errno:n;
    }
    case SYS_OPEN: {
        rc=file_path((const char *)a,path);
        if (rc) return rc;
        int flags=O_RDONLY;
        if (b&PRIZMA_O_WRITE) flags=O_WRONLY|(b&PRIZMA_O_CREATE?O_CREAT:0)|(b&PRIZMA_O_TRUNC?O_TRUNC:0)|(b&PRIZMA_O_APPEND?O_APPEND:0);
        rc=open(path,flags|O_CLOEXEC,0600); return rc<0?-errno:rc;
    }
    case SYS_MKDIR:
        rc=file_path((const char *)a,path);
        if (rc) return rc;
        return mkdirat(AT_FDCWD,path,0700)?-errno:0;
    case SYS_CLOSE: return close(a)?-errno:0;
    case SYS_GETPID: return getpid();
    case SYS_SPAWN: case SYS_SPAWN_FDS: return child((const char *)a,(char *const *)b,(int *)c);
    case SYS_WAITPID: {
        int status;
        rc=waitpid(a,&status,0);
        if (rc<0) return -errno;
        *(int *)b=WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
        return rc;
    }
    case SYS_SLEEP: usleep(a*1000); return 0;
    case SYS_STAT: case SYS_READDIR:
        rc=file_path((const char *)a,path);
        if (rc) return rc;
        if (number==SYS_STAT) {
            if (stat(path,&st)<0) return -errno;
            *(struct prizma_stat *)b=(struct prizma_stat){S_ISDIR(st.st_mode)?2:1,0,st.st_size};
            return 0;
        } else {
            DIR *dir=opendir(path);
            if (!dir) return -errno;
            struct dirent *e;
            rc=-ENOENT;
            while ((e=readdir(dir))) {
                if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
                if (b--) continue;
                struct prizma_dirent *dest=(void *)c;
                if (fstatat(dirfd(dir),e->d_name,&st,0)<0) break;
                *dest=(struct prizma_dirent){.type=S_ISDIR(st.st_mode)?2:1,.size=st.st_size};
                snprintf(dest->name,sizeof(dest->name),"%.*s",PRIZMA_NAME_MAX-1,e->d_name);
                rc=0; break;
            }
            closedir(dir); return rc;
        }
    case SYS_UPTIME: return clock_ms()-atoll(getenv("PZ_START"));
    case SYS_SYSINFO: {
        struct prizma_sysinfo *info=(void *)a;
        *info=(struct prizma_sysinfo){.mem_total=256U<<20,.mem_free=230U<<20,
            .uptime_ms=clock_ms()-atoll(getenv("PZ_START")),.version="Prizma 0.3"};
        return 0;
    }
    case SYS_PROCLIST: return processes((void *)a,b);
    case SYS_FB_MAP: {
        int width=1280,height=800,pitch=width*4+64;
        int fd=open("screen",O_CREAT|O_RDWR|O_EXCL,0600);
        if (fd<0) return -EBUSY;
        if (ftruncate(fd,pitch*height)) abort();
        void *p=mmap(NULL,pitch*height,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
        close(fd);
        if (p==MAP_FAILED) return -ENOMEM;
        *(struct prizma_fb_info *)a=(struct prizma_fb_info){(uintptr_t)p,width,height,pitch,32};
        return 0;
    }
    case SYS_SHM_CREATE: return shared_create(a);
    case SYS_SHM_MAP: return shared_map(a);
    case SYS_SHM_UNMAP: return shared_unmap(a);
    case SYS_REGISTER: {
        if (strcmp((const char *)a,"display")) return -EINVAL;
        FILE *fp=fopen("display","wx"); if (!fp) return -EBUSY;
        fprintf(fp,"%d",getpid()); fclose(fp); return 0;
    }
    case SYS_LOOKUP: {
        FILE *fp=!strcmp((const char *)a,"display")?fopen("display","r"):NULL;
        if (!fp) return -ENOENT;
        int pid=0;
        rc=fscanf(fp,"%d",&pid); fclose(fp); return rc==1?pid:-ENOENT;
    }
    case SYS_SEND: return send_msg(a,(const void *)b,c);
    case SYS_RECV: return recv_msg((void *)a,(int64_t)b);
    case SYS_MAP_FILE: return map_file((const char *)a,(uint64_t *)b);
    case SYS_POLL: return poll_fds((struct prizma_pollfd *)a,b,(int64_t)c);
    case SYS_PIPE: return pipe2((int *)a,O_CLOEXEC)?-errno:0;
    case SYS_KILL: {
        /* Restrict this simulated syscall to members of the current harness session. */
        if ((int)a<=1 || getsid(a)!=getsid(0)) return -EPERM;
        return kill(a,SIGKILL)?-errno:0;
    }
    case SYS_TIME: *(struct prizma_time *)a=(struct prizma_time){2026,12,13,14,32,0,0}; return 0;
    case SYS_SET_LAYOUT: {
        if (!a) return 0;
        FILE *fp=fopen("layout","w");
        if (!fp) return -errno;
        fputs((const char *)a,fp); fclose(fp); return 0;
    }
    default: return -ENOSYS;
    }
}
