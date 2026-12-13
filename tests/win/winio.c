/* Win32 console I/O: read all of stdin with ReadFile, answer with WriteFile in upper case. */
#include <ctype.h>
#include <stdio.h>
#include <windows.h>

int main(void) {
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    char buf[256];
    DWORD n, total = 0, lines = 0;
    printf("console mode query: %d type=%lu\n", GetConsoleMode(out, &mode) != 0, (unsigned long)GetFileType(out));
    fflush(stdout);
    while (ReadFile(in, buf, sizeof(buf), &n, NULL) && n > 0) {
        for (DWORD i = 0; i < n; i++) { if (buf[i] == '\n') lines++; buf[i] = (char)toupper((unsigned char)buf[i]); }
        DWORD w;
        WriteFile(out, buf, n, &w, NULL);
        total += n;
    }
    char msg[64];
    int len = wsprintfA(msg, "bytes=%lu lines=%lu\n", (unsigned long)total, (unsigned long)lines);
    DWORD w;
    WriteFile(out, msg, (DWORD)len, &w, NULL);
    return 0;
}
