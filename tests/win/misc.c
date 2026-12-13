/* Runtime odds and ends: setjmp/longjmp, atexit, TLS, heap, environment, wide strings, exit code. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static jmp_buf env;
static __thread int tls_counter = 5;
static int tls_index_value;

static void bye(void) { printf("atexit: first registered, runs last\n"); }
static void bye2(void) { printf("atexit: second registered, runs first\n"); }

static volatile int depth_left;
static void thrower(void) {
    if (depth_left < -100) return;
    if (depth_left-- > 0) thrower();
    else longjmp(env, 42);
}

int main(void) {
    atexit(bye);
    atexit(bye2);

    int v = setjmp(env);
    if (v == 0) { printf("setjmp: first return\n"); depth_left = 5; thrower(); }
    else printf("setjmp: came back with %d\n", v);

    tls_counter += 10;
    printf("__thread: %d\n", tls_counter);
    DWORD slot = TlsAlloc();
    TlsSetValue(slot, (void *)0x1234);
    tls_index_value = (int)(INT_PTR)TlsGetValue(slot);
    printf("TlsAlloc: %x\n", tls_index_value);
    TlsFree(slot);

    char *p = malloc(100);
    memset(p, 'a', 99);
    p[99] = 0;
    p = realloc(p, 5000);
    printf("heap: %d %d\n", (int)strlen(p), p[0] == 'a');
    free(p);
    HANDLE heap = GetProcessHeap();
    char *q = HeapAlloc(heap, HEAP_ZERO_MEMORY, 64);
    printf("HeapAlloc zeroed: %d size>=64: %d\n", q[10] == 0, (int)HeapSize(heap, 0, q) >= 64);
    HeapFree(heap, 0, q);
    void *page = VirtualAlloc(NULL, 10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    printf("VirtualAlloc aligned: %d\n", page && ((size_t)page & 4095) == 0);
    VirtualFree(page, 0, MEM_RELEASE);

    SetEnvironmentVariableA("PRIZMA_TEST", "degisken");
    char ev[32];
    GetEnvironmentVariableA("PRIZMA_TEST", ev, sizeof(ev));
    printf("env: %s %s\n", ev, getenv("PRIZMA_TEST"));
    _putenv("PRIZMA_TEST2=iki");
    printf("env2: %s\n", getenv("PRIZMA_TEST2"));
    printf("env missing: %d\n", getenv("PRIZMA_YOK") == NULL);

    wchar_t w[32];
    swprintf(w, 32, L"%d-%ls", 7, L"w\u00fcde");
    printf("swprintf len=%d cmp=%d\n", (int)wcslen(w), wcscmp(w, L"7-w\u00fcde"));
    char u8[64];
    WideCharToMultiByte(CP_UTF8, 0, L"\u00e7ay \u015fi\u015fe", -1, u8, sizeof(u8), NULL, NULL);
    printf("utf8: %s (%d bytes)\n", u8, (int)strlen(u8));
    WCHAR back[32];
    int nb = MultiByteToWideChar(CP_UTF8, 0, u8, -1, back, 32);
    printf("back: %d units, first=%04x\n", nb, back[0]);

    SYSTEMTIME st;
    GetLocalTime(&st);
    printf("GetLocalTime plausible: %d\n", st.wYear >= 2024 && st.wMonth >= 1 && st.wMonth <= 12);
    LARGE_INTEGER f, c1, c2;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c1);
    Sleep(20);
    QueryPerformanceCounter(&c2);
    printf("sleep measured: %d\n", (c2.QuadPart - c1.QuadPart) * 1000 / f.QuadPart >= 15);
    printf("GetTickCount64: %d\n", GetTickCount64() > 0);

    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    EnterCriticalSection(&cs);
    LeaveCriticalSection(&cs);
    DeleteCriticalSection(&cs);
    printf("exiting with 7\n");
    return 7;
}
