/* RtlGenRandom (SystemFunction036) and BCryptGenRandom into a buffer in this image's .data, on a
 * page not yet written (copy-on-write), and into a heap buffer. Count zero bytes in each. */
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>

BOOLEAN WINAPI SystemFunction036(void *buffer, ULONG len);
static char pad1[8192] = {1};
static char data1[4096 * 4] = {1};   /* .data: PAGE_WRITECOPY until written */
static char data2[4096 * 4] = {1};
static char pad2[8192] = {1};

static int zeros(const char *p, int n) { int z = 0, i; for (i = 0; i < n; i++) z += !p[i]; return z; }

int main(void)
{
    MEMORY_BASIC_INFORMATION mbi;
    char *page1 = (char *)(((ULONG_PTR)data1 + 4095) & ~4095), *page2 = (char *)(((ULONG_PTR)data2 + 4095) & ~4095);
    char *heap = HeapAlloc(GetProcessHeap(), 0, 1024);
    VirtualQuery(page1, &mbi, sizeof(mbi));
    printf("page protect before: %#lx\n", mbi.Protect);
    SystemFunction036(page1, 1024);
    BCryptGenRandom(NULL, (UCHAR *)page2, 1024, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    SystemFunction036(heap, 1024);
    VirtualQuery(page1, &mbi, sizeof(mbi));
    printf("RtlGenRandom into .data: %d of 1024 bytes zero\n", zeros(page1, 1024));
    printf("BCryptGenRandom into .data: %d of 1024 bytes zero\n", zeros(page2, 1024));
    printf("RtlGenRandom into heap: %d of 1024 bytes zero\n", zeros(heap, 1024));
    printf("page protect after: %#lx\n", mbi.Protect);
    return pad1[0] + pad2[0] - 2;
}
