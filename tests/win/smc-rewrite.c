/* smc-rewrite: x86 code rewritten in place at an address that already ran, as a JIT that reuses
 * its code memory does (issue #278: LuaJIT 1.1.4, S.T.A.L.K.E.R.: Call of Pripyat's shader scripts).
 * Each case writes add(a,b) at an address, calls it, writes sub(a,b) at the same address with plain
 * byte stores, and calls it again. On Windows the second call returns a-b: an x86 CPU sees its own
 * stores to code (Intel SDM vol. 3, 11.6) without FlushInstructionCache. Prints one line per case;
 * the exit code is the number of failures. docs/findings.md #129: the in-place cases fail on 16K
 * host pages (Hadron 0.4.1 and older, and builds without the cross-architecture entitlement) and
 * pass on 4K ones.
 * Build (i386 only: the functions are 32-bit cdecl code):
 *   i686-w64-mingw32-clang -O1 smc-rewrite.c -o smc-rewrite.exe */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef int (__cdecl *fn2)(int, int);
/* mov eax,[esp+4]; add eax,[esp+8]; ret  /  the same with sub */
static const unsigned char ADD[] = {0x8b,0x44,0x24,0x04, 0x03,0x44,0x24,0x08, 0xc3};
static const unsigned char SUB[] = {0x8b,0x44,0x24,0x04, 0x2b,0x44,0x24,0x08, 0xc3};

static void put(volatile unsigned char *dst, const unsigned char *src, size_t n)
{
    for (size_t i = 0; i < n; i++) dst[i] = src[i]; /* byte stores, no memcpy */
}

static int failures;
static void check(const char *name, int got)
{
    printf("%-40s %s (got %d, want 16)\n", name, got == 16 ? "PASS" : "FAIL", got);
    if (got != 16) failures++;
}

/* Run add at p, then sub at p. `between` runs between writing sub and calling it. */
static int add_then_sub(unsigned char *p, void (*between)(unsigned char *))
{
    int r;
    put(p, ADD, sizeof(ADD));
    r = ((fn2)p)(20, 4);
    if (r != 24) printf("  add returned %d\n", r);
    r = ((fn2)p)(20, 4); /* twice, so that it is surely translated and linked */
    put(p, SUB, sizeof(SUB));
    if (between) between(p);
    return ((fn2)p)(20, 4);
}

static void flush(unsigned char *p) { FlushInstructionCache(GetCurrentProcess(), p, sizeof(SUB)); }

int main(void)
{
    SYSTEM_INFO si; GetSystemInfo(&si);
    printf("page size %lu, granularity %lu\n", si.dwPageSize, si.dwAllocationGranularity);

    /* 1: RWX memory, rewrite in place */
    unsigned char *rwx = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    check("rwx in place", add_then_sub(rwx, NULL));
    /* 2: the same with FlushInstructionCache, as a control */
    check("rwx in place + FlushInstructionCache", add_then_sub(rwx + 0x100, flush));
    /* 3: code in the second 4K page of a 16K block, data written to the first meanwhile */
    {
        unsigned char *p = rwx + 0x5000;
        put(p, ADD, sizeof(ADD)); ((fn2)p)(20, 4); ((fn2)p)(20, 4);
        memset(rwx + 0x4000, 0xcc, 64);
        put(p, SUB, sizeof(SUB));
        check("rwx, neighbour page written first", ((fn2)p)(20, 4));
    }
    /* 4: code at the end of one allocation's page, rest of the 16K host page RWX elsewhere */
    {
        unsigned char *p = rwx + 0x8000 + 0x1000 - 0x40;
        check("rwx, end of a 4K page", add_then_sub(p, NULL));
    }
    /* 5: free and allocate again at the same address */
    {
        unsigned char *a = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        put(a, ADD, sizeof(ADD)); ((fn2)a)(20, 4); ((fn2)a)(20, 4);
        VirtualFree(a, 0, MEM_RELEASE);
        unsigned char *b = VirtualAlloc(a, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (b != a) printf("  realloc at %p, not %p\n", b, a);
        put(b, SUB, sizeof(SUB));
        check("free and allocate again", ((fn2)b)(20, 4));
    }
    /* 6: decommit and commit again */
    {
        unsigned char *a = rwx + 0xc000;
        put(a, ADD, sizeof(ADD)); ((fn2)a)(20, 4); ((fn2)a)(20, 4);
        VirtualFree(a, 0x1000, MEM_DECOMMIT);
        VirtualAlloc(a, 0x1000, MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        put(a, SUB, sizeof(SUB));
        check("decommit and commit again", ((fn2)a)(20, 4));
    }
    /* 7: RW, then RX through VirtualProtect, as W^X JITs do */
    {
        DWORD old;
        unsigned char *a = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        put(a, ADD, sizeof(ADD));
        VirtualProtect(a, 0x1000, PAGE_EXECUTE_READ, &old);
        ((fn2)a)(20, 4); ((fn2)a)(20, 4);
        VirtualProtect(a, 0x1000, PAGE_READWRITE, &old);
        put(a, SUB, sizeof(SUB));
        VirtualProtect(a, 0x1000, PAGE_EXECUTE_READ, &old);
        check("RW/RX flips", ((fn2)a)(20, 4));
    }
    /* 8: an executable heap, as a JIT on top of malloc-like allocation */
    {
        HANDLE h = HeapCreate(HEAP_CREATE_ENABLE_EXECUTE, 0, 0);
        unsigned char *a = HeapAlloc(h, 0, 64);
        put(a, ADD, sizeof(ADD)); ((fn2)a)(20, 4); ((fn2)a)(20, 4);
        HeapFree(h, 0, a);
        unsigned char *b = HeapAlloc(h, 0, 64);
        if (b != a) printf("  heap gave %p, not %p\n", b, a);
        put(b, SUB, sizeof(SUB));
        check("executable heap, freed and reused", ((fn2)b)(20, 4));
    }
    /* 9: code has run in all four 4K pages of the 16K page before the rewrite, so every page of it
     * is write-protected for the translator: passes on 16K host pages too */
    {
        unsigned char *a = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        for (int i = 3; i >= 0; i--)
        {
            put(a + i * 0x1000, ADD, sizeof(ADD));
            ((fn2)(a + i * 0x1000))(20, 4); ((fn2)(a + i * 0x1000))(20, 4);
        }
        put(a, SUB, sizeof(SUB));
        check("all four 4K pages of a 16K page ran", ((fn2)a)(20, 4));
    }
    printf("%d failed\n", failures);
    return failures;
}
