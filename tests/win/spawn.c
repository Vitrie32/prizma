/* Child processes: CreateProcess with redirected output through a pipe, waiting, exit code. */
#include <stdio.h>
#include <string.h>
#include <windows.h>

int main(void) {
    /* the child is the args program of the same build: "spawn-ucrt.exe" -> "args-ucrt.exe" */
    char self[MAX_PATH], child[MAX_PATH], cmd[2 * MAX_PATH];
    GetModuleFileNameA(NULL, self, sizeof(self));
    char *name = strrchr(self, '\\') + 1;
    snprintf(child, sizeof(child), "%.*sargs-%s", (int)(name - self), self, name + 6);
    snprintf(cmd, sizeof(cmd), "\"%s\" one \"two words\"", child);

    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { printf("CreatePipe failed\n"); return 1; }
    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        printf("CreateProcess failed: %lu\n", (unsigned long)GetLastError());
        return 1;
    }
    CloseHandle(wr);
    char buf[512];
    DWORD n, total = 0;
    while (total < sizeof(buf) - 1 && ReadFile(rd, buf + total, (DWORD)(sizeof(buf) - 1 - total), &n, NULL) && n > 0) total += n;
    buf[total] = 0;
    CloseHandle(rd);
    DWORD wait = WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    printf("wait=%lu exit code=%lu\n", (unsigned long)wait, (unsigned long)code);
    printf("child printed:\n%s", buf);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    STARTUPINFOA si2;
    memset(&si2, 0, sizeof(si2));
    si2.cb = sizeof(si2);
    PROCESS_INFORMATION pi2;
    BOOL ok = CreateProcessA("S:\\Programlar\\yok-boyle-bir-program.exe", NULL, NULL, NULL, FALSE, 0, NULL, NULL, &si2, &pi2);
    printf("missing program: %d error=%lu\n", ok, (unsigned long)GetLastError());
    return 0;
}
