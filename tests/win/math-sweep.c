/* Prints the exact result of the CRT's math functions and of the SSE, SSE4.1 and x87 conversion,
 * rounding and transcendental instructions over a sweep of inputs, one line per case, so that a
 * run under Hadron can be diffed against Windows or against reference values
 * (tests/win/math-sweep-check.c). The CRT functions are loaded with GetProcAddress from
 * ucrtbase.dll and msvcrt.dll, as a runtime that imports them would call them. Build:
 *   x86_64-w64-mingw32-clang -O1 math-sweep.c -o math-sweep64.exe
 *   i686-w64-mingw32-clang -O1 math-sweep.c -o math-sweep32.exe
 * Usage: math-sweep64.exe > out.txt */
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static uint64_t bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static double dbl(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float flt(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static double inputs[4096];
static int ninputs;

static void add(double d) { if (ninputs < 4096) inputs[ninputs++] = d; }

static void make_inputs(void)
{
    static const uint64_t special[] = {
        0x0000000000000000ull, 0x8000000000000000ull, 0x0000000000000001ull, 0x8000000000000001ull,
        0x000fffffffffffffull, 0x0010000000000000ull, 0x7fefffffffffffffull, 0xffefffffffffffffull,
        0x7ff0000000000000ull, 0xfff0000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull,
        0x7ff4000000000000ull, 0x3ff0000000000000ull, 0xbff0000000000000ull, 0x3fefffffffffffffull,
        0xbfefffffffffffffull, 0x3ff0000000000001ull, 0xbff0000000000001ull, 0x3fe0000000000000ull,
        0xbfe0000000000000ull, 0x3fdfffffffffffffull, 0x3fe0000000000001ull,
    };
    static const double vals[] = {
        0.25, 0.75, 1.5, 2.5, 3.5, -0.25, -0.75, -1.5, -2.5, -3.5, 0.49999999999999994, -0.49999999999999994,
        3.141592653589793, -3.141592653589793, 1.5707963267948966, -1.5707963267948966, 6.283185307179586,
        0.7853981633974483, 2.356194490192345, 1e-300, -1e-300, 1e-10, 1e-5, 0.1, 0.9, 0.99, 0.999999,
        -0.9, -0.99, -0.999999, 2147483647.0, 2147483647.5, 2147483648.0, -2147483648.0, -2147483648.5,
        -2147483649.0, 4294967295.0, 4294967296.0, 9.2233720368547748e18, -9.2233720368547758e18,
        9.2233720368547758e18, 1e19, -1e19, 1e20, 1e22, 1e100, 1e300, 4503599627370495.5, 4503599627370496.0,
        9007199254740993.0, 1048576.5, 2048.0, 2047.9999999, 1024.0, 1023.5, 512.25, 4096.0 * 0.999999,
        709.78, 710.0, -745.0, -746.0, 100.0, -100.0, 30.0, 1e6, 1e15, 1e16, 3.0e9, 65535.0, 65536.0,
    };
    for (unsigned i = 0; i < sizeof(special) / 8; i++) add(dbl(special[i]));
    for (unsigned i = 0; i < sizeof(vals) / 8; i++) add(vals[i]);
    /* a dense sweep of [-1, 1] and [-8, 8] */
    for (int i = -200; i <= 200; i++) add(i / 200.0);
    for (int i = -256; i <= 256; i++) add(i / 32.0 + 1.0 / 7.0);
    /* powers of two and their neighbours */
    for (int e = -1074; e <= 1023; e += 37)
    {
        uint64_t p = e >= -1022 ? (uint64_t)(e + 1023) << 52 : 1ull << (e + 1074);
        add(dbl(p)); add(-dbl(p)); add(dbl(p - 1)); add(dbl(p + 1));
    }
    /* a pseudorandom spread over all exponents */
    uint64_t s = 0x9e3779b97f4a7c15ull;
    for (int i = 0; i < 600; i++)
    {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        double d = dbl(s);
        if (d != d) continue;
        add(d);
        add(dbl((s & 0x800fffffffffffffull) | ((uint64_t)(0x3c0 + (s >> 52) % 0x90) << 52)));
    }
}

/* ---- CRT functions ---- */

typedef double (__cdecl *d1)(double);
typedef double (__cdecl *d2)(double, double);
typedef float (__cdecl *f1)(float);
typedef float (__cdecl *f2)(float, float);

static const char *d1names[] = { "sin", "cos", "tan", "asin", "acos", "atan", "sinh", "cosh", "tanh", "exp",
                                 "log", "log10", "sqrt", "floor", "ceil", "fabs", "trunc", "round", "rint",
                                 "nearbyint", "cbrt", "exp2", "log2", "log1p", "expm1", "asinh", "acosh",
                                 "atanh", "_logb", "logb", NULL };
static const char *d2names[] = { "atan2", "pow", "fmod", "_hypot", "hypot", "remainder", "fmin", "fmax", NULL };
static const char *f1names[] = { "sinf", "cosf", "tanf", "asinf", "acosf", "atanf", "expf", "logf", "log10f",
                                 "sqrtf", "floorf", "ceilf", "sinhf", "coshf", "tanhf", NULL };
static const char *f2names[] = { "atan2f", "powf", "fmodf", NULL };

static double pair_y(int i)
{
    static const double ys[] = { 1.0, -1.0, 0.5, 2.0, 0.0, -0.0, 3.0, -2.5, 1e-300, 1e300, 0.3333333333333333 };
    return ys[i % (sizeof(ys) / 8)];
}

static void crt(const char *dll)
{
    HMODULE m = LoadLibraryA(dll);
    if (!m) { printf("# %s missing\n", dll); return; }
    for (int f = 0; d1names[f]; f++)
    {
        d1 fn = (d1)GetProcAddress(m, d1names[f]);
        if (!fn) continue;
        for (int i = 0; i < ninputs; i++)
            printf("%s:%s %016llx = %016llx\n", dll, d1names[f], bits(inputs[i]), bits(fn(inputs[i])));
    }
    for (int f = 0; d2names[f]; f++)
    {
        d2 fn = (d2)GetProcAddress(m, d2names[f]);
        if (!fn) continue;
        for (int i = 0; i < ninputs; i++)
        {
            double x = inputs[i], y = pair_y(i);
            printf("%s:%s %016llx %016llx = %016llx\n", dll, d2names[f], bits(x), bits(y), bits(fn(x, y)));
            printf("%s:%s %016llx %016llx = %016llx\n", dll, d2names[f], bits(y), bits(x), bits(fn(y, x)));
        }
    }
    for (int f = 0; f1names[f]; f++)
    {
        f1 fn = (f1)GetProcAddress(m, f1names[f]);
        if (!fn) continue;
        for (int i = 0; i < ninputs; i++)
        {
            float x = (float)inputs[i];
            printf("%s:%s %08x = %08x\n", dll, f1names[f], fbits(x), fbits(fn(x)));
        }
    }
    for (int f = 0; f2names[f]; f++)
    {
        f2 fn = (f2)GetProcAddress(m, f2names[f]);
        if (!fn) continue;
        for (int i = 0; i < ninputs; i++)
        {
            float x = (float)inputs[i], y = (float)pair_y(i);
            printf("%s:%s %08x %08x = %08x\n", dll, f2names[f], fbits(x), fbits(y), fbits(fn(x, y)));
        }
    }
}

/* ---- SSE ---- */

static void set_rc(unsigned rc)
{
    unsigned m;
    __asm__ volatile("stmxcsr %0" : "=m"(m));
    m = (m & ~0x6000u) | (rc << 13);
    __asm__ volatile("ldmxcsr %0" :: "m"(m));
}

#define ROUNDSD(imm) \
    static double roundsd_##imm(double x) { __asm__ volatile("roundsd $" #imm ", %1, %0" : "=x"(x) : "x"(x)); return x; } \
    static float roundss_##imm(float x) { __asm__ volatile("roundss $" #imm ", %1, %0" : "=x"(x) : "x"(x)); return x; }
ROUNDSD(0) ROUNDSD(1) ROUNDSD(2) ROUNDSD(3) ROUNDSD(4) ROUNDSD(8) ROUNDSD(9) ROUNDSD(10) ROUNDSD(11) ROUNDSD(12)

static void sse(void)
{
    static double (*const rsd[])(double) = { roundsd_0, roundsd_1, roundsd_2, roundsd_3, roundsd_4, roundsd_8,
                                             roundsd_9, roundsd_10, roundsd_11, roundsd_12 };
    static float (*const rss[])(float) = { roundss_0, roundss_1, roundss_2, roundss_3, roundss_4, roundss_8,
                                           roundss_9, roundss_10, roundss_11, roundss_12 };
    static const int imms[] = { 0, 1, 2, 3, 4, 8, 9, 10, 11, 12 };

    for (unsigned rc = 0; rc < 4; rc++)
    {
        set_rc(rc);
        for (int i = 0; i < ninputs; i++)
        {
            double x = inputs[i];
            float xf = (float)x;
            int32_t a, b, c, d;
            __asm__ volatile("cvttsd2si %1, %0" : "=r"(a) : "x"(x));
            __asm__ volatile("cvtsd2si %1, %0" : "=r"(b) : "x"(x));
            __asm__ volatile("cvttss2si %1, %0" : "=r"(c) : "x"(xf));
            __asm__ volatile("cvtss2si %1, %0" : "=r"(d) : "x"(xf));
            printf("sse rc%u cvt32 %016llx = %08x %08x %08x %08x\n", rc, bits(x), a, b, c, d);
#ifdef __x86_64__
            int64_t e, f, g, h;
            __asm__ volatile("cvttsd2si %1, %0" : "=r"(e) : "x"(x));
            __asm__ volatile("cvtsd2si %1, %0" : "=r"(f) : "x"(x));
            __asm__ volatile("cvttss2si %1, %0" : "=r"(g) : "x"(xf));
            __asm__ volatile("cvtss2si %1, %0" : "=r"(h) : "x"(xf));
            printf("sse rc%u cvt64 %016llx = %016llx %016llx %016llx %016llx\n", rc, bits(x), e, f, g, h);
            double i2d; float i2f; int64_t iv = (int64_t)bits(x);
            __asm__ volatile("cvtsi2sdq %1, %0" : "=x"(i2d) : "r"(iv));
            __asm__ volatile("cvtsi2ssq %1, %0" : "=x"(i2f) : "r"(iv));
            printf("sse rc%u cvtsi64 %016llx = %016llx %08x\n", rc, iv, bits(i2d), fbits(i2f));
#endif
            float sf; double sd, sq;
            __asm__ volatile("cvtsd2ss %1, %0" : "=x"(sf) : "x"(x));
            __asm__ volatile("sqrtsd %1, %0" : "=x"(sq) : "x"(x));
            __asm__ volatile("cvtss2sd %1, %0" : "=x"(sd) : "x"(xf));
            printf("sse rc%u misc %016llx = %08x %016llx %016llx\n", rc, bits(x), fbits(sf), bits(sq), bits(sd));
            double y = pair_y(i), p = x, q = x, r = x, t = x, mn = x, mx = x;
            __asm__ volatile("addsd %1, %0" : "+x"(p) : "x"(y));
            __asm__ volatile("mulsd %1, %0" : "+x"(q) : "x"(y));
            __asm__ volatile("divsd %1, %0" : "+x"(r) : "x"(y));
            __asm__ volatile("subsd %1, %0" : "+x"(t) : "x"(y));
            __asm__ volatile("minsd %1, %0" : "+x"(mn) : "x"(y));
            __asm__ volatile("maxsd %1, %0" : "+x"(mx) : "x"(y));
            printf("sse rc%u arith %016llx %016llx = %016llx %016llx %016llx %016llx %016llx %016llx\n", rc,
                   bits(x), bits(y), bits(p), bits(q), bits(r), bits(t), bits(mn), bits(mx));
            for (int k = 0; k < 10; k++)
                printf("sse rc%u round%d %016llx = %016llx %08x\n", rc, imms[k], bits(x), bits(rsd[k](x)),
                       fbits(rss[k](xf)));
        }
    }
    set_rc(0);
}

/* ---- x87 ---- */

static void set_x87(unsigned rc, unsigned pc)
{
    unsigned short cw;
    __asm__ volatile("fnstcw %0" : "=m"(cw));
    cw = (cw & ~0x0f00) | (rc << 10) | (pc << 8);
    __asm__ volatile("fldcw %0" :: "m"(cw));
}

#define X87_1(name, insn) \
    static double name(double x, unsigned short *sw) { \
        double r; \
        __asm__ volatile("fldl %2\n\t" insn "\n\tfnstsw %1\n\tfstpl %0" : "=m"(r), "=m"(*sw) : "m"(x)); \
        return r; }
X87_1(x_fsin, "fsin")
X87_1(x_fcos, "fcos")
X87_1(x_fsqrt, "fsqrt")
X87_1(x_frndint, "frndint")
X87_1(x_f2xm1, "f2xm1")
X87_1(x_fabs, "fabs")
X87_1(x_fchs, "fchs")
X87_1(x_fptan, "fptan\n\tfstp %%st(0)")
X87_1(x_fpatan1, "fld1\n\tfpatan")
X87_1(x_fyl2x1, "fld1\n\tfxch\n\tfyl2x")
X87_1(x_fyl2xp1, "fld1\n\tfxch\n\tfyl2xp1")
X87_1(x_fscale1, "fld1\n\tfadd %%st(0), %%st(0)\n\tfxch\n\tfscale\n\tfstp %%st(1)")
X87_1(x_fprem1pi, "fldpi\n\tfxch\n\tfprem1\n\tfstp %%st(1)")
X87_1(x_fprempi, "fldpi\n\tfxch\n\tfprem\n\tfstp %%st(1)")
X87_1(x_fsincos_s, "fsincos\n\tfstp %%st(0)")
X87_1(x_fsincos_c, "fsincos\n\tfstp %%st(1)")
X87_1(x_fxtract, "fxtract\n\tfstp %%st(1)")

static double x_fpatan2(double y, double x, unsigned short *sw)
{
    double r;
    __asm__ volatile("fldl %2\n\tfldl %3\n\tfpatan\n\tfnstsw %1\n\tfstpl %0" : "=m"(r), "=m"(*sw) : "m"(y), "m"(x));
    return r;
}

static void x87(void)
{
    struct { const char *n; double (*f)(double, unsigned short *); } ops[] = {
        { "fsin", x_fsin }, { "fcos", x_fcos }, { "fsqrt", x_fsqrt }, { "frndint", x_frndint },
        { "f2xm1", x_f2xm1 }, { "fabs", x_fabs }, { "fchs", x_fchs }, { "fptan", x_fptan },
        { "fpatan1", x_fpatan1 }, { "fyl2x1", x_fyl2x1 }, { "fyl2xp1", x_fyl2xp1 }, { "fscale1", x_fscale1 },
        { "fprem1pi", x_fprem1pi }, { "fprempi", x_fprempi }, { "fsincos_s", x_fsincos_s },
        { "fsincos_c", x_fsincos_c }, { "fxtract", x_fxtract },
    };
    for (unsigned pc = 2; pc <= 3; pc++)
        for (unsigned rc = 0; rc < 4; rc++)
        {
            set_x87(rc, pc);
            for (int i = 0; i < ninputs; i++)
            {
                double x = inputs[i];
                unsigned short sw;
                for (unsigned k = 0; k < sizeof(ops) / sizeof(ops[0]); k++)
                {
                    double r = ops[k].f(x, &sw);
                    printf("x87 pc%u rc%u %s %016llx = %016llx c2=%d\n", pc, rc, ops[k].n, bits(x), bits(r),
                           (sw >> 10) & 1);
                }
                double y = pair_y(i);
                printf("x87 pc%u rc%u fpatan %016llx %016llx = %016llx\n", pc, rc, bits(x), bits(y),
                       bits(x_fpatan2(x, y, &sw)));
                printf("x87 pc%u rc%u fpatan %016llx %016llx = %016llx\n", pc, rc, bits(y), bits(x),
                       bits(x_fpatan2(y, x, &sw)));
                int32_t i32; int64_t i64; int16_t i16;
                __asm__ volatile("fldl %3\n\tfistl %0\n\tfistpll %1\n\tfldl %3\n\tfistps %2"
                                 : "=m"(i32), "=m"(i64), "=m"(i16) : "m"(x));
                printf("x87 pc%u rc%u fist %016llx = %08x %016llx %04hx\n", pc, rc, bits(x), i32, i64,
                       (unsigned short)i16);
                __asm__ volatile("fldl %3\n\tfisttpl %0\n\tfldl %3\n\tfisttpll %1\n\tfldl %3\n\tfisttps %2"
                                 : "=m"(i32), "=m"(i64), "=m"(i16) : "m"(x));
                printf("x87 pc%u rc%u fisttp %016llx = %08x %016llx %04hx\n", pc, rc, bits(x), i32, i64,
                       (unsigned short)i16);
                float f;
                __asm__ volatile("fldl %1\n\tfstps %0" : "=m"(f) : "m"(x));
                printf("x87 pc%u rc%u fsts %016llx = %08x\n", pc, rc, bits(x), fbits(f));
            }
        }
    __asm__ volatile("fninit");
}

int main(int argc, char **argv)
{
    int cpuinfo[4];
    __asm__ volatile("cpuid" : "=a"(cpuinfo[0]), "=b"(cpuinfo[1]), "=c"(cpuinfo[2]), "=d"(cpuinfo[3]) : "a"(1), "c"(0));
    printf("# cpuid1 ecx=%08x edx=%08x\n", cpuinfo[2], cpuinfo[3]);
    make_inputs();
    printf("# %d inputs\n", ninputs);
    if (argc < 2 || strchr(argv[1], 'c'))
    {
        crt("ucrtbase.dll");
        crt("msvcrt.dll");
    }
    if (argc < 2 || strchr(argv[1], 's')) sse();
    if (argc < 2 || strchr(argv[1], 'x')) x87();
    fflush(stdout);
    return 0;
}
