#include <prizma.h>
#include <stdio.h>

int main(int argc, char **argv) {
    puts("Merhaba from user mode!");
    printf("pid = %d, argc = %d\n", getpid(), argc);
    for (int i = 0; i < argc; i++) printf("argv[%d] = %s\n", i, argv[i]);
    return 0;
}
