/* alpha-cursor <seconds>: a window whose cursor is a 32x32 32-bit alpha cursor with known pixels:
   left half white at alpha 128, right half opaque red (straight alpha, as Windows icons store it). */
#include <stdlib.h>
#include <windows.h>
static HCURSOR cur;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_SETCURSOR) { SetCursor(cur); return TRUE; }
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}
int main(int argc, char **argv)
{
    BITMAPV5HEADER bi = { sizeof(bi), 32, 32, 1, 32, BI_BITFIELDS };
    DWORD *bits, end = GetTickCount() + 1000 * (argc > 1 ? atoi(argv[1]) : 60);
    ICONINFO ii = { FALSE, 0, 0 };
    WNDCLASSA wc = { 0 }; MSG msg; HDC dc = GetDC(0);
    bi.bV5RedMask = 0xff0000; bi.bV5GreenMask = 0xff00; bi.bV5BlueMask = 0xff; bi.bV5AlphaMask = 0xff000000;
    bi.bV5Height = -32;
    ii.hbmColor = CreateDIBSection(dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, (void **)&bits, 0, 0);
    for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++)
        bits[y * 32 + x] = x < 16 ? 0x80ffffff : 0xffff0000;
    ii.hbmMask = CreateBitmap(32, 32, 1, 1, NULL);
    cur = CreateIconIndirect(&ii);
    wc.lpfnWndProc = proc; wc.lpszClassName = "alphacursor"; wc.hbrBackground = GetStockObject(BLACK_BRUSH);
    RegisterClassA(&wc);
    CreateWindowA("alphacursor", "alphacursor", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, 600, 400, 0, 0, 0, 0);
    while (GetTickCount() < end)
    {
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    }
    return 0;
}
