#include <prizma.h>
#include <stdio.h>

int main(void) {
    const char *args[] = { "Sistem:/Programlar/sh", NULL };
    const char *desktop[] = { "Sistem:/Programlar/desktop", NULL };
    int64_t start = uptime();
    chdir("Ev:/"); /* everything started from here begins in the user's own folder */
    int desktop_pid = spawn(desktop[0], desktop);
    if (desktop_pid < 0) printf("init: masaüstü başlatılamadı (%d)\n",desktop_pid);
    else {
        int status = -1;
        int rc = waitpid(desktop_pid,&status);
        if (rc < 0) printf("init: masaüstü beklenemedi (%d)\n",rc);
        else printf("init: masaüstü %ld ms sonra kapandı (durum %d)\n",uptime()-start,status);
    }
    puts("init: konsol kabuğu başlatılıyor");
    for (;;) {
        int pid = spawn(args[0], args);
        if (pid < 0) {
            printf("init: /bin/sh başlatılamadı (%d)\n", pid);
            for (;;) sleep(1000);
        }
        int status;
        int result = waitpid(pid, &status);
        if (result < 0) {
            printf("init: süreç beklenemedi (%d)\n", result);
            for (;;) sleep(1000);
        }
        printf("init: /bin/sh kapandı (durum %d), yeniden başlatılıyor\n", status);
    }
}
