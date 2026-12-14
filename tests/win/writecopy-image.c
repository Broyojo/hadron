/* writecopy-image.c: in an image's .data, write to some 4 KiB pages and not others, then VirtualProtect each to
   PAGE_READONLY and print the old protection Windows reports (V8 freezes its flags this way and
   requires PAGE_READWRITE for a page it wrote). */
#include <stdio.h>
#include <windows.h>

__attribute__((aligned(4096))) static volatile char data[16 * 4096] = {1};   /* initialised: in .data */

static const char *prot(DWORD p)
{
    switch (p)
    {
    case PAGE_READONLY: return "READONLY";
    case PAGE_READWRITE: return "READWRITE";
    case PAGE_WRITECOPY: return "WRITECOPY";
    case PAGE_EXECUTE_READ: return "EXECUTE_READ";
    default: { static char buf[16]; sprintf(buf, "%#lx", p); return buf; }
    }
}

int main(void)
{
    MEMORY_BASIC_INFORMATION mbi;
    DWORD old;
    int written[] = {0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};

    for (int i = 0; i < 16; i++) if (written[i]) data[i * 4096 + 100] = 2;
    for (int i = 0; i < 16; i++)
    {
        VirtualQuery((void *)&data[i * 4096], &mbi, sizeof(mbi));
        BOOL ok = VirtualProtect((void *)&data[i * 4096], 4096, PAGE_READONLY, &old);
        printf("page %2d %-7s query %-9s VirtualProtect %s old %s\n", i, written[i] ? "written" : "clean",
               prot(mbi.Protect), ok ? "ok" : "FAILED", prot(old));
    }
    return 0;
}
