/* What a program gets from the wheel (findings #135: Teardown's trackpad scrolling did nothing, or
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
 * The window goes at X,Y when given (default 100,100), so that nothing else covers it on the Mac.
 * Usage: wheel-log.exe [seconds] [log file|-] [send|-] [X Y]
 * Build: x86_64-w64-mingw32-clang -O2 wheel-log.c -o wheel-log.exe -lgdi32 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static DWORD start;
static long messages[4], sum[4], per_message[4], nonzero[4];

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
        count( axis, delta );
        printf( "%6lu ms %s delta %d\n", GetTickCount() - start, axis ? "horizontal" : "vertical", delta );
        return 0;
    }
    if (msg == WM_INPUT)
    {
        RAWINPUT raw;
        UINT size = sizeof(raw);
        if (GetRawInputData( (HRAWINPUT)lp, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER) ) != (UINT)-1 &&
            raw.header.dwType == RIM_TYPEMOUSE)
        {
            USHORT flags = raw.data.mouse.usButtonFlags;
            int delta = (short)raw.data.mouse.usButtonData;
            if (flags & (RI_MOUSE_WHEEL | RI_MOUSE_HWHEEL))
            {
                int axis = flags & RI_MOUSE_HWHEEL ? 3 : 2;
                count( axis, delta );
                printf( "%6lu ms raw %s delta %d (device %p)\n", GetTickCount() - start,
                        axis == 3 ? "horizontal" : "vertical", delta, raw.header.hDevice );
            }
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
    printf( "%6lu ms sending %u inputs in one SendInput: %u\n", GetTickCount() - start, (UINT)ARRAY_SIZE(burst),
            SendInput( ARRAY_SIZE(burst), in, sizeof(INPUT) ) );
    Sleep( 500 );
    printf( "%6lu ms sending 12 of 10, 20 ms apart\n", GetTickCount() - start );
    for (i = 0; i < 12; i++) { SendInput( 1, in, sizeof(INPUT) ); Sleep( 20 ); }
    Sleep( 500 );
    printf( "%6lu ms sending 12 of 10, 1 ms apart\n", GetTickCount() - start );
    for (i = 0; i < 12; i++) { SendInput( 1, in, sizeof(INPUT) ); Sleep( 1 ); }
    return 0;
}

int main( int argc, char **argv )
{
    double seconds = argc > 1 ? atof( argv[1] ) : 20;
    WNDCLASSA wc = { 0, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ),
                     (HBRUSH)GetStockObject( GRAY_BRUSH ), NULL, "wheellog" };
    const char *names[4] = { "vertical", "horizontal", "raw vertical", "raw horizontal" };
    RAWINPUTDEVICE rid = { 1, 2, RIDEV_INPUTSINK, NULL };
    UINT lines = 0;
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
    rid.hwndTarget = hwnd;
    if (!RegisterRawInputDevices( &rid, 1, sizeof(rid) )) printf( "RegisterRawInputDevices failed %lu\n", GetLastError() );
    SystemParametersInfoA( SPI_GETWHEELSCROLLLINES, 0, &lines, 0 );
    printf( "wheel scroll lines %u\n", lines );
    start = GetTickCount();
    SetTimer( hwnd, 1, (UINT)(seconds * 1000), NULL );
    if (argc > 3 && !strcmp( argv[3], "send" )) CloseHandle( CreateThread( NULL, 0, sender, hwnd, 0, NULL ) );
    while (GetMessageA( &msg, NULL, 0, 0 ))
    {
        if (msg.message == WM_TIMER && msg.hwnd == hwnd) break;
        DispatchMessageA( &msg );
    }
    for (i = 0; i < 4; i++)
        printf( "%s: %ld messages, deltas sum %ld (%.2f notches added up), %ld notches counted per message "
                "(%ld messages of a notch or more)\n", names[i], messages[i], sum[i], sum[i] / 120.0,
                per_message[i], nonzero[i] );
    DestroyWindow( hwnd );
    return 0;
}
