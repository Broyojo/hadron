/* What a program gets from the wheel (findings #139: Teardown's trackpad scrolling did nothing, or
 * jumped, on 0.4.2's candidate). Opens a 500x400 window and logs every WM_MOUSEWHEEL and
 * WM_MOUSEHWHEEL with its delta and time, and the wheel of every raw mouse input (WM_INPUT,
 * RI_MOUSE_WHEEL and RI_MOUSE_HWHEEL, usButtonData). At the end it prints, per kind, the
 * messages, the sum of the deltas, and what two kinds of program make of them: one that adds the
 * deltas up and acts per whole WHEEL_DELTA (Unity, most toolkits), and one that takes each
 * message's delta / WHEEL_DELTA alone (Teardown; a delta under 120 is then nothing).
 * With send, the program sends itself wheel input with SendInput from another thread after a
 * second, the pointer on its window: 12 inputs of 10, one of 120 and three of 40 in one call, then
 * 12 of 10 20 ms apart and 12 of 10 1 ms apart, to show whether the system passes small deltas on
 * unchanged, merges queued ones, or adds them up into notches.
 * The window goes at X,Y when given (default 100,100), so that nothing else covers it on the Mac,
 * and the pointer is put on it at the start, since the wheel goes to the window under the pointer.
 * Options, as a comma-separated list in place of send: send as above; hid also registers for the
 * raw reports of precision touchpads (usage page 0x0D, usage 5) and counts them; pointer calls
 * EnableMouseInPointer(TRUE). WM_POINTER*, WM_GESTURE and DirectManipulation-style WM_POINTERHITTEST
 * messages are logged in any case, with the pointer type.
 * It prints the scrolling settings its manifest declares, as Windows reads them back
 * (QueryActCtxSettingsW), so that the manifest variants (ptp/manifests) can be told apart.
 * Times are in ms from the start, from QueryPerformanceCounter.
 * Usage: wheel-log.exe [seconds] [log file|-] [send,hid,pointer|-] [X Y]
 * Build: x86_64-w64-mingw32-clang -O2 wheel-log.c -o wheel-log.exe -lgdi32
 * With a manifest (ptp/manifests, the 17 ones show that Windows refuses that namespace):
 *   cd ptp/manifests && x86_64-w64-mingw32-windres ultrafalse13.rc -o ultrafalse13.o, then add the .o. */
#define _WIN32_WINNT 0x0A00
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static LARGE_INTEGER start, freq;
static long messages[4], sum[4], per_message[4], nonzero[4];
static long hid_reports, pointer_messages, gestures;
static double last[4] = { -1, -1, -1, -1 };

static double now_ms(void)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter( &t );
    return (t.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart;
}

static const char *pointer_type( WPARAM wp )
{
    POINTER_INPUT_TYPE type = 0;
    if (!GetPointerType( GET_POINTERID_WPARAM( wp ), &type )) return "?";
    switch (type)
    {
    case PT_POINTER: return "pointer";
    case PT_TOUCH: return "touch";
    case PT_PEN: return "pen";
    case PT_MOUSE: return "mouse";
    case PT_TOUCHPAD: return "touchpad";
    }
    return "other";
}

static void count( int axis, int delta )
{
    messages[axis]++;
    sum[axis] += delta;
    per_message[axis] += delta / WHEEL_DELTA;
    if (delta / WHEEL_DELTA) nonzero[axis]++;
}

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL)
    {
        int axis = msg == WM_MOUSEHWHEEL, delta = (short)HIWORD( wp );
        double t = now_ms();
        count( axis, delta );
        printf( "%9.1f ms %s delta %d (+%.1f ms) keys %#x\n", t, axis ? "horizontal" : "vertical", delta,
                last[axis] < 0 ? 0 : t - last[axis], LOWORD( wp ) );
        last[axis] = t;
        return 0;
    }
    if (msg >= WM_NCPOINTERUPDATE && msg <= WM_POINTERROUTEDRELEASED)
    {
        pointer_messages++;
        printf( "%9.1f ms pointer message %#x id %u type %s\n", now_ms(), msg, GET_POINTERID_WPARAM( wp ),
                pointer_type( wp ) );
        return DefWindowProcA( hwnd, msg, wp, lp );
    }
    if (msg == WM_GESTURE)
    {
        GESTUREINFO gi = { sizeof(gi) };
        gestures++;
        if (GetGestureInfo( (HGESTUREINFO)lp, &gi ))
            printf( "%9.1f ms gesture %lu flags %#lx args %#llx\n", now_ms(), gi.dwID, gi.dwFlags,
                    (unsigned long long)gi.ullArguments );
        return DefWindowProcA( hwnd, msg, wp, lp );
    }
    if (msg == WM_INPUT)
    {
        static union { RAWINPUT raw; BYTE bytes[4096]; } buf;
        RAWINPUT *raw = &buf.raw;
        UINT size = sizeof(buf);
        if (GetRawInputData( (HRAWINPUT)lp, RID_INPUT, raw, &size, sizeof(RAWINPUTHEADER) ) == (UINT)-1)
            return DefWindowProcA( hwnd, msg, wp, lp );
        if (raw->header.dwType == RIM_TYPEMOUSE)
        {
            USHORT flags = raw->data.mouse.usButtonFlags;
            int delta = (short)raw->data.mouse.usButtonData;
            if (flags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL))
            {
                int axis = flags & RI_MOUSE_HWHEEL ? 3 : 2;
                double t = now_ms();
                count( axis, delta );
                printf( "%9.1f ms raw %s delta %d (+%.1f ms) (device %p)\n", t,
                        axis == 3 ? "horizontal" : "vertical", delta, last[axis] < 0 ? 0 : t - last[axis],
                        raw->header.hDevice );
                last[axis] = t;
            }
        }
        else if (raw->header.dwType == RIM_TYPEHID)
        {
            UINT i;
            hid_reports += raw->data.hid.dwCount;
            printf( "%9.1f ms raw hid %lu report(s) of %lu bytes:", now_ms(), raw->data.hid.dwCount,
                    raw->data.hid.dwSizeHid );
            for (i = 0; i < raw->data.hid.dwSizeHid && i < 64; i++) printf( " %02x", raw->data.hid.bRawData[i] );
            printf( "\n" );
        }
        return DefWindowProcA( hwnd, msg, wp, lp );
    }
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    return DefWindowProcA( hwnd, msg, wp, lp );
}

/* Sends from another thread, so that the window's thread takes messages as they come. */
static DWORD WINAPI sender( void *arg )
{
    static const int burst[] = { 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 120, 40, 40, 40 };
    INPUT in[ARRAY_SIZE(burst)] = {{0}};
    HWND hwnd = arg;
    RECT rect;
    UINT i;

    Sleep( 1000 );
    GetWindowRect( hwnd, &rect );
    SetCursorPos( (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2 );
    for (i = 0; i < ARRAY_SIZE(burst); i++)
    {
        in[i].type = INPUT_MOUSE;
        in[i].mi.dwFlags = MOUSEEVENTF_WHEEL;
        in[i].mi.mouseData = burst[i];
    }
    printf( "%9.1f ms sending %u inputs in one SendInput: %u\n", now_ms(), (UINT)ARRAY_SIZE(burst),
            SendInput( ARRAY_SIZE(burst), in, sizeof(INPUT) ) );
    Sleep( 500 );
    printf( "%9.1f ms sending 12 of 10, 20 ms apart\n", now_ms() );
    for (i = 0; i < 12; i++) { SendInput( 1, in, sizeof(INPUT) ); Sleep( 20 ); }
    Sleep( 500 );
    printf( "%9.1f ms sending 12 of 10, 1 ms apart\n", now_ms() );
    for (i = 0; i < 12; i++) { SendInput( 1, in, sizeof(INPUT) ); Sleep( 1 ); }
    return 0;
}

int main( int argc, char **argv )
{
    double seconds = argc > 1 ? atof( argv[1] ) : 20;
    WNDCLASSA wc = { 0, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ),
                     (HBRUSH)GetStockObject( GRAY_BRUSH ), NULL, "wheellog" };
    const char *names[4] = { "vertical", "horizontal", "raw vertical", "raw horizontal" };
    RAWINPUTDEVICE rid[2] = { { 1, 2, RIDEV_INPUTSINK, NULL }, { 0x0d, 0x05, RIDEV_INPUTSINK, NULL } };
    static const WCHAR *namespaces[] = { L"http://schemas.microsoft.com/SMI/2013/WindowsSettings",
                                         L"http://schemas.microsoft.com/SMI/2017/WindowsSettings" };
    static const WCHAR *settings[] = { L"highResolutionScrollingAware", L"ultraHighResolutionScrollingAware" };
    const char *options = argc > 3 ? argv[3] : "-";
    UINT lines = 0, chars = 0, n;
    WCHAR value[64];
    SIZE_T written;
    RECT rect;
    HWND hwnd;
    MSG msg;
    int i;

    if (argc > 2 && strcmp( argv[2], "-" ) && !freopen( argv[2], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    hwnd = CreateWindowExA( 0, "wheellog", "wheel-log", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            argc > 5 ? atoi( argv[4] ) : 100, argc > 5 ? atoi( argv[5] ) : 100, 500, 400,
                            NULL, NULL, wc.hInstance, NULL );
    SetForegroundWindow( hwnd );
    GetWindowRect( hwnd, &rect );
    SetCursorPos( (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2 );
    if (strstr( options, "pointer" )) printf( "EnableMouseInPointer %d\n", EnableMouseInPointer( TRUE ) );
    rid[0].hwndTarget = rid[1].hwndTarget = hwnd;
    n = strstr( options, "hid" ) ? 2 : 1;
    if (!RegisterRawInputDevices( rid, n, sizeof(*rid) )) printf( "RegisterRawInputDevices failed %lu\n", GetLastError() );
    SystemParametersInfoA( SPI_GETWHEELSCROLLLINES, 0, &lines, 0 );
    SystemParametersInfoA( SPI_GETWHEELSCROLLCHARS, 0, &chars, 0 );
    printf( "wheel scroll lines %u, chars %u\n", lines, chars );
    for (i = 0; i < 4; i++)
    {
        if (QueryActCtxSettingsW( 0, NULL, namespaces[i / 2], settings[i % 2], value, ARRAY_SIZE(value), &written ))
            printf( "manifest %ls %ls: %ls\n", namespaces[i / 2] + 29, settings[i % 2], value );
        else
            printf( "manifest %ls %ls: none (%lu)\n", namespaces[i / 2] + 29, settings[i % 2], GetLastError() );
    }
    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &start );
    SetTimer( hwnd, 1, (UINT)(seconds * 1000), NULL );
    if (strstr( options, "send" )) CloseHandle( CreateThread( NULL, 0, sender, hwnd, 0, NULL ) );
    while (GetMessageA( &msg, NULL, 0, 0 ))
    {
        if (msg.message == WM_TIMER && msg.hwnd == hwnd) break;
        DispatchMessageA( &msg );
    }
    for (i = 0; i < 4; i++)
        printf( "%s: %ld messages, deltas sum %ld (%.2f notches added up), %ld notches counted per message "
                "(%ld messages of a notch or more)\n", names[i], messages[i], sum[i], sum[i] / 120.0,
                per_message[i], nonzero[i] );
    printf( "raw touchpad reports: %ld, pointer messages: %ld, gestures: %ld\n", hid_reports, pointer_messages,
            gestures );
    DestroyWindow( hwnd );
    return 0;
}
