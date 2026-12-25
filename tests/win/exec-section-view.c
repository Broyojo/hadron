/* exec-section-view: x86 code run from a view of a section that is not an image, mapped executable
 * (issue #232: Warcraft II: Remastered's ClientSdk.dll unmaps its own image and maps a copy of
 * itself from a SEC_COMMIT section with PAGE_EXECUTE_READ at the same address, then runs it).
 * On Windows each executable case returns its function's value and the view mapped without execute
 * access takes an execute fault (DEP). docs/findings.md #134: under FEX the executable views took
 * an execute fault too, because only image views and allocations told the emulator that a range is
 * executable. Prints one line per case; the exit code is the number of failures.
 * Build (both: the code bytes are the same in 32 and 64 bits):
 *   i686-w64-mingw32-clang -O1 exec-section-view.c -o exec-section-view32.exe
 *   x86_64-w64-mingw32-clang -O1 exec-section-view.c -o exec-section-view64.exe */
#include <windows.h>
#include <stdio.h>

typedef int (*fn0)(void);
static unsigned char RET42[] = {0xb8, 42, 0, 0, 0, 0xc3}; /* mov eax,42; ret */
static unsigned char RET43[] = {0xb8, 43, 0, 0, 0, 0xc3};

static volatile ULONG_PTR fault_kind = ~(ULONG_PTR)0; /* ExceptionInformation[0] of the last fault */
static void *volatile fault_target;

/* An access violation at the address called: return from the call with -1, as if the function
 * had returned it. */
static LONG CALLBACK handler(EXCEPTION_POINTERS *ep)
{
    EXCEPTION_RECORD *rec = ep->ExceptionRecord;
    CONTEXT *ctx = ep->ContextRecord;
    if (rec->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || rec->ExceptionAddress != fault_target)
        return EXCEPTION_CONTINUE_SEARCH;
    fault_kind = rec->ExceptionInformation[0];
#ifdef _WIN64
    ctx->Rip = *(DWORD64 *)ctx->Rsp;
    ctx->Rsp += 8;
    ctx->Rax = (DWORD64)-1;
#else
    ctx->Eip = *(DWORD *)ctx->Esp;
    ctx->Esp += 4;
    ctx->Eax = (DWORD)-1;
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

static int call(void *p)
{
    fault_kind = ~(ULONG_PTR)0;
    fault_target = p;
    return ((fn0)p)();
}

static int failures;
static void report(const char *name, int got, int want)
{
    const char *what = got != -1 ? "returned" : fault_kind == EXCEPTION_EXECUTE_FAULT ? "execute fault" : "other fault";
    BOOL ok = got == want && (want != -1 || fault_kind == EXCEPTION_EXECUTE_FAULT);
    printf("%-52s %s (%s %d, want %s)\n", name, ok ? "PASS" : "FAIL", what, got,
           want == -1 ? "an execute fault" : want == 42 ? "42" : "43");
    if (!ok) failures++;
}

static HANDLE code_section(const unsigned char *code, DWORD size)
{
    HANDLE s = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_EXECUTE_READWRITE | SEC_COMMIT, 0, size, NULL);
    void *w;
    if (!s) { printf("CreateFileMapping: %lu\n", GetLastError()); exit(100); }
    w = MapViewOfFile(s, FILE_MAP_WRITE, 0, 0, 0);
    if (!w) { printf("MapViewOfFile(write): %lu\n", GetLastError()); exit(100); }
    memcpy(w, code, 6);
    UnmapViewOfFile(w);
    return s;
}

int main(void)
{
    SYSTEM_INFO si;
    HANDLE s, f;
    unsigned char *p;
    char path[MAX_PATH], dir[MAX_PATH];
    DWORD written;

    GetSystemInfo(&si);
    AddVectoredExceptionHandler(1, handler);

    /* 1. A second view of a section, mapped read and execute. */
    s = code_section(RET42, si.dwPageSize);
    p = MapViewOfFile(s, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0);
    report("pagefile section, execute-read view", p ? call(p) : -2, 42);
    if (p) UnmapViewOfFile(p);

    /* 2. A read-write-execute view, written in place after it ran. */
    p = MapViewOfFile(s, FILE_MAP_ALL_ACCESS | FILE_MAP_EXECUTE, 0, 0, 0);
    report("pagefile section, RWX view", p ? call(p) : -2, 42);
    if (p)
    {
        memcpy(p, RET43, sizeof(RET43));
        report("the same view, rewritten after it ran", call(p), 43);
        UnmapViewOfFile(p);
    }
    CloseHandle(s);

    /* 3. As ClientSdk.dll: code that ran from an allocation is freed, and a section view with other
     *    code is mapped at the same address, read and execute. */
    p = VirtualAlloc(NULL, si.dwAllocationGranularity, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    memcpy(p, RET42, sizeof(RET42));
    report("allocation at the address first", call(p), 42);
    s = code_section(RET43, si.dwAllocationGranularity);
    VirtualFree(p, 0, MEM_RELEASE);
    if (MapViewOfFileEx(s, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0, p) != p)
        printf("MapViewOfFileEx at %p: %lu\n", p, GetLastError()), exit(100);
    report("then a section view in its place, execute-read", call(p), 43);
    UnmapViewOfFile(p);
    CloseHandle(s);

    /* 4. A view of a file (not an image), mapped read and execute. */
    GetTempPathA(sizeof(dir), dir);
    GetTempFileNameA(dir, "xsv", 0, path);
    f = CreateFileA(path, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE, 0, NULL, CREATE_ALWAYS,
                    FILE_FLAG_DELETE_ON_CLOSE, NULL);
    WriteFile(f, RET42, sizeof(RET42), &written, NULL);
    s = CreateFileMappingA(f, NULL, PAGE_EXECUTE_READ, 0, 0, NULL);
    p = s ? MapViewOfFile(s, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0) : NULL;
    report("file section, execute-read view", p ? call(p) : -2, 42);
    if (p) UnmapViewOfFile(p);
    if (s) CloseHandle(s);

    /* 5. A view mapped without execute access, after an executable one was at that address. */
    s = code_section(RET42, si.dwPageSize);
    p = MapViewOfFile(s, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0);
    call(p);
    UnmapViewOfFile(p);
    if (MapViewOfFileEx(s, FILE_MAP_READ, 0, 0, 0, p) != p)
        printf("MapViewOfFileEx at %p: %lu\n", p, GetLastError()), exit(100);
    report("read-only view in its place (DEP)", call(p), -1);
    UnmapViewOfFile(p);
    CloseHandle(f);
    CloseHandle(s);

    /* 6. Double mapping, as JITs with W^X do (.NET 7 and later): code written through a read-write
     *    view runs from a read-execute view of the same section, with FlushInstructionCache. */
    s = code_section(RET42, si.dwPageSize);
    p = MapViewOfFile(s, FILE_MAP_READ | FILE_MAP_EXECUTE, 0, 0, 0);
    {
        unsigned char *w = MapViewOfFile(s, FILE_MAP_WRITE, 0, 0, 0);
        int got;
        report("double mapping, execute-read view", call(p), 42);
        memcpy(w, RET43, sizeof(RET43));
        FlushInstructionCache(GetCurrentProcess(), p, sizeof(RET43));
        report("rewritten through the write view, flushed", call(p), 43);
        /* Informational: an x86 CPU sees the write through the alias without a flush; an
         * emulator that tracks writes by address can't (findings #134). Not counted. */
        memcpy(w, RET42, sizeof(RET42));
        got = call(p);
        printf("%-52s %s (returned %d)\n", "rewritten again, not flushed (not counted)",
               got == 42 ? "as x86" : "stale", got);
        UnmapViewOfFile(w);
        UnmapViewOfFile(p);
    }
    CloseHandle(s);

    printf("%d failure(s)\n", failures);
    return failures;
}
