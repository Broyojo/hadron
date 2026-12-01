/* A window whose client area covers the screen, as a game in a window at the display's resolution
 * has (Portal 2 with fullscreen 0 at 3024x1964, issue #221): minimize it, restore it, and check
 * that it comes back with the same window and client rectangles, as on Windows. Runs it for a
 * captioned window (WS_OVERLAPPEDWINDOW, the caption above the screen's top) and a borderless one
 * (WS_POPUP), each minimized and restored with ShowWindow and with WM_SYSCOMMAND.
 * Build: x86_64-w64-mingw32-clang -O2 restore-cover.c -o restore-cover.exe -luser32
 * Usage: restore-cover.exe     Exit 0 when every case comes back as it was.
 *        restore-cover.exe watch [seconds] [popup]: show one such window and print its rectangles
 *        whenever they change, to minimize and restore it from macOS (Cmd-M, the Dock).
 * The ShowWindow and WM_SYSCOMMAND cases pass with or without Wine 0051: Wine restores those
 * windows itself. The bug of #221 is in the restore AppKit starts, from the Dock: minimize the
 * window through Accessibility (System Events, AXMinimized of the process's window) and send its
 * application a reopen event (tell application id "<its bundle id>" to reopen), as findings #82
 * did with Portal 2. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    while ((LONG)(end - GetTickCount()) > 0)
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        Sleep(10);
    }
}

static void rects(HWND hwnd, RECT *window, RECT *client)
{
    POINT origin = {0, 0};
    GetWindowRect(hwnd, window);
    GetClientRect(hwnd, client);
    ClientToScreen(hwnd, &origin);
    OffsetRect(client, origin.x, origin.y);
}

static int run(const char *name, DWORD style, BOOL syscommand)
{
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    RECT r = {0, 0, w, h}, win0, cl0, win1, cl1;
    HWND hwnd;
    int ok;

    AdjustWindowRect(&r, style, FALSE);
    hwnd = CreateWindowA("restore-cover", name, style, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         NULL, NULL, GetModuleHandleA(NULL), NULL);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    pump(1500);
    rects(hwnd, &win0, &cl0);

    if (syscommand) SendMessageA(hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    else ShowWindow(hwnd, SW_MINIMIZE);
    pump(1500);
    printf("%-28s minimized: iconic=%d\n", name, IsIconic(hwnd));
    if (syscommand) SendMessageA(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
    else ShowWindow(hwnd, SW_RESTORE);
    pump(1500);
    rects(hwnd, &win1, &cl1);

    ok = !IsIconic(hwnd) && EqualRect(&win0, &win1) && EqualRect(&cl0, &cl1);
    printf("%-28s before: window %ld,%ld-%ld,%ld client %ld,%ld-%ld,%ld\n", name,
           win0.left, win0.top, win0.right, win0.bottom, cl0.left, cl0.top, cl0.right, cl0.bottom);
    printf("%-28s after:  window %ld,%ld-%ld,%ld client %ld,%ld-%ld,%ld  %s\n", name,
           win1.left, win1.top, win1.right, win1.bottom, cl1.left, cl1.top, cl1.right, cl1.bottom,
           ok ? "PASS" : "FAIL");
    DestroyWindow(hwnd);
    pump(300);
    return ok;
}

static int watch(DWORD seconds, DWORD style)
{
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    RECT r = {0, 0, w, h}, win, cl, lwin = {0}, lcl = {0};
    DWORD start = GetTickCount();
    BOOL iconic, liconic = 2;
    HWND hwnd;

    AdjustWindowRect(&r, style, FALSE);
    hwnd = CreateWindowA("restore-cover", "restore-cover watch", style, r.left, r.top, r.right - r.left,
                         r.bottom - r.top, NULL, NULL, GetModuleHandleA(NULL), NULL);
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    while (GetTickCount() - start < seconds * 1000)
    {
        pump(100);
        rects(hwnd, &win, &cl);
        iconic = IsIconic(hwnd);
        if (iconic != liconic || !EqualRect(&win, &lwin) || !EqualRect(&cl, &lcl))
        {
            printf("%6lu ms iconic=%d window %ld,%ld-%ld,%ld client %ld,%ld-%ld,%ld\n", GetTickCount() - start,
                   iconic, win.left, win.top, win.right, win.bottom, cl.left, cl.top, cl.right, cl.bottom);
            fflush(stdout);
            liconic = iconic; lwin = win; lcl = cl;
        }
    }
    DestroyWindow(hwnd);
    return 0;
}

int main(int argc, char **argv)
{
    WNDCLASSA wc = {0};
    int ok = 1;

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = "restore-cover";
    RegisterClassA(&wc);
    printf("screen %dx%d\n", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    if (argc > 1 && !strcmp(argv[1], "watch"))
        return watch(argc > 2 ? atoi(argv[2]) : 30, argc > 3 ? WS_POPUP : WS_OVERLAPPEDWINDOW);
    ok &= run("captioned, ShowWindow", WS_OVERLAPPEDWINDOW, FALSE);
    ok &= run("captioned, WM_SYSCOMMAND", WS_OVERLAPPEDWINDOW, TRUE);
    ok &= run("borderless, ShowWindow", WS_POPUP, FALSE);
    ok &= run("borderless, WM_SYSCOMMAND", WS_POPUP, TRUE);
    return ok ? 0 : 1;
}
