/* writecopy-file-view: a view of a file mapped read-only (or read-execute), made PAGE_WRITECOPY
 * with VirtualProtect and then written, as .NET's single-file loader does to apply the relocations
 * of a 32-bit ready-to-run image it maps from its bundle. On Windows the write makes a private copy
 * of the page: the view sees it, the file and other views do not, and the page is reported
 * PAGE_READWRITE. docs/findings.md #135: on macOS Wine mapped such views shared and read-only, the
 * write could never be made, and the thread faulted on it forever (a watchdog here ends the test).
 * Prints one line per case; the exit code is the number of failures.
 * Build:
 *   i686-w64-mingw32-clang -O1 writecopy-file-view.c -o writecopy-file-view32.exe
 *   x86_64-w64-mingw32-clang -O1 writecopy-file-view.c -o writecopy-file-view64.exe */
#include <windows.h>
#include <stdio.h>

static int failures;
static const char *current = "start";

static DWORD WINAPI watchdog(void *arg)
{
    Sleep(15000);
    printf("FAIL %s: did not finish in 15 s\n", current);
    fflush(stdout);
    ExitProcess(100);
    return 0;
}

static const char *prot_name(DWORD p)
{
    switch (p)
    {
    case PAGE_READONLY: return "READONLY";
    case PAGE_READWRITE: return "READWRITE";
    case PAGE_WRITECOPY: return "WRITECOPY";
    case PAGE_EXECUTE_READ: return "EXECUTE_READ";
    case PAGE_EXECUTE_READWRITE: return "EXECUTE_READWRITE";
    case PAGE_EXECUTE_WRITECOPY: return "EXECUTE_WRITECOPY";
    default: return "other";
    }
}

static void check(const char *name, BOOL ok, const char *detail)
{
    printf("%-58s %s%s%s\n", name, ok ? "PASS" : "FAIL", detail ? " " : "", detail ? detail : "");
    if (!ok) failures++;
}

/* Map the file's first page with map_access, make it new_prot, write one byte, and check the view,
 * a second view and the file. */
static char path[MAX_PATH];

/* A fresh file of 0x11 bytes; the mapping is made through a handle opened with file_access. */
static void run(DWORD file_access, DWORD section_prot, DWORD map_access, DWORD new_prot, DWORD want_after, const char *name)
{
    char buf[64], detail[160], data[8192];
    MEMORY_BASIC_INFORMATION mbi;
    HANDLE file, s;
    DWORD written;

    file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, 0, NULL);
    memset(data, 0x11, sizeof(data));
    WriteFile(file, data, sizeof(data), &written, NULL);
    CloseHandle(file);
    file = CreateFileA(path, file_access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    s = CreateFileMappingA(file, NULL, section_prot, 0, 0, NULL);
    volatile unsigned char *v, *other;
    DWORD old, got;

    current = name;
    if (!s) { snprintf(detail, sizeof(detail), "(CreateFileMapping %lu)", GetLastError()); check(name, FALSE, detail); return; }
    v = MapViewOfFile(s, map_access, 0, 0, 0);
    other = MapViewOfFile(s, FILE_MAP_READ, 0, 0, 0);
    if (!v || !other) { snprintf(detail, sizeof(detail), "(MapViewOfFile %lu)", GetLastError()); check(name, FALSE, detail); return; }
    if (!VirtualProtect((void *)v, 4096, new_prot, &old))
    {
        snprintf(detail, sizeof(detail), "(VirtualProtect %lu)", GetLastError());
        check(name, FALSE, detail);
        return;
    }
    v[100] = 0x5a;                                  /* the write */
    VirtualQuery((void *)v, &mbi, sizeof(mbi));
    SetFilePointer(file, 100, NULL, FILE_BEGIN);
    ReadFile(file, buf, 1, &got, NULL);
    snprintf(detail, sizeof(detail), "(view %02x, other view %02x, file %02x, now %s)",
             v[100], other[100], (unsigned char)buf[0], prot_name(mbi.Protect));
    check(name, v[100] == 0x5a && other[100] == 0x11 && buf[0] == 0x11 && mbi.Protect == want_after, detail);
    VirtualProtect((void *)v, 4096, PAGE_READONLY, &old);
    UnmapViewOfFile((void *)v);
    UnmapViewOfFile((void *)other);
    CloseHandle(s);
    CloseHandle(file);
}

int main(void)
{
    char dir[MAX_PATH];
    const DWORD RX = GENERIC_READ | GENERIC_EXECUTE, RWX = GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE;

    CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
    GetTempPathA(sizeof(dir), dir);
    GetTempFileNameA(dir, "wcv", 0, path);

    /* The file opened for reading only, as .NET opens its bundle. */
    run(RX, PAGE_EXECUTE_WRITECOPY, FILE_MAP_READ | FILE_MAP_EXECUTE, PAGE_WRITECOPY, PAGE_READWRITE,
        "read-only file: read-execute view, made WRITECOPY");
    run(RX, PAGE_EXECUTE_WRITECOPY, FILE_MAP_READ | FILE_MAP_EXECUTE, PAGE_EXECUTE_WRITECOPY, PAGE_EXECUTE_READWRITE,
        "read-only file: read-execute view, made EXECUTE_WRITECOPY");
    run(RX, PAGE_WRITECOPY, FILE_MAP_READ, PAGE_WRITECOPY, PAGE_READWRITE,
        "read-only file: read-only view, made WRITECOPY");
    /* The file opened for writing too: the write must still not reach it. */
    run(RWX, PAGE_EXECUTE_WRITECOPY, FILE_MAP_READ | FILE_MAP_EXECUTE, PAGE_WRITECOPY, PAGE_READWRITE,
        "writable file: read-execute view, made WRITECOPY");
    run(RWX, PAGE_WRITECOPY, FILE_MAP_READ, PAGE_WRITECOPY, PAGE_READWRITE,
        "writable file: read-only view, made WRITECOPY");
    run(RX, PAGE_WRITECOPY, FILE_MAP_COPY, PAGE_WRITECOPY, PAGE_READWRITE,
        "copy view (control)");

    DeleteFileA(path);
    printf("%d failure(s)\n", failures);
    return failures;
}
