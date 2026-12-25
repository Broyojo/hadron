// Exercise many SSE/AVX code paths (compiler-generated) and print a checksum of the bit patterns,
// so two FEX builds can be compared: the checksums must be identical.
// Build: x86_64-w64-mingw32-clang -O2 fex-fpmix.c -o fex-fpmix.exe, again with -msse4.2 and with
// -mavx2 -mfma, and run each under both builds.
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#define N 4096
static float fa[N], fb[N], fc[N];
static double da[N], db[N], dc[N];
static int32_t ia[N];
static int64_t la[N];
static uint64_t h = 1469598103934665603ull;
static void mix(const void* p, size_t n) {
  const unsigned char* c = p;
  for (size_t i = 0; i < n; i++) { h ^= c[i]; h *= 1099511628211ull; }
}

__attribute__((noinline)) static void kernels(int round) {
  for (int i = 0; i < N; i++) {
    fc[i] = fa[i] * fb[i] + fc[i] * 0.5f;
    dc[i] = da[i] / (db[i] + 1e-300) - dc[i];
  }
  for (int i = 0; i < N; i++) {
    fc[i] = fa[i] < fb[i] ? fa[i] : fb[i];
    dc[i] = fmax(da[i], db[i]) + fmin(da[i], dc[i]);
  }
  for (int i = 0; i < N; i++) {
    ia[i] = (int32_t)fa[i] + (int32_t)lrintf(fb[i]);
    la[i] = (int64_t)da[i] ^ llrint(db[i]);
    fc[i] += (float)ia[i] + (float)da[i];
    dc[i] += (double)la[i] * 1e-18 + (double)fc[i];
  }
  for (int i = 0; i < N; i++) {
    fc[i] = sqrtf(fabsf(fc[i])) - floorf(fa[i]) + ceilf(fb[i]) + truncf(fc[i]) + roundf(fa[i]);
    dc[i] = sqrt(fabs(dc[i])) + nearbyint(da[i]) + copysign(db[i], da[i]);
  }
  float s = 0; double d = 0;
  for (int i = 0; i < N; i++) { s += fc[i]; d += dc[i] * dc[i]; }
  mix(&s, 4); mix(&d, 8);
  mix(fc, sizeof fc); mix(dc, sizeof dc); mix(ia, sizeof ia); mix(la, sizeof la);
  (void)round;
}

int main(int argc, char** argv) {
  uint32_t seed = 12345;
  for (int i = 0; i < N; i++) {
    seed = seed * 1664525u + 1013904223u;
    uint32_t bits = seed;
    // Mix in specials: NaNs, infinities, denormals, zeros.
    switch (i % 16) {
    case 0: bits = 0x7fc00000 | (seed & 0xfff); break;
    case 1: bits = 0x7f800001 | (seed & 0xfff); break;
    case 2: bits = seed & 0x007fffff; break;
    case 3: bits = 0x80000000; break;
    case 4: bits = 0x7f800000; break;
    default: bits = (seed & 0x80ffffff) | 0x3e000000; break;
    }
    memcpy(&fa[i], &bits, 4);
    fb[i] = (float)(int32_t)(seed >> 8) / 1000.0f;
    uint64_t d64 = (uint64_t)seed << 32 | (seed * 2654435761u);
    if (i % 16 == 5) d64 = 0x000fffffffffffffull & d64;
    else if (i % 16 == 6) d64 = 0x7ff4000000000000ull | (d64 & 0xffff);
    else d64 = (d64 & 0x800fffffffffffffull) | 0x3fe0000000000000ull;
    memcpy(&da[i], &d64, 8);
    db[i] = fb[i] * 3.0;
  }
  const uint32_t csrs[] = {0x1f80, 0x9fc0, 0x1fc0, 0x9f80, 0x3f80, 0x5f80, 0x7f80};
  for (unsigned m = 0; m < sizeof csrs / sizeof csrs[0]; m++) {
    __asm__ volatile("ldmxcsr %0" ::"m"(csrs[m]));
    for (int r = 0; r < 20; r++) {
      kernels(r);
      if (r & 1) GetLastError(); // native call between kernels
    }
    uint32_t csr = 0x1f80;
    __asm__ volatile("ldmxcsr %0" ::"m"(csr));
    printf("mxcsr %04x hash %016llx\n", csrs[m], (unsigned long long)h);
  }
  return 0;
}
