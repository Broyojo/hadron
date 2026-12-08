// x86-64 MXCSR / SSE / x87 semantics test. Expected values follow the Intel SDM (vol. 1, 4.8.3,
// 10.2.3, 11.5) and are hard-coded; nothing is computed by the host under test.
// Build: x86_64-w64-mingw32-clang -O1 fex-mxcsr.c -o fex-mxcsr.exe
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

static int fails, total;
static void check32(const char* name, uint32_t got, uint32_t exp) {
  total++;
  if (got != exp) fails++;
  printf("%-44s %08x %08x %s\n", name, got, exp, got == exp ? "ok" : "FAIL");
}
static void check64(const char* name, uint64_t got, uint64_t exp) {
  total++;
  if (got != exp) fails++;
  printf("%-44s %016llx %016llx %s\n", name, (unsigned long long)got, (unsigned long long)exp, got == exp ? "ok" : "FAIL");
}

static void setcsr(uint32_t v) { __asm__ volatile("ldmxcsr %0" ::"m"(v)); }
static uint32_t getcsr(void) { uint32_t v; __asm__ volatile("stmxcsr %0" : "=m"(v)); return v; }

typedef struct { uint32_t x[4]; } v4;
#define SSOP(insn)                                                                                    \
  static __attribute__((noinline)) v4 op_##insn(v4 a, v4 b) {                                         \
    v4 r;                                                                                             \
    __asm__ volatile("movdqu %1, %%xmm0\n\tmovdqu %2, %%xmm1\n\t" #insn " %%xmm1, %%xmm0\n\tmovdqu %%xmm0, %0" \
                     : "=m"(r) : "m"(a), "m"(b) : "xmm0", "xmm1");                                     \
    return r;                                                                                         \
  }
SSOP(addss) SSOP(subss) SSOP(mulss) SSOP(divss) SSOP(minss) SSOP(maxss) SSOP(sqrtss)
SSOP(addsd) SSOP(mulsd) SSOP(minsd) SSOP(maxsd) SSOP(minps) SSOP(maxps) SSOP(addps) SSOP(mulps)
SSOP(cvtss2sd) SSOP(cvtsd2ss) SSOP(rcpss) SSOP(rsqrtss)

static v4 s1(uint32_t lo) { v4 v = {{lo, 0x11111111, 0x22222222, 0x33333333}}; return v; }
static v4 sx(uint32_t lo) { v4 v = {{lo, 0xaaaaaaaa, 0xbbbbbbbb, 0xcccccccc}}; return v; }
static v4 d1(uint64_t lo) { v4 v = {{(uint32_t)lo, (uint32_t)(lo >> 32), 0x22222222, 0x33333333}}; return v; }
static v4 dx(uint64_t lo) { v4 v = {{(uint32_t)lo, (uint32_t)(lo >> 32), 0xbbbbbbbb, 0xcccccccc}}; return v; }
static uint64_t lo64(v4 v) { return (uint64_t)v.x[1] << 32 | v.x[0]; }

#define F_ONE 0x3f800000u
#define F_TWO 0x40000000u
#define F_THREE 0x40400000u
#define F_INF 0x7f800000u
#define F_NINF 0xff800000u
#define F_DEFNAN 0xffc00000u
#define D_ONE 0x3ff0000000000000ull
#define D_DEFNAN 0xfff8000000000000ull

static int cvtss2si(uint32_t f) { int r; __asm__ volatile("movd %1, %%xmm0\n\tcvtss2si %%xmm0, %0" : "=r"(r) : "r"(f) : "xmm0"); return r; }
static int cvttss2si(uint32_t f) { int r; __asm__ volatile("movd %1, %%xmm0\n\tcvttss2si %%xmm0, %0" : "=r"(r) : "r"(f) : "xmm0"); return r; }
static v4 cvtsi2ss(v4 a, int i) { v4 r; __asm__ volatile("movdqu %1, %%xmm0\n\tcvtsi2ss %2, %%xmm0\n\tmovdqu %%xmm0, %0" : "=m"(r) : "m"(a), "r"(i) : "xmm0"); return r; }
static uint32_t ucomiss_flags(uint32_t a, uint32_t b) {
  uint64_t fl;
  __asm__ volatile("movd %1, %%xmm0\n\tmovd %2, %%xmm1\n\tucomiss %%xmm1, %%xmm0\n\tpushfq\n\tpopq %0" : "=r"(fl) : "r"(a), "r"(b) : "xmm0", "xmm1", "cc");
  return (uint32_t)(fl & 0x45); // ZF PF CF
}

// x87: 80-bit results as (exponent<<64 | significand) split in two checks.
typedef struct { uint64_t sig; uint16_t exp; } f80;
static f80 x87_div(double a, double b, uint16_t cw) {
  f80 r; uint16_t old;
  __asm__ volatile("fnstcw %3\n\tfldcw %4\n\tfldl %1\n\tfdivl %2\n\tfstpt %0\n\tfldcw %3" : "=m"(r), "+m"(a), "+m"(b), "=m"(old) : "m"(cw));
  return r;
}
static f80 x87_mul(double a, double b) {
  f80 r;
  __asm__ volatile("fldl %1\n\tfmull %2\n\tfstpt %0" : "=m"(r) : "m"(a), "m"(b));
  return r;
}
static f80 x87_load_double(uint64_t bits) {
  f80 r; double d; memcpy(&d, &bits, 8);
  __asm__ volatile("fldl %1\n\tfstpt %0" : "=m"(r) : "m"(d));
  return r;
}
static f80 x87_load_float(uint32_t bits) {
  f80 r; float f; memcpy(&f, &bits, 4);
  __asm__ volatile("flds %1\n\tfstpt %0" : "=m"(r) : "m"(f));
  return r;
}

typedef double (__cdecl *sqrt_fn)(double);

static void run(const char* tag) {
  char n[64];
#define N(s) (snprintf(n, sizeof n, "%s %s", tag, s), n)
  // Rounding modes (DAZ/FTZ off).
  const uint32_t rc[4] = {0x1f80, 0x3f80, 0x5f80, 0x7f80}; // RN RD RU RZ
  const uint32_t third[4] = {0x3eaaaaab, 0x3eaaaaaa, 0x3eaaaaab, 0x3eaaaaaa};
  const uint32_t mthird[4] = {0xbeaaaaab, 0xbeaaaaab, 0xbeaaaaaa, 0xbeaaaaaa};
  const int r25[4] = {2, 2, 3, 2}, rm25[4] = {-2, -3, -2, -2}, r35[4] = {4, 3, 4, 3};
  const char* rcn[4] = {"RN", "RD", "RU", "RZ"};
  for (int i = 0; i < 4; i++) {
    char b[40];
    setcsr(rc[i]);
    snprintf(b, sizeof b, "divss 1/3 %s", rcn[i]); check32(N(b), op_divss(s1(F_ONE), s1(F_THREE)).x[0], third[i]);
    snprintf(b, sizeof b, "divss -1/3 %s", rcn[i]); check32(N(b), op_divss(s1(0xbf800000), s1(F_THREE)).x[0], mthird[i]);
    snprintf(b, sizeof b, "cvtss2si 2.5 %s", rcn[i]); check32(N(b), cvtss2si(0x40200000), r25[i]);
    snprintf(b, sizeof b, "cvtss2si -2.5 %s", rcn[i]); check32(N(b), cvtss2si(0xc0200000), rm25[i]);
    snprintf(b, sizeof b, "cvtss2si 3.5 %s", rcn[i]); check32(N(b), cvtss2si(0x40600000), r35[i]);
    snprintf(b, sizeof b, "cvttss2si -2.5 %s", rcn[i]); check32(N(b), cvttss2si(0xc0200000), -2);
    snprintf(b, sizeof b, "stmxcsr %s", rcn[i]); check32(N(b), getcsr() & 0xffc0, rc[i]);
  }
  setcsr(0x1f80);

  // Denormals: DAZ flushes denormal inputs; FTZ flushes tiny results (tininess after rounding).
  // 2^-127 (0x00400000) * 2^30 = 2^-97 (0x0f000000).
  setcsr(0x1f80);
  check32(N("mulss den*2^30 none"), op_mulss(s1(0x00400000), s1(0x4e800000)).x[0], 0x0f000000);
  check32(N("addss den+0 none"), op_addss(s1(0x00000001), s1(0)).x[0], 0x00000001);
  check32(N("mulss 2^-100*2^-30 none"), op_mulss(s1(0x0d800000), s1(0x30800000)).x[0], 0x00080000);
  setcsr(0x1f80 | 0x40); // DAZ
  check32(N("mulss den*2^30 DAZ"), op_mulss(s1(0x00400000), s1(0x4e800000)).x[0], 0);
  check32(N("addss den+0 DAZ"), op_addss(s1(0x00000001), s1(0)).x[0], 0);
  check32(N("addss -den+0 DAZ"), op_addss(s1(0x80000001), s1(0)).x[0], 0);
  check32(N("mulss 2^-100*2^-30 DAZ"), op_mulss(s1(0x0d800000), s1(0x30800000)).x[0], 0x00080000);
  check64(N("mulsd den*2^60 DAZ"), lo64(op_mulsd(d1(0x0000000000000001ull), d1(0x43b0000000000000ull))), 0);
  check32(N("cvtss2sd den DAZ"), (uint32_t)(lo64(op_cvtss2sd(dx(0), s1(0x00400000))) >> 32), 0);
  setcsr(0x1f80 | 0x8000); // FTZ
  check32(N("mulss den*2^30 FTZ"), op_mulss(s1(0x00400000), s1(0x4e800000)).x[0], 0x0f000000);
  check32(N("mulss 2^-100*2^-30 FTZ"), op_mulss(s1(0x0d800000), s1(0x30800000)).x[0], 0);
  check32(N("mulss -2^-100*2^-30 FTZ"), op_mulss(s1(0x8d800000), s1(0x30800000)).x[0], 0x80000000);
  // (1+2^-23) * (2^-126 * (2 - 2^-22)) / 2 ... exact product (1 - 2^-46) * 2^-126 rounds to 2^-126:
  // tiny before rounding, not after, so x86 FTZ does not flush it.
  // (2^-1 (1 + 2^-23)) * (2^-126 (2 - 2^-22)) = 2^-126 (1 - 2^-46): tiny before rounding, rounds to
  // 2^-126, so x86 (tininess after rounding) does not flush it. Both inputs are normal.
  check32(N("mulss rounds-up-to-normal FTZ"), op_mulss(s1(0x3f000001), s1(0x00fffffe)).x[0], 0x00800000);
  setcsr(0x1f80 | 0x8040); // FTZ+DAZ
  check32(N("mulss den*2^30 FTZ+DAZ"), op_mulss(s1(0x00400000), s1(0x4e800000)).x[0], 0);
  check32(N("mulss 2^-100*2^-30 FTZ+DAZ"), op_mulss(s1(0x0d800000), s1(0x30800000)).x[0], 0);
  setcsr(0x1f80);

  // NaN propagation (SDM table 4-7): first source wins, SNaN quieted; invalid -> default NaN (negative).
  check32(N("addss QNaN,SNaN"), op_addss(s1(0x7fc00001), s1(0x7f800002)).x[0], 0x7fc00001);
  check32(N("addss SNaN,QNaN"), op_addss(s1(0x7f800003), s1(0x7fc00004)).x[0], 0x7fc00003);
  check32(N("mulss 1,SNaN"), op_mulss(s1(F_ONE), s1(0x7f800005)).x[0], 0x7fc00005);
  check32(N("subss -QNaN,1"), op_subss(s1(0xffc00006), s1(F_ONE)).x[0], 0xffc00006);
  check32(N("addss SNaN,SNaN"), op_addss(s1(0xff800007), s1(0x7f800008)).x[0], 0xffc00007);
  check32(N("mulss 0*inf"), op_mulss(s1(0), s1(F_INF)).x[0], F_DEFNAN);
  check32(N("subss inf-inf"), op_subss(s1(F_INF), s1(F_INF)).x[0], F_DEFNAN);
  check32(N("divss 0/0"), op_divss(s1(0), s1(0)).x[0], F_DEFNAN);
  check32(N("sqrtss -1"), op_sqrtss(sx(0x12345678), s1(0xbf800000)).x[0], F_DEFNAN);
  check64(N("mulsd 0*inf"), lo64(op_mulsd(d1(0), d1(0x7ff0000000000000ull))), D_DEFNAN);
  check64(N("addsd QNaN,SNaN"), lo64(op_addsd(d1(0x7ff8000000000001ull), d1(0x7ff0000000000002ull))), 0x7ff8000000000001ull);
  check64(N("cvtss2sd SNaN"), lo64(op_cvtss2sd(dx(0), s1(0x7f800001))), 0x7ff8000020000000ull);
  check32(N("cvtsd2ss SNaN"), op_cvtsd2ss(sx(0), d1(0x7ff0000020000000ull)).x[0], 0x7fc00001);
  {
    v4 a = {{F_ONE, 0x7fc00011, 0, F_INF}}, b = {{0x7f800012, 0x7f800013, F_INF, F_NINF}};
    v4 r = op_addps(a, b);
    check32(N("addps 1+SNaN"), r.x[0], 0x7fc00012);
    check32(N("addps QNaN+SNaN"), r.x[1], 0x7fc00011);
    check32(N("addps 0+inf"), r.x[2], F_INF);
    check32(N("addps inf+-inf"), r.x[3], F_DEFNAN);
  }

  // MIN/MAX: second operand if either is NaN or both are zero.
  check32(N("minss QNaN,1"), op_minss(s1(0x7fc00001), s1(F_ONE)).x[0], F_ONE);
  check32(N("minss 1,QNaN"), op_minss(s1(F_ONE), s1(0x7fc00002)).x[0], 0x7fc00002);
  check32(N("minss 1,SNaN"), op_minss(s1(F_ONE), s1(0x7f800003)).x[0], 0x7f800003);
  check32(N("minss +0,-0"), op_minss(s1(0), s1(0x80000000)).x[0], 0x80000000);
  check32(N("minss -0,+0"), op_minss(s1(0x80000000), s1(0)).x[0], 0);
  check32(N("maxss +0,-0"), op_maxss(s1(0), s1(0x80000000)).x[0], 0x80000000);
  check32(N("maxss QNaN,1"), op_maxss(s1(0x7fc00001), s1(F_ONE)).x[0], F_ONE);
  check32(N("maxss 1,2"), op_maxss(s1(F_ONE), s1(F_TWO)).x[0], F_TWO);
  check64(N("minsd 1,QNaN"), lo64(op_minsd(d1(D_ONE), d1(0x7ff8000000000005ull))), 0x7ff8000000000005ull);
  check64(N("maxsd QNaN,1"), lo64(op_maxsd(d1(0x7ff8000000000005ull), d1(D_ONE))), D_ONE);
  {
    v4 a = {{0x7fc00001, F_ONE, 0, 0x80000000}}, b = {{F_ONE, 0x7fc00002, 0x80000000, 0}};
    v4 r = op_minps(a, b);
    check32(N("minps QNaN,1"), r.x[0], F_ONE);
    check32(N("minps 1,QNaN"), r.x[1], 0x7fc00002);
    check32(N("minps +0,-0"), r.x[2], 0x80000000);
    check32(N("minps -0,+0"), r.x[3], 0);
    r = op_maxps(a, b);
    check32(N("maxps QNaN,1"), r.x[0], F_ONE);
    check32(N("maxps 1,QNaN"), r.x[1], 0x7fc00002);
    check32(N("maxps +0,-0"), r.x[2], 0x80000000);
  }

  // Scalar ops keep the destination's upper bits.
  {
    v4 r = op_addss(s1(F_ONE), sx(F_TWO));
    check32(N("addss upper1"), r.x[1], 0x11111111); check32(N("addss upper3"), r.x[3], 0x33333333);
    r = op_sqrtss(s1(F_ONE), sx(0x40800000));
    check32(N("sqrtss lo"), r.x[0], F_TWO); check32(N("sqrtss upper2"), r.x[2], 0x22222222);
    r = op_minss(s1(F_ONE), sx(F_TWO)); check32(N("minss upper1"), r.x[1], 0x11111111);
    r = op_cvtsd2ss(s1(F_ONE), dx(D_ONE)); check32(N("cvtsd2ss lo"), r.x[0], F_ONE); check32(N("cvtsd2ss upper1"), r.x[1], 0x11111111);
    r = op_cvtss2sd(s1(F_ONE), sx(F_ONE)); check64(N("cvtss2sd lo"), lo64(r), D_ONE); check32(N("cvtss2sd upper2"), r.x[2], 0x22222222);
    r = cvtsi2ss(s1(0), 3); check32(N("cvtsi2ss lo"), r.x[0], F_THREE); check32(N("cvtsi2ss upper1"), r.x[1], 0x11111111);
    r = op_rcpss(s1(0), sx(F_ONE)); check32(N("rcpss upper1"), r.x[1], 0x11111111);
    r = op_rsqrtss(s1(0), sx(F_ONE)); check32(N("rsqrtss upper3"), r.x[3], 0x33333333);
    r = op_addsd(d1(D_ONE), dx(D_ONE)); check64(N("addsd lo"), lo64(r), 0x4000000000000000ull); check32(N("addsd upper2"), r.x[2], 0x22222222);
  }

  // Compare flags: unordered sets ZF, PF, CF.
  check32(N("ucomiss NaN"), ucomiss_flags(0x7fc00000, F_ONE), 0x45);
  check32(N("ucomiss 1<2"), ucomiss_flags(F_ONE, F_TWO), 0x01);
  check32(N("ucomiss 2=2"), ucomiss_flags(F_TWO, F_TWO), 0x40);
  setcsr(0x1f80 | 0x40);
  check32(N("ucomiss den=0 DAZ"), ucomiss_flags(0x00000001, 0), 0x40);
  setcsr(0x1f80);
  check32(N("ucomiss den>0"), ucomiss_flags(0x00000001, 0), 0x00);

  // x87 ignores MXCSR.
  {
    f80 r = x87_div(1.0, 3.0, 0x037f);
    check64(N("x87 1/3 RN sig"), r.sig, 0xaaaaaaaaaaaaaaabull); check32(N("x87 1/3 exp"), r.exp, 0x3ffd);
    r = x87_div(1.0, 3.0, 0x077f);
    check64(N("x87 1/3 RD sig"), r.sig, 0xaaaaaaaaaaaaaaaaull);
    r = x87_div(1.0, 3.0, 0x027f); // 53-bit precision
    check64(N("x87 1/3 PC53 sig"), r.sig, 0xaaaaaaaaaaaaa800ull);
    setcsr(0x1f80 | 0x8040);
    r = x87_load_double(1); // smallest double denormal: 2^-1074
    check64(N("x87 fld den64 under DAZ sig"), r.sig, 0x8000000000000000ull); check32(N("x87 fld den64 under DAZ exp"), r.exp, 0x3bcd);
    r = x87_load_float(1); // 2^-149
    check64(N("x87 fld den32 under DAZ sig"), r.sig, 0x8000000000000000ull); check32(N("x87 fld den32 under DAZ exp"), r.exp, 0x3f6a);
    double tiny = 0x1p-1000, s = 0x1p-70;
    r = x87_mul(tiny, s);
    check64(N("x87 mul tiny under FTZ sig"), r.sig, 0x8000000000000000ull); check32(N("x87 mul tiny under FTZ exp"), r.exp, 0x3fff - 1070);
    setcsr(0x1f80);
  }
#undef N
}

static volatile LONG sinkv;
int main(void) {
  HMODULE msvcrt = LoadLibraryA("msvcrt.dll");
  sqrt_fn nsqrt = (sqrt_fn)GetProcAddress(msvcrt, "sqrt");

  run("plain");

  // After calls into native (ARM64EC) code, the first SSE op must still follow MXCSR.
  setcsr(0x1f80 | 0x40);
  GetCurrentThreadId();
  check32("after-native addss den+0 DAZ", op_addss(s1(0x00000001), s1(0)).x[0], 0);
  setcsr(0x1f80);
  GetCurrentThreadId();
  check32("after-native addss den+0", op_addss(s1(0x00000001), s1(0)).x[0], 1);
  GetLastError();
  check32("after-native addss QNaN,SNaN", op_addss(s1(0x7fc00001), s1(0x7f800002)).x[0], 0x7fc00001);
  GetLastError();
  check32("after-native minss QNaN,1", op_minss(s1(0x7fc00001), s1(F_ONE)).x[0], F_ONE);
  GetLastError();
  check32("after-native addss upper1", op_addss(s1(F_ONE), sx(F_TWO)).x[1], 0x11111111);
  GetLastError();
  check32("after-native mulss 0*inf", op_mulss(s1(0), s1(F_INF)).x[0], F_DEFNAN);
  setcsr(0x3f80);
  GetLastError();
  check32("after-native divss 1/3 RD", op_divss(s1(F_ONE), s1(F_THREE)).x[0], 0x3eaaaaaa);
  check32("after-native stmxcsr RD", getcsr() & 0xffc0, 0x3f80);
  setcsr(0x1f80);

  // Interleave: SSE op, native call, SSE op, many times (exercises both transitions).
  {
    int bad = 0;
    for (int i = 0; i < 100000; i++) {
      uint32_t a = op_addss(s1(0x7fc00001), s1(0x7f800002)).x[0];
      sinkv += GetLastError();
      uint32_t b = op_minss(s1(0x7fc00001), s1(F_ONE)).x[0];
      sinkv += (LONG)GetCurrentThreadId();
      if (a != 0x7fc00001 || b != F_ONE) bad++;
    }
    check32("interleaved SSE/native 100k mismatches", bad, 0);
  }

  // What native ARM64EC code sees: msvcrt sqrt(-1) computes 0/0 natively. With FPCR.AH clear
  // (standard Arm behaviour) the default NaN is positive; record it either way.
  if (nsqrt) {
    double r = 0;
    __asm__ volatile("" ::: "memory");
    op_mulss(s1(0), s1(F_INF)); // leave the translated side in its mode right before the call
    r = nsqrt(-1.0);
    uint64_t bits; memcpy(&bits, &r, 8);
    printf("%-44s %016llx (info: native default NaN; Arm standard 7ff8..., x86 fff8...)\n", "native msvcrt sqrt(-1)", (unsigned long long)bits);
    r = nsqrt(2.0); memcpy(&bits, &r, 8);
    check64("native msvcrt sqrt(2)", bits, 0x3ff6a09e667f3bcdull);
  }

  // Run everything again after native calls in between.
  GetLastError();
  run("again");

  printf("RESULT %d/%d failed\n", fails, total);
  return 0;
}
