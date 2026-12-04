/* writecopy-file.c: copy-on-write views of a file: after a write to some pages, what VirtualQuery and
   VirtualProtect report, for PAGE_WRITECOPY and PAGE_EXECUTE_WRITECOPY mappings; also that the
   file is unchanged and ReadFile into an unwritten copy-on-write page works. */
#include <stdio.h>
#include <windows.h>

static const char *prot(DWORD p)
{
    static char buf[4][16]; static int n;
    switch (p)
    {
    case PAGE_READONLY: return "READONLY";
    case PAGE_READWRITE: return "READWRITE";
    case PAGE_WRITECOPY: return "WRITECOPY";
    case PAGE_EXECUTE_READ: return "EXECUTE_READ";
    case PAGE_EXECUTE_READWRITE: return "EXECUTE_READWRITE";
    case PAGE_EXECUTE_WRITECOPY: return "EXECUTE_WRITECOPY";
    default: sprintf(buf[n & 3], "%#lx", p); return buf[n++ & 3];
    }
}

static void test(HANDLE file, DWORD page_prot, DWORD access, const char *name)
{
    HANDLE map = CreateFileMappingA(file, NULL, page_prot, 0, 0, NULL);
    char *base = map ? MapViewOfFile(map, access, 0, 0, 0) : NULL;
    MEMORY_BASIC_INFORMATION mbi;
    DWORD old, got;
    char first;

    if (!base) { printf("%s: mapping failed %lu\n", name, GetLastError()); return; }
    base[1 * 4096] = 'x';
    for (int i = 0; i < 4; i++)
    {
        VirtualQuery(base + i * 4096, &mbi, sizeof(mbi));
        printf("%s page %d %-7s query %s\n", name, i, i == 1 ? "written" : "clean", prot(mbi.Protect));
    }
    /* the kernel writes into page 2, which the program has not written */
    SetFilePointer(file, 0, NULL, FILE_BEGIN);
    BOOL ok = ReadFile(file, base + 2 * 4096, 16, &got, NULL);
    VirtualQuery(base + 2 * 4096, &mbi, sizeof(mbi));
    printf("%s ReadFile into page 2: %s (%lu bytes), query %s\n", name, ok ? "ok" : "FAILED", got, prot(mbi.Protect));
    VirtualProtect(base + 4096, 4096, PAGE_READONLY, &old);
    printf("%s VirtualProtect written page: old %s\n", name, prot(old));
    VirtualProtect(base + 3 * 4096, 4096, PAGE_READONLY, &old);
    printf("%s VirtualProtect clean page: old %s\n", name, prot(old));
    UnmapViewOfFile(base);
    CloseHandle(map);
    SetFilePointer(file, 4096, NULL, FILE_BEGIN);
    ReadFile(file, &first, 1, &got, NULL);
    printf("%s file unchanged: %s\n", name, first == 'a' ? "yes" : "NO");
}

int main(void)
{
    char path[MAX_PATH], data[4 * 4096];
    HANDLE file;
    DWORD written;

    GetTempPathA(MAX_PATH, path);
    strcat(path, "vp2.bin");
    file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE | GENERIC_EXECUTE, 0, NULL, CREATE_ALWAYS,
                       FILE_FLAG_DELETE_ON_CLOSE, NULL);
    memset(data, 'a', sizeof(data));
    WriteFile(file, data, sizeof(data), &written, NULL);
    test(file, PAGE_WRITECOPY, FILE_MAP_COPY, "WRITECOPY");
    test(file, PAGE_EXECUTE_WRITECOPY, FILE_MAP_COPY | FILE_MAP_EXECUTE, "EXECUTE_WRITECOPY");
    CloseHandle(file);
    return 0;
}
