/* Code that ends at the last committed page of an executable reservation, with a conditional branch
   whose fall-through is the first page still only reserved. The branch is always taken, so the
   reserved page is never run or read by the program; on Windows the call returns 1.
   An emulator that counts reserved pages as executable decodes the fall-through, faults reading
   the reserved page while compiling, and (FEX's WoW64 frontend before the fix) hangs or crashes.
   Arguments: rwx (default) reserves with PAGE_EXECUTE_READWRITE, rx with PAGE_EXECUTE_READ, na with
   PAGE_NOACCESS (a control: no emulator counts that as executable).
   Build: i686-w64-mingw32-clang -O1 reserved-code-neighbour.c -o reserved-code-neighbour.exe
   (x86_64-w64-mingw32-clang for the ARM64EC frontend; the argument arrives in rcx there) */
#include <stdio.h>
#include <string.h>
#include <windows.h>

typedef int (__fastcall *fn_t)(int);
static volatile LONG done, result;
static fn_t entry;

static DWORD WINAPI run(void *arg)
{
    result = entry(1);
    InterlockedExchange(&done, 1);
    return 0;
}

int main(int argc, char **argv)
{
    DWORD reserve_prot = PAGE_EXECUTE_READWRITE;
    unsigned char *base, *code;
    HANDLE thread;
    int i;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1 && !strcmp(argv[1], "rx")) reserve_prot = PAGE_EXECUTE_READ;
    if (argc > 1 && !strcmp(argv[1], "na")) reserve_prot = PAGE_NOACCESS;
    base = VirtualAlloc(NULL, 0x20000, MEM_RESERVE, reserve_prot);
    if (!base || !VirtualAlloc(base, 0x10000, MEM_COMMIT, PAGE_EXECUTE_READWRITE))
    {
        printf("FAIL: VirtualAlloc %lu\n", GetLastError());
        return 1;
    }
    code = base + 0x10000 - 0x10;
    /* base+0xfff0: mov eax, 1; ret */
    code[0] = 0xb8; code[1] = 1; code[2] = code[3] = code[4] = 0; code[5] = 0xc3;
    for (i = 6; i < 12; i++) code[i] = 0x90;
    /* base+0xfffc: test ecx, ecx; jnz base+0xfff0; falls through into base+0x10000, only reserved */
    code[12] = 0x85; code[13] = 0xc9; code[14] = 0x75; code[15] = 0xf0;
    FlushInstructionCache(GetCurrentProcess(), base, 0x10000);
    entry = (fn_t)(code + 12);

    printf("reserved with protection %#lx at %p, entry %p, fall-through %p\n", reserve_prot, base, entry, base + 0x10000);
    thread = CreateThread(NULL, 0, run, NULL, 0, NULL);
    for (i = 0; i < 100 && !done; i++) Sleep(100);
    if (!done)
    {
        printf("HANG: the call did not return in 10 s\n");
        TerminateProcess(GetCurrentProcess(), 2);
    }
    printf("%s: returned %ld\n", result == 1 ? "PASS" : "FAIL", result);
    CloseHandle(thread);
    return result == 1 ? 0 : 1;
}
