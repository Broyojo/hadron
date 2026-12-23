/* The x87 instructions that FEX runs through a softfloat fallback must leave every XMM register
 * (all 128 bits), MXCSR and the rest of the x87 stack as they were. Mono's JIT computes Math.Sin
 * and Math.Cos inline with FSIN and FCOS and keeps other doubles live in XMM registers across them.
 * Each instruction runs with a known pattern in XMM0-15 (XMM0-7 for 32-bit), with arguments inside
 * and outside the fast paths' ranges. Exit 0 when everything survives. FPTAN and FSINCOS of an
 * argument of 2^63 or more set C2 and push nothing (Intel SDM vol. 2), so the test pushes 1.0
 * itself then, to keep the stack's shape; the Windows VM showed that (1e300). Build:
 *   x86_64-w64-mingw32-clang -O2 x87-xmm-registers.c -o x87-xmm-registers64.exe
 *   i686-w64-mingw32-clang -O2 x87-xmm-registers.c -o x87-xmm-registers32.exe */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>

#ifdef __x86_64__
#define NX 16
#else
#define NX 8
#endif

struct block
{
    uint8_t xin[NX][16];
    uint8_t xout[NX][16];
    double in, out, below, below_out;
    uint32_t mxcsr_in, mxcsr_out;
} __attribute__((aligned(16)));

#define LOADX(n) "movdqu " #n "*16(%0), %%xmm" #n "\n\t"
#define STOREX(n) "movdqu %%xmm" #n ", " #n "*16+%c[xo](%0)\n\t"
#ifdef __x86_64__
#define LOADALL LOADX(0) LOADX(1) LOADX(2) LOADX(3) LOADX(4) LOADX(5) LOADX(6) LOADX(7) \
                LOADX(8) LOADX(9) LOADX(10) LOADX(11) LOADX(12) LOADX(13) LOADX(14) LOADX(15)
#define STOREALL STOREX(0) STOREX(1) STOREX(2) STOREX(3) STOREX(4) STOREX(5) STOREX(6) STOREX(7) \
                 STOREX(8) STOREX(9) STOREX(10) STOREX(11) STOREX(12) STOREX(13) STOREX(14) STOREX(15)
#define CLOB "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", \
             "xmm11", "xmm12", "xmm13", "xmm14", "xmm15"
#else
#define LOADALL LOADX(0) LOADX(1) LOADX(2) LOADX(3) LOADX(4) LOADX(5) LOADX(6) LOADX(7)
#define STOREALL STOREX(0) STOREX(1) STOREX(2) STOREX(3) STOREX(4) STOREX(5) STOREX(6) STOREX(7)
#define CLOB "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"
#endif

#define RUN(insns, b) \
    __asm__ volatile( \
        "ldmxcsr %c[mi](%0)\n\t" \
        "fldl %c[bl](%0)\n\t" \
        "fldl %c[in](%0)\n\t" \
        LOADALL \
        insns "\n\t" \
        STOREALL \
        "fstpl %c[out](%0)\n\t" \
        "fstpl %c[blo](%0)\n\t" \
        "stmxcsr %c[mo](%0)\n\t" \
        :: "r"(b), [in] "i"(offsetof(struct block, in)), [out] "i"(offsetof(struct block, out)), \
           [bl] "i"(offsetof(struct block, below)), [blo] "i"(offsetof(struct block, below_out)), \
           [mi] "i"(offsetof(struct block, mxcsr_in)), [mo] "i"(offsetof(struct block, mxcsr_out)), \
           [xo] "i"(offsetof(struct block, xout)) \
        : "memory", "eax", CLOB)

static int check(const char *name, struct block *b)
{
    int bad = 0;
    for (int i = 0; i < NX; i++)
        if (memcmp(b->xin[i], b->xout[i], 16))
        {
            uint64_t lo[2], hi[2];
            memcpy(lo, b->xin[i], 16);
            memcpy(hi, b->xout[i], 16);
            printf("%s(%g): xmm%d %016llx%016llx -> %016llx%016llx\n", name, b->in, i,
                   (unsigned long long)lo[1], (unsigned long long)lo[0], (unsigned long long)hi[1],
                   (unsigned long long)hi[0]);
            bad++;
        }
    if (b->below_out != b->below)
    {
        printf("%s(%g): st(1) %.17g -> %.17g\n", name, b->in, b->below, b->below_out);
        bad++;
    }
    if (b->mxcsr_out != b->mxcsr_in)
    {
        printf("%s(%g): mxcsr %08x -> %08x\n", name, b->in, b->mxcsr_in, b->mxcsr_out);
        bad++;
    }
    return bad;
}

int main(void)
{
    static const double args[] = { 0.5, -0.5, 1.0, 3.0, 1e-3, 100.0, 1e10, 1e300, -2.0 };
    static const unsigned mxcsrs[] = { 0x1f80, 0x9fc0, 0x3f80 };
    struct block b;
    int bad = 0;

    for (unsigned m = 0; m < sizeof(mxcsrs) / sizeof(mxcsrs[0]); m++)
        for (unsigned a = 0; a < sizeof(args) / sizeof(args[0]); a++)
        {
#define T(name, insns) \
            for (int i = 0; i < NX; i++) \
                for (int j = 0; j < 16; j++) b.xin[i][j] = (uint8_t)(0x11 * (i + 1) + j * 0x10 + 3); \
            memset(b.xout, 0, sizeof(b.xout)); \
            b.in = args[a]; b.below = 12345.678; b.below_out = 0; \
            b.mxcsr_in = mxcsrs[m]; b.mxcsr_out = 0; \
            RUN(insns, &b); \
            bad += check(name, &b);
            T("fsin", "fsin")
            T("fcos", "fcos")
            /* out of range (C2 set): nothing was pushed, so push what the next step pops */
#define PUSHED_IF_C2 "\n\tfnstsw %%ax\n\ttest $0x400, %%ax\n\tjz 1f\n\tfld1\n1:"
            T("fptan", "fptan" PUSHED_IF_C2 "\n\tfstp %%st(0)")
            T("fpatan", "fld1\n\tfpatan")
            T("fyl2x", "fld1\n\tfyl2x")
            T("fyl2xp1", "fld1\n\tfmul %%st(1), %%st(0)\n\tfyl2xp1")
            T("f2xm1", "f2xm1")
            T("fsqrt", "fsqrt")
            T("fprem", "fld1\n\tfxch\n\tfprem\n\tfstp %%st(1)")
            T("fscale", "fld1\n\tfxch\n\tfscale\n\tfstp %%st(1)")
            T("fsincos", "fsincos" PUSHED_IF_C2 "\n\tfaddp")
            T("frndint", "frndint")
        }
    printf("%s\n", bad ? "FAIL" : "ok");
    return bad != 0;
}
