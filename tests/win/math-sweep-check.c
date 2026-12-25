/* Checks the output of math-sweep.exe against reference values computed with the host's libm
 * (macOS's, or glibc's) and the instruction semantics of the Intel SDM, for when no Windows
 * machine is at hand to diff against. Prints each case that is off by more than a few units in
 * the last place, or that differs in NaN-ness, sign of zero or integer result. Build and run
 * on the Mac (not a Windows program):
 *   cc -O1 math-sweep-check.c -o math-sweep-check -lm
 *   ./math-sweep-check < out.txt */
#include <math.h>
#include <fenv.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The references below change the rounding mode with fesetround(). Without this, clang (-O1 on
 * the mini) folds nearbyint() and the conversions under round to nearest, and the checker flagged
 * about 50,000 of real Windows' own results, such as floor(-tiny) = -1. */
#pragma STDC FENV_ACCESS ON

static uint64_t bits(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static double dbl(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float flt(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static long bad, checked;

/* distance in ulps between two doubles of the same sign, NaN-aware */
static double ulps(double a, double b)
{
    if (isnan(a) || isnan(b)) return isnan(a) && isnan(b) ? 0 : 1e30;
    if (a == b) return signbit(a) == signbit(b) ? 0 : (a == 0 ? 1e29 : 0);
    if (isinf(a) || isinf(b)) return 1e30;
    int64_t ia = (int64_t)bits(a), ib = (int64_t)bits(b);
    if (ia < 0) ia = INT64_MIN - ia;
    if (ib < 0) ib = INT64_MIN - ib;
    return (double)llabs(ia - ib);
}

static double fulps(float a, float b)
{
    if (isnan(a) || isnan(b)) return isnan(a) && isnan(b) ? 0 : 1e30;
    if (a == b) return signbit(a) == signbit(b) ? 0 : (a == 0 ? 1e29 : 0);
    if (isinf(a) || isinf(b)) return 1e30;
    int32_t ia = (int32_t)fbits(a), ib = (int32_t)fbits(b);
    if (ia < 0) ia = INT32_MIN - ia;
    if (ib < 0) ib = INT32_MIN - ib;
    return (double)llabs((long long)ia - ib);
}

static void report(const char *line, const char *what, double got, double want, double u)
{
    bad++;
    printf("BAD %-6s %.0f ulp: got %.17g want %.17g | %s", what, u, got, want, line);
}

static double d1(const char *n, double x, int *known)
{
    *known = 1;
#define F(name, expr) if (!strcmp(n, name)) return expr;
    F("sin", sin(x)) F("cos", cos(x)) F("tan", tan(x)) F("asin", asin(x)) F("acos", acos(x))
    F("atan", atan(x)) F("sinh", sinh(x)) F("cosh", cosh(x)) F("tanh", tanh(x)) F("exp", exp(x))
    F("log", log(x)) F("log10", log10(x)) F("sqrt", sqrt(x)) F("floor", floor(x)) F("ceil", ceil(x))
    F("fabs", fabs(x)) F("trunc", trunc(x)) F("round", round(x)) F("rint", rint(x)) F("nearbyint", nearbyint(x))
    F("cbrt", cbrt(x)) F("exp2", exp2(x)) F("log2", log2(x)) F("log1p", log1p(x)) F("expm1", expm1(x))
    F("asinh", asinh(x)) F("acosh", acosh(x)) F("atanh", atanh(x)) F("_logb", logb(x)) F("logb", logb(x))
    F("sinf", sinf((float)x)) F("cosf", cosf((float)x)) F("tanf", tanf((float)x)) F("asinf", asinf((float)x))
    F("acosf", acosf((float)x)) F("atanf", atanf((float)x)) F("expf", expf((float)x)) F("logf", logf((float)x))
    F("log10f", log10f((float)x)) F("sqrtf", sqrtf((float)x)) F("floorf", floorf((float)x))
    F("ceilf", ceilf((float)x)) F("sinhf", sinhf((float)x)) F("coshf", coshf((float)x)) F("tanhf", tanhf((float)x))
#undef F
    *known = 0;
    return 0;
}

static double d2(const char *n, double x, double y, int *known)
{
    *known = 1;
    if (!strcmp(n, "atan2")) return atan2(x, y);
    if (!strcmp(n, "pow")) return pow(x, y);
    if (!strcmp(n, "fmod")) return fmod(x, y);
    if (!strcmp(n, "_hypot") || !strcmp(n, "hypot")) return hypot(x, y);
    if (!strcmp(n, "remainder")) return remainder(x, y);
    if (!strcmp(n, "fmin")) return fmin(x, y);
    if (!strcmp(n, "fmax")) return fmax(x, y);
    if (!strcmp(n, "atan2f")) return atan2f((float)x, (float)y);
    if (!strcmp(n, "powf")) return powf((float)x, (float)y);
    if (!strcmp(n, "fmodf")) return fmodf((float)x, (float)y);
    *known = 0;
    return 0;
}

/* exact functions must match exactly; transcendental ones get a tolerance */
static double tolerance(const char *n)
{
    static const char *exact[] = { "sqrt", "floor", "ceil", "fabs", "trunc", "round", "rint", "nearbyint",
                                   "fmod", "remainder", "fmin", "fmax", "_logb", "logb", "sqrtf", "floorf",
                                   "ceilf", "fmodf", NULL };
    for (int i = 0; exact[i]; i++) if (!strcmp(n, exact[i])) return 0;
    return 4;
}

static const int rcmode[4] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };

/* x86 conversion to an integer of `w` bits: out of range or NaN gives the integer indefinite */
static uint64_t cvt(double x, int w, int rc, int trunc)
{
    double r;
    if (trunc) r = __builtin_trunc(x);
    else { fesetround(rcmode[rc]); r = nearbyint(x); fesetround(FE_TONEAREST); }
    double lim = ldexp(1.0, w - 1);
    uint64_t ind = 1ull << (w - 1);
    if (isnan(r) || r >= lim || r < -lim) return ind;
    return (uint64_t)(int64_t)r & (w == 64 ? ~0ull : (1ull << w) - 1);
}

static double round_imm(double x, int imm, int rc)
{
    int mode = (imm & 4) ? rc : (imm & 3);
    fesetround(rcmode[mode]);
    double r = nearbyint(x);
    fesetround(FE_TONEAREST);
    return isnan(x) ? dbl(bits(x) | 0x0008000000000000ull) : r;
}

static float round_immf(float x, int imm, int rc)
{
    int mode = (imm & 4) ? rc : (imm & 3);
    fesetround(rcmode[mode]);
    float r = nearbyintf(x);
    fesetround(FE_TONEAREST);
    return isnan(x) ? flt(fbits(x) | 0x00400000u) : r;
}

/* the test converts its double input to float under the MXCSR rounding mode in effect */
static float to_float(double v, int rc)
{
    fesetround(rcmode[rc]);
    volatile float f = (float)v;
    fesetround(FE_TONEAREST);
    return f;
}

static void check_int(const char *line, const char *what, uint64_t got, uint64_t want)
{
    checked++;
    if (got != want)
    {
        bad++;
        printf("BAD %-6s got %llx want %llx | %s", what, (unsigned long long)got, (unsigned long long)want, line);
    }
}

static void check_d(const char *line, const char *what, double got, double want, double tol)
{
    checked++;
    double u = ulps(got, want);
    if (u > tol) report(line, what, got, want, u);
}

static void check_f(const char *line, const char *what, float got, float want, double tol)
{
    checked++;
    double u = fulps(got, want);
    if (u > tol) report(line, what, got, want, u);
}

/* the x87 instruction's value, computed in double, or NAN when it is not checked here */
static double x87_ref(const char *op, double x, int rc, int *c2, double *tol)
{
    *c2 = 0;
    *tol = 2;
    double big = ldexp(1.0, 63);
    if (!strcmp(op, "fsin") || !strcmp(op, "fcos") || !strcmp(op, "fptan") || !strncmp(op, "fsincos", 7))
    {
        if (isinf(x)) return NAN;   /* invalid operation */
        if (fabs(x) >= big) { *c2 = 1; *tol = 0; return x; }   /* operand out of range: left as it is */
        if (fabs(x) > 1e6) return NAN;   /* argument reduction against the 66-bit pi: not checked */
        if (!strcmp(op, "fsin") || !strcmp(op, "fsincos_s")) return sin(x);
        if (!strcmp(op, "fcos") || !strcmp(op, "fsincos_c")) return cos(x);
        return tan(x);
    }
    if (!strcmp(op, "fsqrt")) { *tol = 0; fesetround(rcmode[rc]); double r = sqrt(x); fesetround(FE_TONEAREST); return r; }
    if (!strcmp(op, "frndint")) { *tol = 0; fesetround(rcmode[rc]); double r = nearbyint(x); fesetround(FE_TONEAREST); return r; }
    if (!strcmp(op, "f2xm1")) return fabs(x) <= 1 ? expm1(x * M_LN2) : NAN;
    if (!strcmp(op, "fabs")) { *tol = 0; return fabs(x); }
    if (!strcmp(op, "fchs")) { *tol = 0; return -x; }
    if (!strcmp(op, "fpatan1")) return atan2(x, 1.0);
    if (!strcmp(op, "fyl2x1")) return x < 0 ? NAN : log2(x);
    if (!strcmp(op, "fyl2xp1")) return fabs(x) < 0.29 ? log1p(x) / M_LN2 : NAN;
    if (!strcmp(op, "fscale1")) { *tol = 0; fesetround(rcmode[rc]); volatile double r = x * 4; fesetround(FE_TONEAREST); return r; }
    if (!strcmp(op, "fxtract")) { *tol = 0; if (x == 0 || isinf(x) || isnan(x)) return NAN; int e; double m = frexp(x, &e); return m * 2; }
    return NAN;   /* fprem, fprem1: not checked */
}

int main(void)
{
    char line[512];
    while (fgets(line, sizeof(line), stdin))
    {
        if (line[0] == '#') continue;
        char a[64], b[64];
        unsigned long long x, y, r, r2, r3, r4, r5, r6;
        unsigned rc, pc;
        int imm, c2;
        if (sscanf(line, "%63[^:]:%63s", a, b) == 2 && strncmp(line, "sse", 3) && strncmp(line, "x87", 3))
        {
            int known, n = sscanf(line, "%*s %llx %llx = %llx", &x, &y, &r);
            int isf = b[strlen(b) - 1] == 'f' && strcmp(b, "_hypot") && strcmp(b, "hypot") && strcmp(b, "fmodf") ? 1 : !strcmp(b, "fmodf");
            if (!strcmp(b, "fmaxf") || !strcmp(b, "fminf")) isf = 1;
            if (n == 3)
            {
                double xv = isf ? flt((uint32_t)x) : dbl(x), yv = isf ? flt((uint32_t)y) : dbl(y);
                double want = d2(b, xv, yv, &known);
                if (!known) continue;
                if (isf) check_f(line, b, flt((uint32_t)r), (float)want, tolerance(b) ? 2 : 0);
                else check_d(line, b, dbl(r), want, tolerance(b));
            }
            else if (sscanf(line, "%*s %llx = %llx", &x, &r) == 2)
            {
                double xv = isf ? flt((uint32_t)x) : dbl(x);
                double want = d1(b, xv, &known);
                if (!known) continue;
                if (isf) check_f(line, b, flt((uint32_t)r), (float)want, tolerance(b) ? 2 : 0);
                else check_d(line, b, dbl(r), want, tolerance(b));
            }
            continue;
        }
        if (sscanf(line, "sse rc%u cvt32 %llx = %llx %llx %llx %llx", &rc, &x, &r, &r2, &r3, &r4) == 6)
        {
            double v = dbl(x); float f = to_float(v, rc);
            check_int(line, "cvttsd2si32", r, cvt(v, 32, rc, 1));
            check_int(line, "cvtsd2si32", r2, cvt(v, 32, rc, 0));
            check_int(line, "cvttss2si32", r3, cvt(f, 32, rc, 1));
            check_int(line, "cvtss2si32", r4, cvt(f, 32, rc, 0));
            continue;
        }
        if (sscanf(line, "sse rc%u cvt64 %llx = %llx %llx %llx %llx", &rc, &x, &r, &r2, &r3, &r4) == 6)
        {
            double v = dbl(x); float f = to_float(v, rc);
            check_int(line, "cvttsd2si64", r, cvt(v, 64, rc, 1));
            check_int(line, "cvtsd2si64", r2, cvt(v, 64, rc, 0));
            check_int(line, "cvttss2si64", r3, cvt(f, 64, rc, 1));
            check_int(line, "cvtss2si64", r4, cvt(f, 64, rc, 0));
            continue;
        }
        if (sscanf(line, "sse rc%u cvtsi64 %llx = %llx %llx", &rc, &x, &r, &r2) == 4)
        {
            fesetround(rcmode[rc]);
            double d = (double)(int64_t)x; float f = (float)(int64_t)x;
            fesetround(FE_TONEAREST);
            check_d(line, "cvtsi2sd", dbl(r), d, 0);
            check_f(line, "cvtsi2ss", flt((uint32_t)r2), f, 0);
            continue;
        }
        if (sscanf(line, "sse rc%u misc %llx = %llx %llx %llx", &rc, &x, &r, &r2, &r3) == 5)
        {
            double v = dbl(x);
            fesetround(rcmode[rc]);
            float f = (float)v; double s = sqrt(v);
            fesetround(FE_TONEAREST);
            float fn = (float)v;
            check_f(line, "cvtsd2ss", flt((uint32_t)r), isnan(v) ? fn : f, 0);
            fn = f;
            check_d(line, "sqrtsd", dbl(r2), s, 0);
            check_d(line, "cvtss2sd", dbl(r3), (double)fn, 0);
            continue;
        }
        if (sscanf(line, "sse rc%u arith %llx %llx = %llx %llx %llx %llx %llx %llx", &rc, &x, &y, &r, &r2, &r3, &r4, &r5, &r6) == 9)
        {
            double v = dbl(x), w = dbl(y);
            fesetround(rcmode[rc]);
            volatile double p = v + w, q = v * w, d = v / w, t = v - w;
            fesetround(FE_TONEAREST);
            check_d(line, "addsd", dbl(r), p, 0);
            check_d(line, "mulsd", dbl(r2), q, 0);
            check_d(line, "divsd", dbl(r3), d, 0);
            check_d(line, "subsd", dbl(r4), t, 0);
            /* minsd/maxsd: the second operand when either is NaN or both are zero */
            double mn = (v < w) ? v : w, mx = (v > w) ? v : w;
            check_int(line, "minsd", r5, bits(mn));
            check_int(line, "maxsd", r6, bits(mx));
            continue;
        }
        if (sscanf(line, "sse rc%u round%d %llx = %llx %llx", &rc, &imm, &x, &r, &r2) == 5)
        {
            double v = dbl(x);
            check_d(line, "roundsd", dbl(r), round_imm(v, imm, rc), 0);
            check_f(line, "roundss", flt((uint32_t)r2), round_immf(to_float(v, rc), imm, rc), 0);
            continue;
        }
        if (strstr(line, " fpatan ") && sscanf(line, "x87 pc%u rc%u fpatan %llx %llx = %llx", &pc, &rc, &x, &y, &r) == 5)
        {
            check_d(line, "fpatan", dbl(r), atan2(dbl(x), dbl(y)), 2);
            continue;
        }
        if (sscanf(line, "x87 pc%u rc%u fist %llx = %llx %llx %llx", &pc, &rc, &x, &r, &r2, &r3) == 6)
        {
            double v = dbl(x);
            check_int(line, "fist32", r, cvt(v, 32, rc, 0));
            check_int(line, "fistp64", r2, cvt(v, 64, rc, 0));
            check_int(line, "fistp16", r3, cvt(v, 16, rc, 0));
            continue;
        }
        if (sscanf(line, "x87 pc%u rc%u fisttp %llx = %llx %llx %llx", &pc, &rc, &x, &r, &r2, &r3) == 6)
        {
            double v = dbl(x);
            check_int(line, "fisttp32", r, cvt(v, 32, rc, 1));
            check_int(line, "fisttp64", r2, cvt(v, 64, rc, 1));
            check_int(line, "fisttp16", r3, cvt(v, 16, rc, 1));
            continue;
        }
        if (sscanf(line, "x87 pc%u rc%u fsts %llx = %llx", &pc, &rc, &x, &r) == 4)
        {
            double v = dbl(x);
            fesetround(rcmode[rc]);
            float f = (float)v;
            fesetround(FE_TONEAREST);
            check_f(line, "fsts", flt((uint32_t)r), isnan(v) ? (float)v : f, 0);
            continue;
        }
        if (sscanf(line, "x87 pc%u rc%u %63s %llx = %llx c2=%d", &pc, &rc, a, &x, &r, &c2) == 6)
        {
            int wc2;
            double tol, want = x87_ref(a, dbl(x), rc, &wc2, &tol);
            if (isnan(want) && !isnan(dbl(x)) && !(isinf(dbl(x)) && (!strcmp(a, "fsin") || !strcmp(a, "fcos") || !strcmp(a, "fptan")))) continue;
            if (!strcmp(a, "fsin") || !strcmp(a, "fcos") || !strcmp(a, "fptan"))
                if (c2 != wc2) { bad++; printf("BAD c2 %d want %d | %s", c2, wc2, line); }
            if (!strcmp(a, "fptan") && wc2) continue;   /* st(0) popped: the operand stays below */
            if (!strncmp(a, "fsincos", 7) && wc2) continue;
            /* at extended precision the result is rounded twice, to 64 bits and then to double */
            check_d(line, a, dbl(r), want, (rc && tol ? tol + 2 : tol) + (pc == 3));
            continue;
        }
    }
    printf("# %ld checked, %ld bad\n", checked, bad);
    return bad != 0;
}
