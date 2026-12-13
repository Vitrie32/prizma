/* An import we do not provide (user32's MessageBoxA) must not stop the program until it is called. */
#include <stdio.h>
#include <windows.h>

int main(int argc, char **argv) {
    (void)argv;
    puts("before");
    fflush(stdout);
    if (argc > 1) MessageBoxA(NULL, "text", "title", MB_OK);
    puts("after");
    return 0;
}
