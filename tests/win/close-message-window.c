/* WiX Burn's shutdown, which made every Visual C++ redistributable install wait 15 s twice under
 * Hadron: a thread creates a visible, empty WS_POPUP tool window at CW_USEDEFAULT, as Burn's
 * WixBurnMessageWindow is, and pumps messages; the main thread posts
 * WM_CLOSE to that window and waits up to 15 s for the thread to end. DefWindowProc destroys the
 * window, and WM_NCDESTROY posts WM_QUIT, which ends the pump.
 * Prints how long the thread took to end, and the window's messages with times.
 * Usage: close-message-window.exe [log file|-] [hidden] [notool] [sized] [top]
 * hidden leaves out WS_VISIBLE, notool WS_EX_TOOLWINDOW; sized makes the window 100x100 at 100,100;
 * top makes it a normal 600x400 window at 200,0, painted and in front, and keeps it 4 s before closing it (on a Mac the menu bar
 * should hide while it shows, and the window stay at y = 0).
 * Build: i686-w64-mingw32-clang -O2 close-message-window.c -o close-message-window.exe */
#include <stdio.h>
#include <string.h>
#include <windows.h>

static DWORD start;
static HWND window;
static HANDLE ready;
static BOOL hidden, notool, sized, top;

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_CLOSE || msg == WM_DESTROY || msg == WM_NCDESTROY)
        printf( "%5lu ms: thread %04lx got %s\n", GetTickCount() - start, GetCurrentThreadId(),
                msg == WM_CLOSE ? "WM_CLOSE" : msg == WM_DESTROY ? "WM_DESTROY" : "WM_NCDESTROY" );
    if (msg == WM_NCDESTROY) PostQuitMessage( 0 );
    return DefWindowProcW( hwnd, msg, wp, lp );
}

static DWORD WINAPI window_thread( void *arg )
{
    WNDCLASSW wc = { 0, wndproc, 0, 0, GetModuleHandleW( NULL ), NULL, NULL, (HBRUSH)GetStockObject( GRAY_BRUSH ), NULL,
                     L"closemessagewindow" };
    MSG msg;
    BOOL ret;

    RegisterClassW( &wc );
    window = CreateWindowExW( notool || top ? 0 : WS_EX_TOOLWINDOW, wc.lpszClassName, NULL, WS_POPUP | (hidden ? 0 : WS_VISIBLE),
                              top ? 200 : sized ? 100 : CW_USEDEFAULT, top ? 0 : sized ? 100 : 8,
                              top ? 600 : sized ? 100 : 0, top ? 400 : sized ? 100 : 0,
                              NULL, NULL, wc.hInstance, NULL );
    printf( "%5lu ms: thread %04lx created %p\n", GetTickCount() - start, GetCurrentThreadId(), window );
    if (top) SetForegroundWindow( window );
    SetEvent( ready );
    while ((ret = GetMessageW( &msg, NULL, 0, 0 )) && ret != -1)
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    printf( "%5lu ms: pump ended (%d)\n", GetTickCount() - start, ret );
    return 0;
}

int main( int argc, char **argv )
{
    HANDLE thread;
    DWORD wait, t;

    if (argc > 1 && strcmp( argv[1], "-" ) && !freopen( argv[1], "w", stdout )) return 2;
    for (int i = 2; i < argc; i++)
    {
        if (!strcmp( argv[i], "hidden" )) hidden = TRUE;
        if (!strcmp( argv[i], "notool" )) notool = TRUE;
        if (!strcmp( argv[i], "sized" )) sized = TRUE;
        if (!strcmp( argv[i], "top" )) top = TRUE;
    }
    setvbuf( stdout, NULL, _IONBF, 0 );
    start = GetTickCount();
    ready = CreateEventW( NULL, TRUE, FALSE, NULL );
    thread = CreateThread( NULL, 0, window_thread, NULL, 0, NULL );
    WaitForSingleObject( ready, INFINITE );
    if (top)
    {
        RECT rect;
        Sleep( 4000 );
        GetWindowRect( window, &rect );
        printf( "%5lu ms: window at %ld,%ld-%ld,%ld\n", GetTickCount() - start, rect.left, rect.top, rect.right, rect.bottom );
    }
    else Sleep( 1000 );
    t = GetTickCount();
    printf( "%5lu ms: posting WM_CLOSE: %d\n", t - start, PostMessageW( window, WM_CLOSE, 0, 0 ) );
    wait = WaitForSingleObject( thread, 15000 );
    printf( "%5lu ms: thread %s after %lu ms\n", GetTickCount() - start,
            wait == WAIT_OBJECT_0 ? "ended" : "still running", GetTickCount() - t );
    return wait == WAIT_OBJECT_0 ? 0 : 1;
}
