/* What happens to an unaware program's DPI awareness when it takes the display (issue #210). On
 * Windows at 200%, an unaware program's exclusive-fullscreen window was reported as per-monitor
 * aware at 192 DPI by another process; this prints, from inside the program, its process, thread and
 * window awareness, the DPIs and the screen it is told about, before, while and after holding a mode.
 *
 * Usage: fs-awareness.exe <d3d9|d3d8|ddraw|dxgi|cds|cdsfull|none> <width> <height> [seconds] [unaware|system|gdiscaled|permonitor|permonitorv2]
 *   d3d9:     a D3D9 device in exclusive fullscreen at that size
 *   d3d8:     the same with Direct3D 8
 *   ddraw:    DirectDraw exclusive mode (DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN) and SetDisplayMode at that size
 *   dxgi:     a D3D11 swapchain made fullscreen with SetFullscreenState at that size
 *   none:     only the window, to see what a later launch starts as
 * The last argument sets that awareness explicitly first; without it the program is unaware by default.
 *   cds:      ChangeDisplaySettings to that size (flags 0), and a popup window covering the monitor
 *   cdsfull:  the same with CDS_FULLSCREEN, as Wine's D3D and games do
 * Build: x86_64-w64-mingw32-clang -O2 fs-awareness.c fs-awareness-d3d8.c -o fs-awareness.exe -ld3d9 -lddraw -ld3d11 -ldxgi -luser32 -lshcore -ldxguid */
#define _WIN32_WINNT 0x0A00
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>
#include <ddraw.h>
#include <d3d11.h>
#include <shellscalingapi.h>

HRESULT d3d8_create_fullscreen( HWND hwnd, UINT width, UINT height ); /* fs-awareness-d3d8.c */
void d3d8_present(void);
void d3d8_release(void);

static WNDPROC static_proc;
static char dpi_changes[256];

/* Record each WM_DPICHANGED the window gets, with the new DPI and the rectangle Windows suggests. */
static LRESULT CALLBACK subclass_proc( HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam )
{
    if (msg == WM_DPICHANGED && strlen( dpi_changes ) < sizeof(dpi_changes) - 48)
    {
        RECT *r = (RECT *)lparam;
        sprintf( dpi_changes + strlen( dpi_changes ), " %u:(%ld,%ld)-(%ld,%ld)", LOWORD(wparam), r->left, r->top, r->right, r->bottom );
    }
    return CallWindowProcA( static_proc, hwnd, msg, wparam, lparam );
}

static const char *awareness( DPI_AWARENESS_CONTEXT context )
{
    switch (GetAwarenessFromDpiAwarenessContext( context ))
    {
    case DPI_AWARENESS_UNAWARE: return "unaware";
    case DPI_AWARENESS_SYSTEM_AWARE: return "system";
    case DPI_AWARENESS_PER_MONITOR_AWARE:
        return AreDpiAwarenessContextsEqual( context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 ) ? "permonitor-v2" : "permonitor";
    default: return "?";
    }
}

static void report( const char *when, HWND hwnd )
{
    MONITORINFO info = {.cbSize = sizeof(info)};
    DEVMODEA mode = {.dmSize = sizeof(mode)};
    RECT rect = {0}, client = {0};
    POINT cursor;

    EnumDisplaySettingsA( NULL, ENUM_CURRENT_SETTINGS, &mode );
    GetMonitorInfoA( MonitorFromPoint( (POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY ), &info );
    GetCursorPos( &cursor );
    UINT mon_x = 0, mon_y = 0, new_dpi = 0;
    HWND probe;

    GetDpiForMonitor( MonitorFromPoint( (POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY ), MDT_EFFECTIVE_DPI, &mon_x, &mon_y );
    if ((probe = CreateWindowA( "Static", "probe", WS_POPUP, 0, 0, 10, 10, 0, 0, 0, 0 )))
    {
        new_dpi = GetDpiForWindow( probe );
        DestroyWindow( probe );
    }
    if (hwnd)
    {
        GetWindowRect( hwnd, &rect );
        GetClientRect( hwnd, &client );
    }
    printf( "%s: process %s, thread %s, window %s; dpi system %u window %u; screen %dx%d; monitor %ldx%ld; mode %lux%lu; "
            "window (%ld,%ld)-(%ld,%ld) client %ldx%ld; cursor %ld,%ld; monitor dpi %u, new window dpi %u; WM_DPICHANGED%s\n",
            when, awareness( GetDpiAwarenessContextForProcess( GetCurrentProcess() ) ),
            awareness( GetThreadDpiAwarenessContext() ), hwnd ? awareness( GetWindowDpiAwarenessContext( hwnd ) ) : "-",
            GetDpiForSystem(), hwnd ? GetDpiForWindow( hwnd ) : 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ),
            info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top, mode.dmPelsWidth,
            mode.dmPelsHeight, rect.left, rect.top, rect.right, rect.bottom, client.right, client.bottom, cursor.x, cursor.y,
            mon_x, new_dpi, dpi_changes[0] ? dpi_changes : " none" );
    fflush( stdout );
}

static void pump( DWORD ms, IDirect3DDevice9 *device )
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    while (GetTickCount() < end)
    {
        while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        if (device)
        {
            IDirect3DDevice9_Clear( device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 0, 96, 160 ), 1.0f, 0 );
            IDirect3DDevice9_Present( device, NULL, NULL, NULL, NULL );
        }
        Sleep( 16 );
    }
}

int main( int argc, char **argv )
{
    const char *how = argc > 1 ? argv[1] : "d3d9";
    UINT width = argc > 2 ? atoi( argv[2] ) : 1920, height = argc > 3 ? atoi( argv[3] ) : 1080;
    DWORD seconds = argc > 4 ? atoi( argv[4] ) : 4;
    HWND hwnd;

    /* An awareness set explicitly before anything else, as a manifest or an early call does. */
    if (argc > 5 && !strcmp( argv[5], "unaware" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_UNAWARE );
    if (argc > 5 && !strcmp( argv[5], "system" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_SYSTEM_AWARE );
    if (argc > 5 && !strcmp( argv[5], "gdiscaled" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_UNAWARE_GDISCALED );
    if (argc > 5 && !strcmp( argv[5], "permonitor" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE );
    if (argc > 5 && !strcmp( argv[5], "permonitorv2" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    report( "start", NULL );
    hwnd = CreateWindowA( "Static", "fs-awareness", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, 0, 0, 0, 0 );
    static_proc = (WNDPROC)SetWindowLongPtrA( hwnd, GWLP_WNDPROC, (LONG_PTR)subclass_proc );
    pump( 300, NULL );
    report( "window created", hwnd );

    if (!strcmp( how, "d3d9reset" ))
    {
        /* As a game's video menu does: fullscreen at width x height, Reset to a second fullscreen
           mode (arguments 6 and 7), then Reset to windowed with a back buffer of arguments 8 and 9;
           the program itself does not move or size its window. */
        UINT width2 = argc > 7 ? atoi( argv[6] ) : 1920, height2 = argc > 7 ? atoi( argv[7] ) : 1080;
        UINT width3 = argc > 9 ? atoi( argv[8] ) : 1280, height3 = argc > 9 ? atoi( argv[9] ) : 720;
        IDirect3D9 *d3d = Direct3DCreate9( D3D_SDK_VERSION );
        D3DPRESENT_PARAMETERS pp = {.BackBufferWidth = width, .BackBufferHeight = height, .BackBufferFormat = D3DFMT_X8R8G8B8,
                                    .BackBufferCount = 1, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = hwnd,
                                    .Windowed = FALSE, .PresentationInterval = D3DPRESENT_INTERVAL_DEFAULT};
        IDirect3DDevice9 *device;
        HRESULT hr = IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                              D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device );
        printf( "CreateDevice %#lx\n", hr );
        if (FAILED(hr)) return 1;
        pump( seconds * 1000, device );
        report( "fullscreen", hwnd );
        pp.BackBufferWidth = width2;
        pp.BackBufferHeight = height2;
        hr = IDirect3DDevice9_Reset( device, &pp );
        printf( "Reset fullscreen %ux%u %#lx\n", width2, height2, hr );
        pump( seconds * 1000, device );
        report( "second mode", hwnd );
        pp.BackBufferWidth = width3;
        pp.BackBufferHeight = height3;
        pp.Windowed = TRUE;
        hr = IDirect3DDevice9_Reset( device, &pp );
        printf( "Reset windowed %ux%u %#lx\n", width3, height3, hr );
        pump( seconds * 1000, device );
        report( "windowed", hwnd );
        IDirect3DDevice9_Release( device );
        IDirect3D9_Release( d3d );
        pump( 500, NULL );
        report( "device released", hwnd );
    }
    else if (!strcmp( how, "d3d9" ))
    {
        IDirect3D9 *d3d = Direct3DCreate9( D3D_SDK_VERSION );
        D3DPRESENT_PARAMETERS pp = {.BackBufferWidth = width, .BackBufferHeight = height, .BackBufferFormat = D3DFMT_X8R8G8B8,
                                    .BackBufferCount = 1, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = hwnd,
                                    .Windowed = FALSE, .FullScreen_RefreshRateInHz = 0,
                                    .PresentationInterval = D3DPRESENT_INTERVAL_DEFAULT};
        IDirect3DDevice9 *device;
        HRESULT hr = IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                              D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device );
        printf( "CreateDevice %#lx\n", hr );
        if (FAILED(hr)) return 1;
        pump( 500, device );
        report( "fullscreen", hwnd );
        pump( seconds * 1000, device );
        report( "fullscreen, later", hwnd );
        IDirect3DDevice9_Release( device );
        IDirect3D9_Release( d3d );
        pump( 500, NULL );
        report( "device released", hwnd );
    }
    else if (!strcmp( how, "d3d8" ))
    {
        HRESULT hr = d3d8_create_fullscreen( hwnd, width, height );
        printf( "CreateDevice %#lx\n", hr );
        if (FAILED(hr)) return 1;
        for (DWORD end = GetTickCount() + 500; GetTickCount() < end; Sleep( 16 ))
        {
            MSG msg;
            while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
            d3d8_present();
        }
        report( "fullscreen", hwnd );
        pump( seconds * 1000, NULL );
        report( "fullscreen, later", hwnd );
        d3d8_release();
        pump( 500, NULL );
        report( "device released", hwnd );
    }
    else if (!strcmp( how, "ddraw" ))
    {
        IDirectDraw7 *ddraw;
        HRESULT hr = DirectDrawCreateEx( NULL, (void **)&ddraw, &IID_IDirectDraw7, NULL );
        printf( "DirectDrawCreateEx %#lx\n", hr );
        if (FAILED(hr)) return 1;
        hr = IDirectDraw7_SetCooperativeLevel( ddraw, hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN );
        printf( "SetCooperativeLevel %#lx\n", hr );
        hr = IDirectDraw7_SetDisplayMode( ddraw, width, height, 32, 0, 0 );
        printf( "SetDisplayMode %#lx\n", hr );
        pump( 500, NULL );
        report( "fullscreen", hwnd );
        pump( seconds * 1000, NULL );
        report( "fullscreen, later", hwnd );
        IDirectDraw7_RestoreDisplayMode( ddraw );
        IDirectDraw7_SetCooperativeLevel( ddraw, hwnd, DDSCL_NORMAL );
        IDirectDraw7_Release( ddraw );
        pump( 500, NULL );
        report( "released", hwnd );
    }
    else if (!strcmp( how, "dxgi" ))
    {
        DXGI_SWAP_CHAIN_DESC desc = {.BufferDesc = {.Width = width, .Height = height, .Format = DXGI_FORMAT_R8G8B8A8_UNORM},
                                     .SampleDesc = {.Count = 1}, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT,
                                     .BufferCount = 2, .OutputWindow = hwnd, .Windowed = TRUE,
                                     .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
        IDXGISwapChain *chain;
        ID3D11Device *device;
        HRESULT hr = D3D11CreateDeviceAndSwapChain( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                                    &desc, &chain, &device, NULL, NULL );
        if (FAILED(hr))
            hr = D3D11CreateDeviceAndSwapChain( NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &desc,
                                                &chain, &device, NULL, NULL );
        printf( "D3D11CreateDeviceAndSwapChain %#lx\n", hr );
        if (FAILED(hr)) return 1;
        report( "swapchain created", hwnd );
        hr = IDXGISwapChain_SetFullscreenState( chain, TRUE, NULL );
        printf( "SetFullscreenState(TRUE) %#lx\n", hr );
        IDXGISwapChain_ResizeBuffers( chain, 0, width, height, DXGI_FORMAT_UNKNOWN, 0 );
        for (DWORD end = GetTickCount() + seconds * 1000; GetTickCount() < end;)
        {
            MSG msg;
            while (PeekMessageA( &msg, 0, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
            IDXGISwapChain_Present( chain, 1, 0 );
        }
        report( "fullscreen", hwnd );
        IDXGISwapChain_SetFullscreenState( chain, FALSE, NULL );
        pump( 500, NULL );
        report( "left fullscreen", hwnd );
        IDXGISwapChain_Release( chain );
        ID3D11Device_Release( device );
    }
    else if (!strcmp( how, "none" ))
    {
        report( "nothing done", hwnd );
    }
    else
    {
        DEVMODEA mode = {.dmSize = sizeof(mode), .dmPelsWidth = width, .dmPelsHeight = height,
                         .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT};
        LONG ret = ChangeDisplaySettingsA( &mode, strcmp( how, "cdsfull" ) ? 0 : CDS_FULLSCREEN );
        printf( "ChangeDisplaySettings %ld\n", ret );
        pump( 300, NULL );
        report( "mode set", hwnd );
        SetWindowPos( hwnd, HWND_TOP, 0, 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ), SWP_SHOWWINDOW );
        pump( seconds * 1000, NULL );
        report( "covering", hwnd );
        ChangeDisplaySettingsA( NULL, 0 );
        pump( 500, NULL );
        report( "mode restored", hwnd );
    }
    DestroyWindow( hwnd );
    return 0;
}
