#include <prizma.h>
#include <stdio.h>

int main(void) {
    const char *args[] = { "/bin/sh", NULL };
    puts("Prizma init: starting the user shell");
    for (;;) {
        int pid = spawn(args[0], args);
        if (pid < 0) {
            printf("init: spawn /bin/sh failed (%d)\n", pid);
            for (;;) sleep(1000);
        }
        int status;
        int result = waitpid(pid, &status);
        if (result < 0) {
            printf("init: waitpid failed (%d)\n", result);
            for (;;) sleep(1000);
        }
        printf("init: /bin/sh exited with status %d, restarting\n", status);
    }
}
