/* A thread that takes an access violation, which a vectored handler resumes (as Mono does for a
 * null reference), must get its x87 and MXCSR state back as it was: the control word, the status
 * word's stack top, the tag word and MXCSR unchanged, and x87 instructions working afterwards.
 * Under ARM64EC the context passes through an arm64 one, which has no x87 control word: Wine gave
 * the x64 context a control word of 0, single precision, and Unity's Mono computes Math.Sqrt with
 * FSQRT (docs/findings.md #121). With the argument "stack" the test also keeps two values on the
 * x87 stack across the exception, which FEX's ARM64EC module does not carry yet (#121, open).
 * Build:
 *   x86_64-w64-mingw32-clang -O1 x87-after-exception.c -o x87-after-exception64.exe
 *   i686-w64-mingw32-clang -O1 x87-after-exception.c -o x87-after-exception32.exe
 * Usage: x87-after-exception.exe [stack] */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

struct env { uint16_t cw, r0, sw, r1, tw, r2; uint32_t rest[4]; };

static volatile int faults;

static LONG CALLBACK handler(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    faults++;
#ifdef __x86_64__
    ep->ContextRecord->Rip += 3;   /* past the 3-byte load in fault() */
#else
    ep->ContextRecord->Eip += 3;
#endif
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void fault(void)
{
    /* a load through a null pointer, 3 bytes long: 8b 04 20 = mov (%rax), %eax with a SIB byte */
#ifdef __x86_64__
    __asm__ volatile("xor %%eax, %%eax\n\t.byte 0x8b, 0x04, 0x20" ::: "rax", "memory");
#else
    __asm__ volatile("xor %%eax, %%eax\n\t.byte 0x8b, 0x04, 0x20" ::: "eax", "memory");
#endif
}

static double x87_sin(double x)
{
    double r;
    __asm__ volatile("fldl %1\n\tfsin\n\tfstpl %0" : "=m"(r) : "m"(x));
    return r;
}

static int round_trip(const char *what, int load_x87)
{
    struct env before, after;
    unsigned mx_before, mx_after;
    int bad = 0;

    if (load_x87) __asm__ volatile("fld1\n\tfldpi");   /* two values live on the x87 stack */
    __asm__ volatile("fnstenv %0\n\tfldenv %0" : "=m"(before));
    __asm__ volatile("stmxcsr %0" : "=m"(mx_before));
    fault();
    __asm__ volatile("fnstenv %0\n\tfldenv %0" : "=m"(after));
    __asm__ volatile("stmxcsr %0" : "=m"(mx_after));
    if (load_x87)
    {
        double pi, one;
        __asm__ volatile("fstpl %0\n\tfstpl %1" : "=m"(pi), "=m"(one));
        if (pi != 3.141592653589793 || one != 1.0)
        {
            printf("%s: x87 stack values %.17g %.17g\n", what, pi, one);
            bad++;
        }
    }
    if (before.cw != after.cw) { printf("%s: control word %04x -> %04x\n", what, before.cw, after.cw); bad++; }
    if ((before.sw & 0x3800) != (after.sw & 0x3800))
    {
        printf("%s: TOP %d -> %d (status %04x -> %04x)\n", what, (before.sw >> 11) & 7, (after.sw >> 11) & 7,
               before.sw, after.sw);
        bad++;
    }
    if (before.tw != after.tw) { printf("%s: tag word %04x -> %04x\n", what, before.tw, after.tw); bad++; }
    if (mx_before != mx_after) { printf("%s: mxcsr %08x -> %08x\n", what, mx_before, mx_after); bad++; }
    double s = x87_sin(0.5);
    if (s != 0.479425538604203)
    {
        printf("%s: fsin(0.5) afterwards gives %.17g\n", what, s);
        bad++;
    }
    double two = 2.0, root;
    __asm__ volatile("fldl %1\n\tfsqrt\n\tfstpl %0" : "=m"(root) : "m"(two));
    if (root != 1.4142135623730951)
    {
        printf("%s: fsqrt(2) afterwards gives %.17g\n", what, root);
        bad++;
    }
    return bad;
}

int main(int argc, char **argv)
{
    int bad = 0, stack = argc > 1 && !strcmp(argv[1], "stack");
    AddVectoredExceptionHandler(1, handler);
    unsigned short cw = 0x27f;
    __asm__ volatile("fninit\n\tfldcw %0" :: "m"(cw));
    for (int i = 0; i < 4; i++)
    {
        bad += round_trip("empty stack", 0);
        if (stack) bad += round_trip("two values", 1);
        __asm__ volatile("fninit\n\tfldcw %0" :: "m"(cw));
    }
    unsigned mx = 0x9fc0;   /* DAZ, FTZ, round to nearest */
    __asm__ volatile("ldmxcsr %0" :: "m"(mx));
    bad += round_trip("DAZ+FTZ", 0);
    mx = 0x1f80;
    __asm__ volatile("ldmxcsr %0" :: "m"(mx));
    printf("%d faults, %s\n", faults, bad ? "FAIL" : "ok");
    return bad != 0;
}
