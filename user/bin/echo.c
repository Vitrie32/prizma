#include <stdio.h>

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++)
        if (printf("%s%s", i == 1 ? "" : " ", argv[i]) < 0) return 1;
    return putchar('\n') < 0;
}
