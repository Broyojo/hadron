/* What an exclusive-fullscreen Direct3D 9 window does when another program takes the focus (issue
 * #178: Five Nights at Freddy's dropped to a small window instead of minimizing). Makes a
 * fullscreen device on a WS_POPUP window and presents blue; every 250 ms logs the window's state
 * (iconic, rect, foreground), the display mode and TestCooperativeLevel, and logs the activation
 * and size messages the window gets. Give the focus to another program while it runs, then back.
 * Usage: d3d9-focus-loss.exe seconds [log file|-] [width height]
 * Build: i686-w64-mingw32-clang -O2 d3d9-focus-loss.c -o d3d9-focus-loss.exe -ld3d9 -lgdi32 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>

static DWORD start;

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    const char *name = msg == WM_ACTIVATEAPP ? "WM_ACTIVATEAPP" : msg == WM_ACTIVATE ? "WM_ACTIVATE" :
                       msg == WM_SIZE ? "WM_SIZE" : msg == WM_SYSCOMMAND ? "WM_SYSCOMMAND" :
                       msg == WM_DISPLAYCHANGE ? "WM_DISPLAYCHANGE" : NULL;
    if (name) printf( "%6lu ms: %s %#lx %#lx\n", GetTickCount() - start, name, (unsigned long)wp, (unsigned long)lp );
    if (msg == WM_WINDOWPOSCHANGED)
    {
        const WINDOWPOS *pos = (const WINDOWPOS *)lp;
        printf( "%6lu ms: WM_WINDOWPOSCHANGED %d,%d %dx%d flags %#x\n", GetTickCount() - start, pos->x, pos->y,
                pos->cx, pos->cy, pos->flags );
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { 0, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ),
                     (HBRUSH)GetStockObject( WHITE_BRUSH ), NULL, "d3d9focusloss" };
    double seconds = argc > 1 ? atof( argv[1] ) : 30;
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3DDevice9 *device;
    D3DDISPLAYMODE mode;
    IDirect3D9 *d3d;
    DWORD last = 0;
    char prev[256] = "";
    HRESULT hr;
    HWND hwnd;
    MSG msg;

    if (argc > 2 && strcmp( argv[2], "-" ) && !freopen( argv[2], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    start = GetTickCount();
    RegisterClassA( &wc );
    d3d = Direct3DCreate9( D3D_SDK_VERSION );
    IDirect3D9_GetAdapterDisplayMode( d3d, D3DADAPTER_DEFAULT, &mode );
    printf( "desktop mode %ux%u\n", mode.Width, mode.Height );
    if (argc > 4)
    {
        mode.Width = atoi( argv[3] );
        mode.Height = atoi( argv[4] );
    }
    hwnd = CreateWindowExA( 0, "d3d9focusloss", "d3d9-focus-loss", WS_POPUP | WS_VISIBLE, 0, 0, mode.Width, mode.Height,
                            NULL, NULL, wc.hInstance, NULL );
    pp.BackBufferWidth = mode.Width;
    pp.BackBufferHeight = mode.Height;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = FALSE;
    pp.FullScreen_RefreshRateInHz = 0;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    hr = IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING,
                                  &pp, &device );
    printf( "%6lu ms: CreateDevice %ux%u fullscreen: %#lx\n", GetTickCount() - start, mode.Width, mode.Height, hr );
    if (FAILED( hr )) return 1;

    while (GetTickCount() - start < seconds * 1000)
    {
        while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        hr = IDirect3DDevice9_TestCooperativeLevel( device );
        if (hr == D3DERR_DEVICENOTRESET) printf( "%6lu ms: Reset: %#lx\n", GetTickCount() - start, IDirect3DDevice9_Reset( device, &pp ) );
        if (hr == D3D_OK)
        {
            IDirect3DDevice9_Clear( device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 30, 60, 200 ), 1.0f, 0 );
            IDirect3DDevice9_Present( device, NULL, NULL, NULL, NULL );
        }
        else Sleep( 10 );
        if (GetTickCount() - last >= 250)
        {
            char state[256];
            D3DDISPLAYMODE now;
            RECT rect;
            last = GetTickCount();
            GetWindowRect( hwnd, &rect );
            IDirect3D9_GetAdapterDisplayMode( d3d, D3DADAPTER_DEFAULT, &now );
            sprintf( state, "iconic %d, rect %ld,%ld-%ld,%ld, foreground %d, mode %ux%u, cooperative %#lx",
                     IsIconic( hwnd ), rect.left, rect.top, rect.right, rect.bottom, GetForegroundWindow() == hwnd,
                     now.Width, now.Height, hr );
            if (strcmp( state, prev )) printf( "%6lu ms: %s\n", last - start, state );
            strcpy( prev, state );
        }
    }
    IDirect3DDevice9_Release( device );
    IDirect3D9_Release( d3d );
    DestroyWindow( hwnd );
    return 0;
}
