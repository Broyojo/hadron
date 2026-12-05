/* Calls whose results the kernel or wineserver write, into untouched pages of this image's .data. */
#include <winsock2.h>
#include <windows.h>
#include <winternl.h>
#include <stdio.h>

static char pad0[8192] = {1};
static char tok[4096 * 2] = {1};
static char img[4096 * 2] = {1};
static char opt[4096 * 2] = {1};
static char pad1[8192] = {1};
static char *page(char *p) { return (char *)(((ULONG_PTR)p + 4095) & ~4095); }

int main(void)
{
    HANDLE t; DWORD len = 0; ULONG rl = 0; NTSTATUS st; WSADATA w; SOCKET s; int ol = sizeof(int), r;
    setvbuf(stdout, NULL, _IONBF, 0);
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t);
    printf("GetTokenInformation(TokenUser): %d len %lu\n", GetTokenInformation(t, TokenUser, page(tok), 512, &len), len);
    st = NtQueryInformationProcess(GetCurrentProcess(), ProcessImageFileName, page(img), 1024, &rl);
    printf("NtQueryInformationProcess(ImageFileName): %#lx len %lu %ls\n", st, rl,
           st ? L"" : ((UNICODE_STRING *)page(img))->Buffer);
    WSAStartup(MAKEWORD(2, 2), &w);
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    r = getsockopt(s, SOL_SOCKET, SO_RCVBUF, page(opt), &ol);
    printf("getsockopt(SO_RCVBUF): %d err %d value %d\n", r, r ? WSAGetLastError() : 0, *(int *)page(opt));
    printf("done\n");
    return pad0[0] + pad1[0] - 2;
}
