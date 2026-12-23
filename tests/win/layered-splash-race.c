/* A splash thread fades a layered window while the main thread creates top-level windows, as
 * Unreal Engine games do at start (Brick Rigs). Each thread counts its steps; when either stops
 * for ten seconds the program prints HANG and exits with status 1. After the time limit
 * (argument 1, seconds, default 30) it prints PASS and exits with status 0.
 *
 * winemac.drv deadlocked here: win32u flushed the splash window's surface with its user lock
 * held and the flush took the driver's win_data lock, while the main thread's window creation
 * held the win_data lock and asked win32u for the window's style (docs/findings.md).
 *
 * Build: x86_64-w64-mingw32-clang -O2 -o layered-splash-race.exe layered-splash-race.c -lgdi32 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static volatile LONG splash_steps, main_steps;
static DWORD limit_ms = 30000;

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rect;
        GetClientRect(hwnd, &rect);
        FillRect(dc, &rect, (HBRUSH)GetStockObject((GetTickCount() / 16) & 1 ? WHITE_BRUSH : GRAY_BRUSH));
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

static void fail(const char *what)
{
    printf("FAIL %s error=%lu\n", what, GetLastError());
    fflush(stdout);
    ExitProcess(2);
}

static DWORD WINAPI splash_thread(void *arg)
{
    HWND splash = CreateWindowExA(WS_EX_LAYERED | WS_EX_TOOLWINDOW, "race", "splash", WS_POPUP | WS_VISIBLE,
                                  200, 200, 400, 200, NULL, NULL, NULL, NULL);
    BYTE alpha = 0;

    if (!splash) fail("CreateWindowEx splash");
    SetWindowRgn(splash, CreateRoundRectRgn(0, 0, 400, 200, 24, 24), TRUE);
    for (;;)
    {
        SetLayeredWindowAttributes(splash, 0, alpha += 7, LWA_ALPHA);
        InvalidateRect(splash, NULL, FALSE);
        UpdateWindow(splash);
        pump();
        InterlockedIncrement(&splash_steps);
    }
    return 0;
}

static DWORD WINAPI watch_thread(void *arg)
{
    DWORD start = GetTickCount(), last_change = start, now;
    LONG seen_splash = -1, seen_main = -1;

    for (;;)
    {
        Sleep(250);
        now = GetTickCount();
        if (splash_steps != seen_splash && main_steps != seen_main)
        {
            seen_splash = splash_steps;
            seen_main = main_steps;
            last_change = now;
        }
        else if (now - last_change > 10000)
        {
            printf("HANG splash_steps=%ld main_steps=%ld, no progress since %lu ms\n",
                   splash_steps, main_steps, last_change - start);
            fflush(stdout);
            ExitProcess(1);
        }
        if (now - start > limit_ms)
        {
            printf("PASS splash_steps=%ld main_steps=%ld in %lu ms\n", splash_steps, main_steps, now - start);
            fflush(stdout);
            ExitProcess(0);
        }
    }
}

int main(int argc, char **argv)
{
    WNDCLASSA wc = {0};

    if (argc > 1) limit_ms = atoi(argv[1]) * 1000;
    wc.lpfnWndProc = proc;
    wc.lpszClassName = "race";
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    if (!RegisterClassA(&wc)) fail("RegisterClass");
    if (!CreateThread(NULL, 0, splash_thread, NULL, 0, NULL)) fail("CreateThread splash");
    if (!CreateThread(NULL, 0, watch_thread, NULL, 0, NULL)) fail("CreateThread watch");

    for (;;)
    {
        HWND window = CreateWindowExA(0, "race", "main", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                      100, 100, 640, 400, NULL, NULL, NULL, NULL);
        if (!window) fail("CreateWindowEx main");
        SetWindowLongA(window, GWL_STYLE, GetWindowLongA(window, GWL_STYLE) & ~WS_THICKFRAME);
        SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        pump();
        DestroyWindow(window);
        InterlockedIncrement(&main_steps);
    }
}
