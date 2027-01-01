/* code-reuse: x86 code that a program makes at run time, changes in place and runs again, as script
 * engines such as LuaJIT do. FEX keeps translations of such code and uses them again when its bytes
 * did not change (FEX 0016); this checks that it never uses one whose bytes did.
 *
 *   constants  changes one constant, displacement or instruction of a small function, 12 kinds
 *   callback   a function calls back, and the callback rewrites the code it is about to return to
 *   add        a 64 KB area gets one function at a time, and every older one runs after each. Also
 *              prints the time per added function, with and without protection changes around it
 *
 * Every part runs with writable code and with VirtualProtect around each change, on several threads.
 * Run it twice, so that the second run loads from FEX's disk cache. An early version of 0016 failed
 * with the cache on, and only then. The exit code is 1 if any result was wrong. "callback" and "add"
 * are 64-bit only.
 * Build: x86_64-w64-mingw32-clang -O2 code-reuse.c -o code-reuse.exe
 *        i686-w64-mingw32-clang -O2 code-reuse.c -o code-reuse32.exe */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static void *code_alloc(size_t n) { return VirtualAlloc(0, n, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); }
static void code_free(void *p, size_t n) { (void)n; VirtualFree(p, 0, MEM_RELEASE); }
static void protect(void *p, size_t n, DWORD prot)
{
    DWORD old;
    VirtualProtect(p, n, prot, &old);
    if (prot == PAGE_EXECUTE_READ) FlushInstructionCache(GetCurrentProcess(), p, n);
}
static void writable(void *p, size_t n) { protect(p, n, PAGE_READWRITE); }
static void executable(void *p, size_t n) { protect(p, n, PAGE_EXECUTE_READ); }
static void both(void *p, size_t n) { protect(p, n, PAGE_EXECUTE_READWRITE); }
#ifdef __x86_64__
static double now_ns(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart * 1e9 / (double)f.QuadPart;
}
#endif
typedef HANDLE thread_t;
#define THREAD(name) static DWORD WINAPI name(void *arg)
static void start(thread_t *t, LPTHREAD_START_ROUTINE f, int id) { *t = CreateThread(0, 0, f, (void *)(intptr_t)id, 0, 0); }
static void join(thread_t t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
#else /* Linux, to run it under FEX's own Linux build */
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
static void *code_alloc(size_t n) { return mmap(0, n, 7, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); }
static void code_free(void *p, size_t n) { munmap(p, n); }
static void writable(void *p, size_t n) { mprotect(p, n, PROT_READ | PROT_WRITE); }
static void executable(void *p, size_t n) { mprotect(p, n, PROT_READ | PROT_EXEC); }
static void both(void *p, size_t n) { mprotect(p, n, 7); }
#ifdef __x86_64__
static double now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e9 + t.tv_nsec;
}
#endif
typedef pthread_t thread_t;
#define THREAD(name) static void *name(void *arg)
static void start(thread_t *t, void *(*f)(void *), int id) { pthread_create(t, 0, f, (void *)(intptr_t)id); }
static void join(thread_t t) { pthread_join(t, 0); }
#endif

#define THREADS 4
static void on_threads(
#ifdef _WIN32
    LPTHREAD_START_ROUTINE f)
#else
    void *(*f)(void *))
#endif
{
    thread_t t[THREADS];
    for (int i = 0; i < THREADS; i++) start(&t[i], f, i);
    for (int i = 0; i < THREADS; i++) join(t[i]);
}

/* ---- constants ---- */

enum { KINDS = 12, AREA = 1 << 16 };
static const char *const kind_names[KINDS] = {
    "mov eax, imm32", "mov r64, imm64", "add eax, imm32", "load [disp32]", "load [reg+disp32]",
    "load [reg*4+disp32]", "call rel32", "jmp rel32", "nop changed to add", "loop with a constant",
    "store imm32 to stack", "multi-block, last constant",
};
static long wrong[KINDS], runs;

#define BYTES(...)                                                                                 \
    do { const unsigned char b_[] = {__VA_ARGS__}; memcpy(p, b_, sizeof b_); p += sizeof b_; } while (0)
#define IMM32(v) do { int32_t i_ = (int32_t)(v); memcpy(p, &i_, 4); p += 4; } while (0)
#define REL32(target) IMM32((intptr_t)(target) - (intptr_t)(p + 4))

/* Puts the area's address into rcx or ecx. */
static unsigned char *load_area(unsigned char *p, unsigned char *area)
{
    uintptr_t a = (uintptr_t)area;
    if (sizeof a == 8) BYTES(0x48);
    BYTES(0xb9);
    memcpy(p, &a, sizeof a);
    return p + sizeof a;
}

/* Writes the function of a kind for value v to p and returns what it has to return. The area starts
 * with 256 integers, then 64 functions that return 70000 plus their number. */
static uint64_t make(int kind, unsigned char *area, unsigned char *p, int v)
{
    const int32_t *data = (const int32_t *)area;
    const int32_t c = 0x12345 + v * 7;
    const int helper = v % 64;
    switch (kind) {
    case 0: BYTES(0xb8); IMM32(c); BYTES(0xc3); return (uint32_t)c;
    case 1:
        if (sizeof(void *) == 8) {
            uint64_t q = 0x1122334400000000ull + c;
            BYTES(0x48, 0xb8); memcpy(p, &q, 8); p += 8; BYTES(0xc3);
            return q;
        }
        return make(0, area, p, v);
    case 2: BYTES(0x31, 0xc0, 0x05); IMM32(c); BYTES(0xc3); return (uint32_t)c;
    case 3: /* relative to rip in 64-bit code, absolute in 32-bit code */
        BYTES(0x8b, 0x05);
        if (sizeof(void *) == 8) REL32(area + v % 200 * 4); else IMM32((intptr_t)(area + v % 200 * 4));
        BYTES(0xc3);
        return (uint32_t)data[v % 200];
    case 4: p = load_area(p, area); BYTES(0x8b, 0x81); IMM32(128 + v % 100 * 4); BYTES(0xc3); return (uint32_t)data[32 + v % 100];
    case 5: /* edx = 2 */
        p = load_area(p, area); BYTES(0xba, 2, 0, 0, 0, 0x8b, 0x84, 0x91); IMM32(128 + v % 100 * 4); BYTES(0xc3);
        return (uint32_t)data[34 + v % 100];
    case 6: /* sub rsp, 8 or esp, 8; call; add; ret */
        if (sizeof(void *) == 8) BYTES(0x48);
        BYTES(0x83, 0xec, 0x08, 0xe8); REL32(area + 1024 + helper * 16);
        if (sizeof(void *) == 8) BYTES(0x48);
        BYTES(0x83, 0xc4, 0x08, 0xc3);
        return 70000 + helper;
    case 7: BYTES(0xe9); REL32(area + 1024 + helper * 16); return 70000 + helper;
    case 8:
        BYTES(0xb8, 5, 0, 0, 0);
        if (v & 1) BYTES(0x0f, 0x1f, 0x80, 0, 0, 0, 0); else BYTES(0x05, 0x40, 0x42, 0x0f, 0x00, 0x66, 0x90);
        BYTES(0xc3);
        return v & 1 ? 5 : 1000005;
    case 9: BYTES(0x31, 0xc0, 0xb9, 3, 0, 0, 0, 0x05); IMM32(c); BYTES(0xff, 0xc9, 0x75, 0xf7, 0xc3); return (uint32_t)(3 * c);
    case 10: BYTES(0xc7, 0x44, 0x24, 0xf8); IMM32(c); BYTES(0x8b, 0x44, 0x24, 0xf8, 0xc3); return (uint32_t)c;
    default:
        BYTES(0x31, 0xc0, 0x85, 0xc0, 0x74, 0x03, 0x0f, 0x0b, 0x90, 0x85, 0xc0, 0x75, 0x06, 0x05); IMM32(c);
        BYTES(0xc3, 0x0f, 0x0b);
        return (uint32_t)c;
    }
}

static void check(int kind, const unsigned char *p, uint64_t want)
{
    uint64_t got = sizeof(void *) == 8 ? ((uint64_t(*)(void))(uintptr_t)p)() : ((uint32_t(*)(void))(uintptr_t)p)();
    if (got != want) __atomic_fetch_add(&wrong[kind], 1, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(&runs, 1, __ATOMIC_SEQ_CST);
}

THREAD(constants)
{
    const int id = (int)(intptr_t)arg;
    unsigned char *area = code_alloc(AREA);
    for (int i = 0; i < 256; i++) ((int32_t *)area)[i] = 0x510000 + i * 3;
    for (int i = 0; i < 64; i++) {
        unsigned char *p = area + 1024 + i * 16;
        BYTES(0xb8); IMM32(70000 + i); BYTES(0xc3);
    }
    for (int flip = 0; flip < 2; flip++)
        for (int kind = 0; kind < KINDS; kind++) {
            unsigned char *p = area + 4096 + kind * 2048 + flip * 1024;
            for (int r = 0; r < 150; r++) {
                if (flip) writable(area, AREA);
                uint64_t want = make(kind, area, p, r / 2 * 3 + (r & 1) * 2 + id);
                if (flip) executable(area, AREA);
                check(kind, p, want);
                check(kind, p, want);
                if (flip) { /* nothing changed: the old translation is right */
                    writable(area, AREA);
                    executable(area, AREA);
                    check(kind, p, want);
                }
            }
            if (flip) both(area, AREA);
        }
    code_free(area, AREA);
    return 0;
}

#ifdef __x86_64__
/* The generated code uses the System V convention: the argument is in edi. */
typedef __attribute__((sysv_abi)) int (*fn)(int);

/* ---- callback ---- */

static long callback_wrong;
static __thread unsigned char *cb_area;
static __thread int cb_new, cb_how; /* 0: writable code, 1: protection changes, 2: no rewrite */

static __attribute__((sysv_abi)) int rewrite(int x)
{
    if (cb_how == 1) writable(cb_area, 8192);
    if (cb_how != 2) memcpy(cb_area + 64 + 22, &cb_new, 4);
    if (cb_how == 1) executable(cb_area, 8192);
    return x + 1;
}

THREAD(callback)
{
    const int id = (int)(intptr_t)arg;
    cb_area = code_alloc(8192);
    for (int r = 0; r < 400; r++) {
        cb_how = (r >> 3) % 3;
        if (cb_how == 1) writable(cb_area, 8192); else both(cb_area, 8192);
        const int first = r * 3 + id;
        const uint64_t target = (uintptr_t)rewrite;
        unsigned char *p = cb_area + 64;
        BYTES(0x48, 0x83, 0xec, 0x08, 0x48, 0xb8); memcpy(p, &target, 8); p += 8; /* sub rsp, 8; mov rax, rewrite */
        BYTES(0xff, 0xd0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x05); IMM32(first);      /* call rax; nops; add eax, first */
        BYTES(0x48, 0x83, 0xc4, 0x08, 0xc3);                                      /* add rsp, 8; ret */
        if (cb_how == 1) executable(cb_area, 8192);
        for (int k = 0; k < 4; k++) {
            cb_new = r * 1000 + k * 7 + id;
            if (((fn)(cb_area + 64))(k) != k + 1 + (cb_how != 2 ? cb_new : first))
                __atomic_fetch_add(&callback_wrong, 1, __ATOMIC_SEQ_CST);
        }
    }
    code_free(cb_area, 8192);
    return 0;
}

/* ---- add ---- */

static long add_wrong;

static void put_function(unsigned char *p, int v)
{
    for (int j = 0; j < 12; j++) BYTES(0x8d, 0x7c, 0x3f, (unsigned char)(v + j)); /* lea edi, [rdi+rdi+v+j] */
    BYTES(0x89, 0xf8, 0x05); IMM32(v); BYTES(0xc3);                               /* mov eax, edi; add eax, v; ret */
}
static int function_result(int v, int x)
{
    for (int j = 0; j < 12; j++) x = 2 * x + (signed char)(v + j);
    return x + v;
}

/* Returns ns per added function. */
static double add_functions(int flip, int rewrite_old, int count, int seed)
{
    unsigned char *area = code_alloc(AREA);
    int value[256];
    double t = now_ns();
    for (int i = 0; i < count; i++) {
        if (flip) writable(area, AREA);
        put_function(area + i * 256, value[i] = i * 7 + seed);
        if (rewrite_old && i > 4) {
            int q = (i * 13 + seed) % i;
            put_function(area + q * 256, value[q] = i * 31 + seed);
        }
        if (flip) executable(area, AREA);
        for (int q = 0; q <= i; q++)
            if (((fn)(area + q * 256))(q + 1) != function_result(value[q], q + 1))
                __atomic_fetch_add(&add_wrong, 1, __ATOMIC_SEQ_CST);
    }
    t = now_ns() - t;
    code_free(area, AREA);
    return t / count;
}
THREAD(add)
{
    for (int r = 0; r < 3; r++) add_functions(!(r & 1), 1, 60, (int)(intptr_t)arg * 77 + r);
    return 0;
}
#endif

int main(void)
{
    long failed = 0;
    on_threads(constants);
    for (int k = 0; k < KINDS; k++) {
        if (wrong[k]) printf("  %s: %ld wrong\n", kind_names[k], wrong[k]);
        failed += wrong[k];
    }
    printf("constants: %ld of %ld wrong\n", failed, runs);
#ifdef __x86_64__
    on_threads(callback);
    printf("callback: %ld of %d wrong\n", callback_wrong, THREADS * 1600);
    add_functions(1, 0, 64, 1);
    for (int flip = 1; flip >= 0; flip--)
        for (int old = 0; old < 2; old++)
            printf("add: %.0f ns per function, protection %s, old functions %s\n", add_functions(flip, old, 128, 3),
                   flip ? "changes" : "stays", old ? "rewritten" : "stay");
    on_threads(add);
    printf("add: %ld wrong\n", add_wrong);
    failed += callback_wrong + add_wrong;
#endif
    printf("RESULT %s\n", failed ? "FAIL" : "PASS");
    return failed != 0;
}
