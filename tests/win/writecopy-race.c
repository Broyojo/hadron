/* Many threads make their first write to the same copy-on-write pages of this image's .data at
 * once. Windows never raises an exception for that; count any access violation that reaches us. */
#include <windows.h>
#include <stdio.h>

#define PAGES 2048
static volatile char data[PAGES * 4096] = {1};   /* initialised: .data, PAGE_WRITECOPY */
static volatile LONG av, go, done;
#define THREADS 8

static LONG CALLBACK veh(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
    {
        InterlockedIncrement(&av);
        return EXCEPTION_CONTINUE_EXECUTION;   /* the page is writable by now: retry */
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI writer(void *arg)
{
    int i, id = (int)(INT_PTR)arg;
    while (!go) YieldProcessor();
    for (i = 0; i < PAGES; i++) data[i * 4096 + id * 8] = (char)id;
    InterlockedIncrement(&done);
    return 0;
}

int main(void)
{
    HANDLE t[THREADS]; MEMORY_BASIC_INFORMATION mbi; int i;
    AddVectoredExceptionHandler(1, veh);
    VirtualQuery((void *)data, &mbi, sizeof(mbi));
    printf("before: protect %#lx\n", mbi.Protect);
    for (i = 0; i < THREADS; i++) t[i] = CreateThread(NULL, 0, writer, (void *)(INT_PTR)i, 0, NULL);
    Sleep(50); go = 1;
    WaitForMultipleObjects(THREADS, t, TRUE, INFINITE);
    VirtualQuery((void *)(data + 4096 * 5), &mbi, sizeof(mbi));
    printf("after: protect %#lx, access violations %ld (Windows: 0)\n", mbi.Protect, av);
    return av != 0;
}
