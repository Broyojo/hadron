/* x87 arithmetic at the precision a 32-bit Windows program starts with, and at the one it can ask
 * for. Windows (and Wine) start a 32-bit thread with the x87 precision control at 53 bits
 * (control word 0x27f), so x87 sums, products, quotients and square roots round as doubles do.
 * The program prints each case and exits with the number of cases that differ from Windows at
 * the default precision; the 64-bit cases (after _controlfp(_PC_64)) are printed, not counted,
 * since FEX's double-precision x87 mode does not give 64 bits.
 * A program built with MSVC keeps the 0x27f it starts with; mingw-w64's startup code resets the FPU
 * (fninit, 0x37f, 64 bits), so this program sets 53 bits itself before its default cases.
 * Build: i686-w64-mingw32-clang -O0 x87-precision.c -o x87-precision.exe */
#include <float.h>
#include <stdio.h>
#include <string.h>

static unsigned short fcw(void)
{
    unsigned short cw;
    __asm__ volatile ("fnstcw %0" : "=m"(cw));
    return cw;
}

/* a + b - a, all in x87 registers: b at 53 bits of precision, more at 64 */
static double add_sub(double a, double b)
{
    double r;
    __asm__ volatile ("fldl %1\n\tfaddl %2\n\tfsubl %1\n\tfstpl %0" : "=m"(r) : "m"(a), "m"(b));
    return r;
}

static double mul_div(double a, double b, double c)
{
    double r;
    __asm__ volatile ("fldl %1\n\tfmull %2\n\tfdivl %3\n\tfstpl %0" : "=m"(r) : "m"(a), "m"(b), "m"(c));
    return r;
}

static double sqrt_x87(double a)
{
    double r;
    __asm__ volatile ("fldl %1\n\tfsqrt\n\tfstpl %0" : "=m"(r) : "m"(a));
    return r;
}

static float float_ops(float a, float b)
{
    float r;
    __asm__ volatile ("flds %1\n\tfmuls %2\n\tfadds %1\n\tfstps %0" : "=m"(r) : "m"(a), "m"(b));
    return r;
}

static int check(const char *name, double got, double want, int count)
{
    int bad = memcmp(&got, &want, sizeof(got)) != 0;
    printf("%-28s %.17g  %s %.17g\n", name, got, bad ? "!=" : "==", want);
    return count && bad;
}

int main(void)
{
    double tiny = 1.0 / (1ull << 60), third;
    int fails = 0;

    printf("control word at start 0x%04x (an MSVC program: 0x027f; mingw-w64 resets it to 0x037f)\n", fcw());
    _controlfp(_PC_53, _MCW_PC);
    printf("control word 0x%04x after _PC_53\n", fcw());

    /* default, 53 bits: as doubles */
    fails += check("1 + 2^-60 - 1", add_sub(1.0, tiny), 0.0, 1);
    fails += check("0.1 + 0.2 - 0.1", add_sub(0.1, 0.2), (0.1 + 0.2) - 0.1, 1);
    third = 1.0 / 3.0;
    fails += check("1/3 * 3 / 3", mul_div(third, 3.0, 3.0), (third * 3.0) / 3.0, 1);
    fails += check("sqrt 2", sqrt_x87(2.0), 1.4142135623730951, 1);
    /* the float product is exact in a double; the sum rounds to 53 bits, the store to 24 */
    fails += check("float 0.1 * 0.3 + 0.1", float_ops(0.1f, 0.3f),
                   (float)((double)0.1f * (double)0.3f + (double)0.1f), 1);

    /* 64 bits, as a program can ask: printed only */
    _controlfp(_PC_64, _MCW_PC);
    printf("control word 0x%04x after _PC_64\n", fcw());
    check("1 + 2^-60 - 1 at 64 bits", add_sub(1.0, tiny), tiny, 0);
    _controlfp(_PC_53, _MCW_PC);

    printf("%d case(s) differ from Windows at the default precision\n", fails);
    return fails;
}
