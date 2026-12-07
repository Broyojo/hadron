/* Decommit one 4 KB page of a host page whose other pages are read-only or executable:
 * the cleared page must read back as zero and the neighbours keep their bytes and protection. */
#include <windows.h>
#include <stdio.h>

static int check(DWORD neighbour, const char *name)
{
    unsigned char *p = VirtualAlloc(NULL, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    MEMORY_BASIC_INFORMATION info;
    DWORD old;
    memset(p, 0x5a, 65536);
    if (!VirtualProtect(p, 65536, neighbour, &old)) return 1;
    if (!VirtualFree(p + 4096, 4096, MEM_DECOMMIT)) return 2;
    if (VirtualAlloc(p + 4096, 4096, MEM_COMMIT, PAGE_READWRITE) != p + 4096) return 3;
    VirtualQuery(p, &info, sizeof(info));
    if (info.Protect != neighbour) { printf("FAIL %s: neighbour protection %lx\n", name, info.Protect); return 5; }
    p[4096] = 1; /* the recommitted page is writable */
    p[4096] = 0;
    /* reading a no-access page faults, as on Windows: make the neighbours readable to compare them */
    if (neighbour == PAGE_NOACCESS && (!VirtualProtect(p, 4096, PAGE_READONLY, &old) ||
                                       !VirtualProtect(p + 8192, 65536 - 8192, PAGE_READONLY, &old)))
        return 9;
    for (unsigned i = 0; i < 16384; i++)
    {
        unsigned char want = i >= 4096 && i < 8192 ? 0 : 0x5a;
        if (p[i] != want) { printf("FAIL %s: byte %u is %02x\n", name, i, p[i]); return 4; }
    }
    VirtualFree(p, 0, MEM_RELEASE);
    printf("PASS %s\n", name);
    return 0;
}

/* The last 4 KB of a 20 KB view: its host page reaches past the view. */
static int short_view(void)
{
    unsigned char *p = VirtualAlloc(NULL, 20480, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    memset(p, 0x5a, 20480);
    if (!VirtualFree(p + 16384, 4096, MEM_DECOMMIT)) return 6;
    if (VirtualAlloc(p + 16384, 4096, MEM_COMMIT, PAGE_READWRITE) != p + 16384) return 7;
    for (unsigned i = 0; i < 20480; i++)
        if (p[i] != (i < 16384 ? 0x5a : 0)) { printf("FAIL short view: byte %u is %02x\n", i, p[i]); return 8; }
    VirtualFree(p, 0, MEM_RELEASE);
    printf("PASS short view\n");
    return 0;
}

int main(void)
{
    return short_view() || check(PAGE_READONLY, "read-only neighbours") || check(PAGE_EXECUTE_READ, "executable neighbours")
        || check(PAGE_NOACCESS, "no-access neighbours");
}
