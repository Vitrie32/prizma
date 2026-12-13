/* Command line: argc/argv, GetCommandLineA/W, program path. */
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <shellapi.h>

int main(int argc, char **argv) {
    const char *name = strrchr(argv[0], '\\');
    printf("argc=%d\n", argc);
    printf("program ends with .exe: %d\n", strstr(name ? name : argv[0], ".exe") != NULL);
    for (int i = 1; i < argc; i++) printf("argv[%d]=<%s> len=%d\n", i, argv[i], (int)strlen(argv[i]));
    const char *cl = GetCommandLineA();
    const wchar_t *wcl = GetCommandLineW();
    /* the program path differs per build: count only what follows it ("ğ" is two bytes in UTF-8, one wide character) */
    printf("arguments in the command line: %d bytes narrow, %d wide\n", (int)(strlen(cl) - strlen(argv[0])), (int)(wcslen(wcl) - strlen(argv[0])));
    printf("cmdline starts with quote: %d\n", cl[0] == '"');
    int wc = 0;
    wchar_t **wa = CommandLineToArgvW(wcl, &wc);
    printf("CommandLineToArgvW: %d args, last=%ls\n", wc, wa[wc - 1]);
    LocalFree(wa);
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, sizeof(path));
    printf("module path length ok: %d, drive: %c\n", n > 4, path[0]);
    return argc;
}
