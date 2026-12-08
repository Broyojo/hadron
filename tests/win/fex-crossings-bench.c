/* CPU micro-benchmarks: same source built for x86-64 (FEX) and arm64 (native), ns per operation.
 * Most of them call into Wine (locks, heap, last error, TLS, timers), so they measure the cost of
 * crossing between translated and native code.
 * Build: x86_64-w64-mingw32-clang -O2 fex-crossings-bench.c -o fex-crossings-bench.exe (and
 * aarch64-w64-mingw32-clang for the native numbers). */
#define _WIN32_WINNT 0x0A00
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>

#define NOINLINE __attribute__((noinline))
static volatile uint64_t sink;
static double freq;

static double now(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter( &c );
    return (double)c.QuadPart / freq;
}

static const char *only;
static void report(const char *name, double secs, double ops)
{
    printf("%-14s %10.3f ns/op  (%.3fs)\n", name, secs * 1e9 / ops, secs);
}
#define RUN(name, ops, body) do { if (!only || strstr(only, name)) { double t0 = now(); body; report(name, now() - t0, (double)(ops)); } } while (0)

static NOINLINE uint64_t b_int(uint64_t n)
{
    uint64_t x = 88172645463325252ull, h = 0;
    for (uint64_t i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; h = (h ^ x) * 0x100000001b3ull; }
    return h;
}

/* dependent loads through memory (pointer chase in L1/L2) */
static uint32_t chase[1 << 16];
static NOINLINE uint32_t b_chase(uint64_t n)
{
    uint32_t p = 0;
    for (uint64_t i = 0; i < n; i++) p = chase[p];
    return p;
}

/* scalar loads + stores over a 256 KB array (L2): a[i] = a[i-1] + a[i] (no vectorizing) */
static uint32_t arr[1 << 16];
static NOINLINE void b_ldst(int passes)
{
    for (int p = 0; p < passes; p++)
        for (size_t i = 1; i < ARRAYSIZE(arr); i++) arr[i] = arr[i - 1] * 3 + arr[i];
}

/* struct-heavy code: read-modify-write of fields through pointers, like game objects */
struct obj { float x, y, vx, vy; int alive, pad[3]; };
static struct obj objs[4096];
static NOINLINE void b_objs(int passes)
{
    for (int p = 0; p < passes; p++)
        for (int i = 0; i < 4096; i++)
        {
            struct obj *o = &objs[i];
            if (!o->alive) continue;
            o->x += o->vx * 0.016f; o->y += o->vy * 0.016f;
            if (o->y < 0) { o->y = 0; o->vy = -o->vy * 0.5f; }
            o->vy -= 9.8f * 0.016f;
        }
}

static char *bufa, *bufb;
#define COPY_SZ (16 << 20)
static NOINLINE void b_memcpy(int n) { for (int i = 0; i < n; i++) { memcpy( bufb, bufa, COPY_SZ ); bufa[i & 4095]++; } }
static NOINLINE void b_copyloop(int n)
{
    for (int i = 0; i < n; i++)
    {
        uint64_t *d = (uint64_t *)bufb, *s = (uint64_t *)bufa;
        for (size_t j = 0; j < COPY_SZ / 8; j++) d[j] = s[j];
        __asm__ volatile("" ::: "memory");
    }
}
static NOINLINE void b_repmovsb(int n)
{
    for (int i = 0; i < n; i++)
    {
#ifdef __x86_64__
        void *d = bufb, *s = bufa; size_t c = COPY_SZ;
        __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(c) :: "memory");
#else
        memcpy( bufb, bufa, COPY_SZ );
#endif
    }
}
static NOINLINE void b_memset(int n) { for (int i = 0; i < n; i++) memset( bufb, i, COPY_SZ ); }

static volatile LONG64 cnt;
static NOINLINE void b_xadd(int n) { for (int i = 0; i < n; i++) InterlockedIncrement64( &cnt ); }
static NOINLINE void b_cas(int n) { for (int i = 0; i < n; i++) InterlockedCompareExchange64( &cnt, i + 1, i ); }

static DWORD WINAPI xadd_worker(void *arg) { b_xadd( (int)(INT_PTR)arg ); return 0; }
static void contended(int threads, int n)
{
    HANDLE th[8];
    for (int i = 0; i < threads; i++) th[i] = CreateThread( NULL, 0, xadd_worker, (void *)(INT_PTR)n, 0, NULL );
    WaitForMultipleObjects( threads, th, TRUE, INFINITE );
    for (int i = 0; i < threads; i++) CloseHandle( th[i] );
}

static CRITICAL_SECTION cs;
static SRWLOCK srw = SRWLOCK_INIT;
static NOINLINE void b_cs(int n) { for (int i = 0; i < n; i++) { EnterCriticalSection( &cs ); sink++; LeaveCriticalSection( &cs ); } }
static NOINLINE void b_srw(int n) { for (int i = 0; i < n; i++) { AcquireSRWLockExclusive( &srw ); sink++; ReleaseSRWLockExclusive( &srw ); } }
static DWORD WINAPI cs_worker(void *arg) { b_cs( (int)(INT_PTR)arg ); return 0; }
static void cs_contended(int threads, int n)
{
    HANDLE th[8];
    for (int i = 0; i < threads; i++) th[i] = CreateThread( NULL, 0, cs_worker, (void *)(INT_PTR)n, 0, NULL );
    WaitForMultipleObjects( threads, th, TRUE, INFINITE );
    for (int i = 0; i < threads; i++) CloseHandle( th[i] );
}

static NOINLINE void b_qpc(int n) { LARGE_INTEGER c; for (int i = 0; i < n; i++) { QueryPerformanceCounter( &c ); sink += c.QuadPart; } }
static NOINLINE void b_tid(int n) { for (int i = 0; i < n; i++) sink += GetCurrentThreadId(); }
static NOINLINE void b_tls(int n, DWORD idx) { for (int i = 0; i < n; i++) sink += (uintptr_t)TlsGetValue( idx ); }
static NOINLINE void b_rdtsc(int n)
{
    for (int i = 0; i < n; i++)
    {
#ifdef __x86_64__
        sink += __builtin_ia32_rdtsc();
#else
        uint64_t v; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v)); sink += v;
#endif
    }
}
static NOINLINE void b_malloc(int n) { for (int i = 0; i < n; i++) { void *p = malloc( 16 + (i & 255) ); sink += (uintptr_t)p; free( p ); } }
static NOINLINE void b_heap(int n) { HANDLE h = GetProcessHeap(); for (int i = 0; i < n; i++) { void *p = HeapAlloc( h, 0, 16 + (i & 255) ); sink += (uintptr_t)p; HeapFree( h, 0, p ); } }
static NOINLINE void b_cpunum(int n) { for (int i = 0; i < n; i++) sink += GetCurrentProcessorNumber(); }
typedef ULONG (WINAPI *ntcpu_t)(void);
static NOINLINE void b_ntcpu(int n, ntcpu_t f) { for (int i = 0; i < n; i++) sink += f(); }
static NOINLINE void b_lasterr(int n) { for (int i = 0; i < n; i++) sink += GetLastError(); }
static NOINLINE void b_tick(int n) { for (int i = 0; i < n; i++) sink += GetTickCount64(); }
static NOINLINE void b_yield(int n) { for (int i = 0; i < n; i++) SwitchToThread(); }

static HANDLE ev1, ev2;
static DWORD WINAPI pong(void *arg)
{
    int n = (int)(INT_PTR)arg;
    for (int i = 0; i < n; i++) { WaitForSingleObject( ev1, INFINITE ); SetEvent( ev2 ); }
    return 0;
}
static void pingpong(int n)
{
    HANDLE t = CreateThread( NULL, 0, pong, (void *)(INT_PTR)n, 0, NULL );
    for (int i = 0; i < n; i++) { SetEvent( ev1 ); WaitForSingleObject( ev2, INFINITE ); }
    WaitForSingleObject( t, INFINITE ); CloseHandle( t );
}

/* WaitOnAddress ping-pong (how this Wine waits on contended locks) */
static volatile LONG wflag;
static DWORD WINAPI wpong(void *arg)
{
    int n = (int)(INT_PTR)arg;
    for (int i = 0; i < n; i++)
    {
        LONG v = 0;
        while (wflag == 0) WaitOnAddress( &wflag, &v, sizeof(v), INFINITE );
        wflag = 0; WakeByAddressSingle( (void *)&wflag );
    }
    return 0;
}
static void wpingpong(int n)
{
    HANDLE t = CreateThread( NULL, 0, wpong, (void *)(INT_PTR)n, 0, NULL );
    for (int i = 0; i < n; i++)
    {
        LONG v = 1;
        wflag = 1; WakeByAddressSingle( (void *)&wflag );
        while (wflag == 1) WaitOnAddress( &wflag, &v, sizeof(v), INFINITE );
    }
    WaitForSingleObject( t, INFINITE ); CloseHandle( t );
}

static NOINLINE double b_fp(int n)
{
    double px[64], py[64], vx[64] = {0}, vy[64] = {0}, e = 0;
    for (int i = 0; i < 64; i++) { px[i] = sin(i); py[i] = cos(i * 1.3); }
    for (int s = 0; s < n; s++)
        for (int i = 0; i < 64; i++)
            for (int j = 0; j < 64; j++)
            {
                if (i == j) continue;
                double dx = px[j] - px[i], dy = py[j] - py[i];
                double d2 = dx * dx + dy * dy + 0.01, inv = 1.0 / (d2 * sqrt(d2));
                vx[i] += dx * inv * 1e-4; vy[i] += dy * inv * 1e-4;
            }
    for (int i = 0; i < 64; i++) e += vx[i] * vx[i] + vy[i] * vy[i];
    return e;
}
static NOINLINE float b_fpf(int n)
{
    float a = 1.0001f, b = 0.5f, c = 0;
    for (int i = 0; i < n; i++) { c = c * a + b; b = b * 0.99999f + 1e-6f; }
    return c;
}
/* x87: long double is 80-bit on x86-64 mingw (x87 instructions), double on arm64 */
static NOINLINE long double b_x87(int n)
{
    long double a = 1.0001L, b = 0.5L, c = 0;
    for (int i = 0; i < n; i++) { c = c * a + b; b = b * 0.99999L + 1e-6L; }
    return c;
}
static NOINLINE long double b_x87trans(int n)
{
    long double c = 0;
    for (int i = 0; i < n; i++) c += sqrtl( (long double)i ) + sinl( c );
    return c;
}

/* call/return heavy and indirect calls */
static NOINLINE int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
typedef uint64_t (*fn_t)(uint64_t);
static NOINLINE uint64_t f0(uint64_t x) { return x * 3 + 1; }
static NOINLINE uint64_t f1(uint64_t x) { return x ^ (x >> 3); }
static NOINLINE uint64_t f2(uint64_t x) { return x + 0x9e3779b9; }
static NOINLINE uint64_t f3(uint64_t x) { return x * 0x100000001b3ull; }
static fn_t table[4] = { f0, f1, f2, f3 };
static NOINLINE uint64_t b_indirect(int n) { uint64_t x = 1; for (int i = 0; i < n; i++) x = table[(x >> 7) & 3](x); return x; }
/* switch-heavy interpreter loop (jump table) */
static NOINLINE uint64_t b_switch(int n)
{
    uint64_t x = 1, acc = 0;
    for (int i = 0; i < n; i++)
    {
        switch ((x >> 5) & 7)
        {
        case 0: acc += x; break; case 1: acc ^= x; break; case 2: acc -= x >> 1; break; case 3: acc *= 3; break;
        case 4: acc += 7; break; case 5: acc ^= acc >> 3; break; case 6: acc += x << 2; break; default: acc--; break;
        }
        x = x * 6364136223846793005ull + 1442695040888963407ull;
    }
    return acc;
}

int main(int argc, char **argv)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency( &f ); freq = (double)f.QuadPart;
    setvbuf( stdout, NULL, _IONBF, 0 );
    if (argc > 1) only = argv[1];
#if defined(__x86_64__)
    printf("arch x86_64\n");
#else
    printf("arch aarch64\n");
#endif
    for (uint32_t i = 0; i < ARRAYSIZE(chase); i++) chase[i] = i;
    for (uint32_t i = ARRAYSIZE(chase) - 1; i > 0; i--) { uint32_t j = (i * 2654435761u) % i, t = chase[i]; chase[i] = chase[j]; chase[j] = t; }
    for (int i = 0; i < 4096; i++) { objs[i].alive = i % 7 != 0; objs[i].vx = i * 0.01f; objs[i].vy = 1; objs[i].y = 10; }
    bufa = VirtualAlloc( NULL, COPY_SZ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE );
    bufb = VirtualAlloc( NULL, COPY_SZ, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE );
    memset( bufa, 1, COPY_SZ ); memset( bufb, 2, COPY_SZ );
    InitializeCriticalSection( &cs );
    ev1 = CreateEventW( NULL, FALSE, FALSE, NULL ); ev2 = CreateEventW( NULL, FALSE, FALSE, NULL );
    DWORD tls = TlsAlloc(); TlsSetValue( tls, (void *)1 );

    int reps = argc > 2 ? atoi(argv[2]) : 1;
    for (int rep = 0; rep < reps; rep++) {
    RUN("int", 200000000, sink += b_int(200000000));
    RUN("chase", 100000000, sink += b_chase(100000000));
    RUN("ldst", 400 * 65535.0, b_ldst(400));
    RUN("objs", 4000 * 4096.0, b_objs(4000));
    RUN("memcpy16M", 40 * (double)COPY_SZ, b_memcpy(40));
    RUN("copyloop16M", 40 * (double)COPY_SZ, b_copyloop(40));
    RUN("repmovsb16M", 40 * (double)COPY_SZ, b_repmovsb(40));
    RUN("memset16M", 40 * (double)COPY_SZ, b_memset(40));
    RUN("xadd", 50000000, b_xadd(50000000));
    RUN("cas", 50000000, b_cas(50000000));
    RUN("xadd4thr", 4 * 5000000.0, contended(4, 5000000));
    RUN("cs", 20000000, b_cs(20000000));
    RUN("srw", 20000000, b_srw(20000000));
    RUN("cs4thr", 4 * 1000000.0, cs_contended(4, 1000000));
    RUN("qpc", 10000000, b_qpc(10000000));
    RUN("tid", 20000000, b_tid(20000000));
    RUN("tls", 20000000, b_tls(20000000, tls));
    RUN("rdtsc", 20000000, b_rdtsc(20000000));
    RUN("malloc", 10000000, b_malloc(10000000));
    RUN("heapalloc", 10000000, b_heap(10000000));
    RUN("syscall", 5000000, b_cpunum(5000000));
    { ntcpu_t f = (ntcpu_t)GetProcAddress( GetModuleHandleA("ntdll.dll"), "NtGetCurrentProcessorNumber" );
      RUN("ntsyscall", 5000000, b_ntcpu(5000000, f)); }
    RUN("lasterr", 20000000, b_lasterr(20000000));
    RUN("tick64", 20000000, b_tick(20000000));
    RUN("yield", 1000000, b_yield(1000000));
    RUN("eventpp", 20000, pingpong(20000));
    RUN("waitaddrpp", 20000, wpingpong(20000));
    RUN("fp", 2000 * 64 * 63.0, sink += (uint64_t)b_fp(2000));
    RUN("fpfloat", 100000000, sink += (uint64_t)b_fpf(100000000));
    RUN("x87", 20000000, sink += (uint64_t)b_x87(20000000));
    RUN("x87trans", 5000000, sink += (uint64_t)b_x87trans(5000000));
    RUN("fib", 7049155, sink += fib(32));
    RUN("indirect", 100000000, sink += b_indirect(100000000));
    RUN("switch", 100000000, sink += b_switch(100000000));
    }
    return 0;
}
