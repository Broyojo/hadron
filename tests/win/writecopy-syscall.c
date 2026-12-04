/* A system call (VirtualQuery) writing its result into an unwritten copy-on-write page of the image's .data:
   it succeeds and the page is PAGE_READWRITE afterwards, as written pages are on Windows.
   Build: x86_64-w64-mingw32-clang -O1 writecopy-syscall.c -o writecopy-syscall.exe */
#include <stdio.h>
#include <windows.h>
__attribute__((aligned(4096))) static union { MEMORY_BASIC_INFORMATION m; char page[4096]; } u = { .page = { 1 } };   /* in .data, a page of its own */
#define out u.m
__attribute__((aligned(4096))) static char pad[4096] = { 1 };
int main(void)
{
    MEMORY_BASIC_INFORMATION before, after; SIZE_T r;
    VirtualQuery( &out, &before, sizeof(before) );
    r = VirtualQuery( main, &out, sizeof(out) );
    VirtualQuery( &out, &after, sizeof(after) );
    printf( "before %#lx; VirtualQuery into it returned %zu, error %lu, wrote base %p; after %#lx\n",
            before.Protect, r, r ? 0 : GetLastError(), out.BaseAddress, after.Protect );
    return pad[0] - 1;
}
