/* Files and directories under C:\ (the user's disk): stdio and Win32 side by side. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s (err %lu)\n", __LINE__, #cond, (unsigned long)GetLastError()); failures++; } } while (0)

int main(void) {
    CreateDirectoryA("C:\\wintest-tmp", NULL);       /* may exist from an aborted run */
    CHECK(SetCurrentDirectoryA("C:\\wintest-tmp"));
    char cwd[MAX_PATH];
    GetCurrentDirectoryA(sizeof(cwd), cwd);
    printf("cwd=%s\n", cwd);

    /* stdio write, read back */
    FILE *f = fopen("stdio.txt", "w");
    CHECK(f != NULL);
    if (f) {
        fprintf(f, "satir bir\nsatir iki: %d\nTürkçe ş\n", 2);
        fclose(f);
    }
    f = fopen("C:\\wintest-tmp\\stdio.txt", "r");
    CHECK(f != NULL);
    if (f) {
        char line[64];
        while (fgets(line, sizeof(line), f)) printf("read: %s", line);
        fseek(f, 0, SEEK_END);
        printf("size via ftell=%ld\n", ftell(f));
        rewind(f);
        CHECK(fgetc(f) == 's');
        fclose(f);
    }

    /* Win32 write and read */
    HANDLE h = CreateFileA("win32.bin", GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(h != INVALID_HANDLE_VALUE);
    DWORD n = 0;
    const char data[] = "0123456789abcdef";
    CHECK(WriteFile(h, data, 16, &n, NULL) && n == 16);
    CHECK(GetFileSize(h, NULL) == 16);
    CHECK(SetFilePointer(h, 10, NULL, FILE_BEGIN) == 10);
    char buf[8] = {0};
    CHECK(ReadFile(h, buf, 6, &n, NULL) && n == 6);
    printf("win32 read: %s\n", buf);
    CHECK(SetFilePointer(h, 0, NULL, FILE_END) == 16);
    CHECK(ReadFile(h, buf, 4, &n, NULL) && n == 0);
    CloseHandle(h);
    CHECK(CreateFileA("win32.bin", GENERIC_READ, 0, NULL, CREATE_NEW, 0, NULL) == INVALID_HANDLE_VALUE);
    CHECK(GetLastError() == ERROR_FILE_EXISTS);
    CHECK(CreateFileA("yok.bin", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL) == INVALID_HANDLE_VALUE);
    CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);

    /* the file made by stdio is visible to Win32 and vice versa */
    CHECK(GetFileAttributesA("stdio.txt") != INVALID_FILE_ATTRIBUTES);
    CHECK(!(GetFileAttributesA("stdio.txt") & FILE_ATTRIBUTE_DIRECTORY));
    CHECK(GetFileAttributesA("C:\\wintest-tmp") & FILE_ATTRIBUTE_DIRECTORY);
    f = fopen("win32.bin", "rb");
    CHECK(f != NULL);
    if (f) { char b[17] = {0}; CHECK(fread(b, 1, 16, f) == 16); printf("stdio read of win32 file: %s\n", b); fclose(f); }

    /* rename, copy, delete */
    CHECK(rename("stdio.txt", "renamed.txt") == 0);
    CHECK(GetFileAttributesA("stdio.txt") == INVALID_FILE_ATTRIBUTES);
    CHECK(MoveFileA("renamed.txt", "moved.txt"));
    CHECK(CopyFileA("moved.txt", "copy.txt", TRUE));
    CHECK(!CopyFileA("moved.txt", "copy.txt", TRUE));
    CHECK(MoveFileExA("moved.txt", "copy.txt", MOVEFILE_REPLACE_EXISTING));
    CHECK(CreateDirectoryA("sub", NULL));
    CHECK(!CreateDirectoryA("sub", NULL) && GetLastError() == ERROR_ALREADY_EXISTS);
    f = fopen("sub\\inner.txt", "w");
    CHECK(f != NULL);
    if (f) { fputs("x", f); fclose(f); }

    /* directory listing (sorted here: the order of the file system is its own) */
    WIN32_FIND_DATAA fd;
    HANDLE find = FindFirstFileA("*", &fd);
    CHECK(find != INVALID_HANDLE_VALUE);
    char names[16][300];
    int count = 0;
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            snprintf(names[count++], 300, "%s%s", fd.cFileName, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? "\\" : "");
        } while (count < 16 && FindNextFileA(find, &fd));
        FindClose(find);
    }
    for (int i = 0; i < count; i++)
        for (int j = i + 1; j < count; j++)
            if (strcmp(names[i], names[j]) > 0) { char t[300]; strcpy(t, names[i]); strcpy(names[i], names[j]); strcpy(names[j], t); }
    for (int i = 0; i < count; i++) printf("entry: %s\n", names[i]);
    find = FindFirstFileA("*.bin", &fd);
    CHECK(find != INVALID_HANDLE_VALUE && !strcmp(fd.cFileName, "win32.bin") && fd.nFileSizeLow == 16);
    CHECK(!FindNextFileA(find, &fd) && GetLastError() == ERROR_NO_MORE_FILES);
    FindClose(find);
    find = FindFirstFileA("*.nothing", &fd);
    CHECK(find == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_NOT_FOUND);

    /* clean up */
    CHECK(!RemoveDirectoryA("sub"));                 /* not empty */
    CHECK(DeleteFileA("sub\\inner.txt"));
    CHECK(RemoveDirectoryA("sub"));
    CHECK(DeleteFileA("copy.txt"));
    CHECK(DeleteFileA("win32.bin"));
    CHECK(remove("nonexistent.txt") != 0);
    SetCurrentDirectoryA("C:\\");
    CHECK(RemoveDirectoryA("C:\\wintest-tmp"));
    printf(failures ? "files: %d failures\n" : "files: all good\n", failures);
    return failures != 0;
}
