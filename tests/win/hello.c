/* Console output: printf, puts, wide strings and Turkish text. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

int main(void) {
    puts("Merhaba Dünya!");
    printf("Türkçe: ığüşöç İĞÜŞÖÇ\n");
    printf("int=%d neg=%d u=%u big=%lld hex=%x HEX=%X oct=%o ptr-ish=%s\n", 42, -7, 3000000000u, 9000000000000LL, 255, 255, 8, "ok");
    printf("[%5d][%-5d][%05d][%+d][% d]\n", 42, 42, 42, 42, 42);
    printf("[%10s][%-10s][%.3s][%c]\n", "sag", "sol", "kesilmis", 'x');
    printf("[%8.3f][%-8.2f][%e][%g][%g]\n", 3.14159265, 2.5, 12345.6789, 0.0001, 1e20);
    printf("wide: %ls | %S | %s\n", L"geniş ünikod", L"şç", "dar");
    wprintf(L"wprintf: %ls %d\n", L"ığ", 7);
    fprintf(stderr, "stderr satiri\n");
    DWORD written = 0;
    const char *raw = "WriteFile ile yazildi\r\n";
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), raw, (DWORD)strlen(raw), &written, NULL);
    printf("written=%lu\n", (unsigned long)written);
    wchar_t wbuf[32];
    DWORD w2 = 0;
    wcscpy(wbuf, L"WriteConsoleW ş\n");
    WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), wbuf, (DWORD)wcslen(wbuf), &w2, NULL);
    return 0;
}
