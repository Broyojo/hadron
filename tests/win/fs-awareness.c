/* What happens to an unaware program's DPI awareness when it takes the display (issue #210). On
 * Windows at 200%, an unaware program's exclusive-fullscreen window was reported as per-monitor
 * aware at 192 DPI by another process; this prints, from inside the program, its process, thread and
 * window awareness, the DPIs and the screen it is told about, before, while and after holding a mode.
 *
 * Usage: fs-awareness.exe <d3d9|dxgi|cds|cdsfull|none> <width> <height> [seconds] [unaware|system|gdiscaled]
 *   d3d9:     a D3D9 device in exclusive fullscreen at that size
 *   dxgi:     a D3D11 swapchain made fullscreen with SetFullscreenState at that size
 *   none:     only the window, to see what a later launch starts as
 * The last argument sets that awareness explicitly first; without it the program is unaware by default.
 *   cds:      ChangeDisplaySettings to that size (flags 0), and a popup window covering the monitor
 *   cdsfull:  the same with CDS_FULLSCREEN, as Wine's D3D and games do
 * Build: x86_64-w64-mingw32-clang -O2 fs-awareness.c -o fs-awareness.exe -ld3d9 -ld3d11 -ldxgi -luser32 */
#define _WIN32_WINNT 0x0A00
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>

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
    if (hwnd)
    {
        GetWindowRect( hwnd, &rect );
        GetClientRect( hwnd, &client );
    }
    printf( "%s: process %s, thread %s, window %s; dpi system %u window %u; screen %dx%d; monitor %ldx%ld; mode %lux%lu; "
            "window (%ld,%ld)-(%ld,%ld) client %ldx%ld; cursor %ld,%ld\n",
            when, awareness( GetDpiAwarenessContextForProcess( GetCurrentProcess() ) ),
            awareness( GetThreadDpiAwarenessContext() ), hwnd ? awareness( GetWindowDpiAwarenessContext( hwnd ) ) : "-",
            GetDpiForSystem(), hwnd ? GetDpiForWindow( hwnd ) : 0, GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ),
            info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top, mode.dmPelsWidth,
            mode.dmPelsHeight, rect.left, rect.top, rect.right, rect.bottom, client.right, client.bottom, cursor.x, cursor.y );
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
    report( "start", NULL );
    hwnd = CreateWindowA( "Static", "fs-awareness", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, 0, 0, 0, 0 );
    pump( 300, NULL );
    report( "window created", hwnd );

    if (!strcmp( how, "d3d9" ))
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
