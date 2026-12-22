/* mp-litmus: message passing under x86 ordering. One thread stores data = i, then flag = i; the
 * other loads flag, then data. x86 keeps stores in order and loads in order (Intel SDM vol. 3,
 * 9.2.2), so data >= flag in every read; a read with data < flag is a reordering x86 never shows.
 * Prints the reorderings seen and the time taken; exit code 1 if there were any.
 * It caught FEX's disk cache handing blocks built for hardware TSO to a run without it
 * (docs/findings.md #128): run it once with HADRON_HARDWARE_TSO=1, then without, in one prefix.
 * Build: x86_64-w64-mingw32-clang -O2 mp-litmus.c -o mp-litmus.exe (or i686-w64-mingw32-clang) */
#include <windows.h>
#include <stdio.h>

#define N 20000000
static struct { volatile LONG v; char pad[124]; } data, flag;
static volatile LONG stop;

static DWORD WINAPI writer(void *arg)
{
    for (LONG i = 1; i <= N; i++) { data.v = i; flag.v = i; }
    stop = 1;
    return 0;
}

int main(void)
{
    LONGLONG bad = 0, reads = 0;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    HANDLE h = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    while (!stop) {
        LONG fl = flag.v;
        LONG d = data.v;
        if (d < fl) bad++;
        reads++;
    }
    WaitForSingleObject(h, INFINITE);
    QueryPerformanceCounter(&t1);
    printf("reorderings %lld of %lld reads, %.2f s\n", bad, reads, (double)(t1.QuadPart - t0.QuadPart) / f.QuadPart);
    return bad != 0;
}
