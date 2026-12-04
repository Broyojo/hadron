/* mouse-rate <seconds>: a window with the cursor clipped to it; after the time is up, print how many
   WM_MOUSEMOVE and raw mouse WM_INPUT messages came, and the gaps between them while moves were arriving. */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#define MAX 200000
static double t_move[MAX], t_raw[MAX]; static int n_move, n_raw; static LARGE_INTEGER freq;
static double now(void) { LARGE_INTEGER c; QueryPerformanceCounter(&c); return (double)c.QuadPart * 1000.0 / freq.QuadPart; }
static int cmp(const void *a, const void *b) { double d = *(double *)a - *(double *)b; return d < 0 ? -1 : d > 0; }
static void stats(const char *name, double *t, int n)
{
    static double g[MAX]; int k = 0;
    for (int i = 1; i < n; i++) if (t[i] - t[i - 1] < 200) g[k++] = t[i] - t[i - 1];   /* within a burst of moves */
    qsort(g, k, sizeof(double), cmp);
    printf("%s: %d messages; gaps (ms) p50 %.2f p90 %.2f p99 %.2f max %.2f\n", name, n,
           k ? g[k / 2] : 0, k ? g[k * 9 / 10] : 0, k ? g[k * 99 / 100] : 0, k ? g[k - 1] : 0);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_MOUSEMOVE && n_move < MAX) t_move[n_move++] = now();
    if (m == WM_INPUT && n_raw < MAX) t_raw[n_raw++] = now();
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}
int main(int argc, char **argv)
{
    WNDCLASSA wc = { 0 }; MSG msg; RECT r; POINT p = { 0, 0 };
    RAWINPUTDEVICE rid = { 1, 2, 0, NULL };
    DWORD end = GetTickCount() + 1000 * (argc > 1 ? atoi(argv[1]) : 30);
    QueryPerformanceFrequency(&freq);
    wc.lpfnWndProc = proc; wc.lpszClassName = "mouserate"; wc.hbrBackground = GetStockObject(DKGRAY_BRUSH);
    RegisterClassA(&wc);
    HWND h = CreateWindowA("mouserate", "mouserate", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 800, 600, 0, 0, 0, 0);
    rid.hwndTarget = h; RegisterRawInputDevices(&rid, 1, sizeof(rid));
    SetForegroundWindow(h);
    GetClientRect(h, &r); ClientToScreen(h, &p); OffsetRect(&r, p.x, p.y);
    while (GetTickCount() < end)
    {
        if (GetForegroundWindow() == h) ClipCursor(&r);
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 5, QS_ALLINPUT);
    }
    ClipCursor(NULL);
    stats("WM_MOUSEMOVE", t_move, n_move);
    stats("WM_INPUT", t_raw, n_raw);
    fflush(stdout);
    return 0;
}
