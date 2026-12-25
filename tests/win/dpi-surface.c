/* What a program of each DPI awareness is told about the DPI and the screen, and whether what it
 * draws fills its window (issue #210). Sets the process's awareness, opens a window and fills its
 * client area with one colour through GDI, Direct3D 9, Direct3D 11 or OpenGL, every frame, and
 * prints the DPI, the screen and the window as the program sees them, and the size it draws at.
 * On Windows at 200% (192 DPI), an unaware program sees a screen of half the pixels and is drawn
 * at its own size, enlarged 2x by the system; an aware one sees the real pixels and 192 DPI.
 *
 * Capture only the test's window (tests/mac/window-id.swift, `screencapture -x -o -l <id>`) and
 * run tests/mac/picture-bounds.swift on it: the picture should cover the whole client area.
 *
 * Usage: dpi-surface.exe <unaware|system|permonitor> <gdi|d3d9|d3d11|gl> <window|cover> [seconds]
 *   window: a captioned window with an 800x500 client area, in the program's own units
 *   cover:  a borderless window covering the monitor, as games run "borderless fullscreen"
 * Build: x86_64-w64-mingw32-clang -O2 dpi-surface.c -o dpi-surface.exe -luser32 -lgdi32 -ld3d9 \
 *        -ld3d11 -ldxgi -lopengl32 */
#define _WIN32_WINNT 0x0A00
#define COBJMACROS
#define INITGUID
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <GL/gl.h>

static const char *api;
static UINT width, height;
static IDirect3DDevice9 *d9;
static IDXGISwapChain *chain;
static ID3D11Device *d11;
static ID3D11DeviceContext *ctx;
static ID3D11RenderTargetView *rtv;
static HDC gl_dc;

static LRESULT CALLBACK proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT && !strcmp( api, "gdi" ))
    {
        PAINTSTRUCT ps;
        RECT client;
        HDC dc = BeginPaint( hwnd, &ps );
        HBRUSH brush = CreateSolidBrush( RGB( 0, 200, 0 ) );
        GetClientRect( hwnd, &client );
        FillRect( dc, &client, brush );
        DeleteObject( brush );
        EndPaint( hwnd, &ps );
        return 0;
    }
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static int init_d3d9( HWND hwnd )
{
    IDirect3D9 *d3d = Direct3DCreate9( D3D_SDK_VERSION );
    D3DPRESENT_PARAMETERS pp = {0};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (!d3d) return 0;
    return SUCCEEDED( IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                               D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d9 ) );
}

static int init_d3d11( HWND hwnd )
{
    DXGI_SWAP_CHAIN_DESC desc = {0};
    ID3D11Texture2D *back;
    desc.BufferDesc.Width = width;
    desc.BufferDesc.Height = height;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.OutputWindow = hwnd;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED( D3D11CreateDeviceAndSwapChain( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                               &desc, &chain, &d11, NULL, &ctx ) ))
        return 0;
    IDXGISwapChain_GetBuffer( chain, 0, &IID_ID3D11Texture2D, (void **)&back );
    ID3D11Device_CreateRenderTargetView( d11, (ID3D11Resource *)back, NULL, &rtv );
    ID3D11Texture2D_Release( back );
    return 1;
}

static int init_gl( HWND hwnd )
{
    PIXELFORMATDESCRIPTOR pfd = {sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                 PFD_TYPE_RGBA, 32};
    HGLRC rc;
    gl_dc = GetDC( hwnd );
    if (!SetPixelFormat( gl_dc, ChoosePixelFormat( gl_dc, &pfd ), &pfd )) return 0;
    if (!(rc = wglCreateContext( gl_dc )) || !wglMakeCurrent( gl_dc, rc )) return 0;
    return 1;
}

static void draw( HWND hwnd )
{
    static const float green[4] = {0.0f, 0.8f, 0.0f, 1.0f};
    if (d9)
    {
        IDirect3DDevice9_Clear( d9, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 0, 200, 0 ), 1.0f, 0 );
        IDirect3DDevice9_Present( d9, NULL, NULL, NULL, NULL );
    }
    else if (chain)
    {
        ID3D11DeviceContext_OMSetRenderTargets( ctx, 1, &rtv, NULL );
        ID3D11DeviceContext_ClearRenderTargetView( ctx, rtv, green );
        IDXGISwapChain_Present( chain, 1, 0 );
    }
    else if (gl_dc)
    {
        glViewport( 0, 0, width, height );
        glClearColor( green[0], green[1], green[2], green[3] );
        glClear( GL_COLOR_BUFFER_BIT );
        SwapBuffers( gl_dc );
    }
    else Sleep( 16 );
}

static void report( HWND hwnd )
{
    RECT window, client;
    POINT origin = {0, 0};
    MONITORINFOEXA info = {.cbSize = sizeof(info)};
    DEVMODEA mode = {.dmSize = sizeof(mode)};
    DWORD i, max_w = 0, max_h = 0;
    HMONITOR monitor = MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST );

    GetWindowRect( hwnd, &window );
    GetClientRect( hwnd, &client );
    ClientToScreen( hwnd, &origin );
    GetMonitorInfoA( monitor, (MONITORINFO *)&info );
    EnumDisplaySettingsA( info.szDevice, ENUM_CURRENT_SETTINGS, &mode );
    printf( "dpi: system %u, window %u; screen %dx%d; monitor %ldx%ld; current mode %lux%lu",
            GetDpiForSystem(), GetDpiForWindow( hwnd ), GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ),
            info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
            mode.dmPelsWidth, mode.dmPelsHeight );
    for (i = 0; EnumDisplaySettingsA( info.szDevice, i, &mode ); i++)
        if (mode.dmPelsWidth * mode.dmPelsHeight > max_w * max_h) { max_w = mode.dmPelsWidth; max_h = mode.dmPelsHeight; }
    printf( ", largest mode %lux%lu\n", max_w, max_h );
    printf( "window (%ld,%ld)-(%ld,%ld), client %ldx%ld at %ld,%ld; draws at %ux%u\n", window.left, window.top,
            window.right, window.bottom, client.right, client.bottom, origin.x, origin.y, width, height );
    fflush( stdout );
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = {0};
    DPI_AWARENESS_CONTEXT context;
    MONITORINFO info = {.cbSize = sizeof(info)};
    DWORD seconds, start, style;
    RECT rect;
    HWND hwnd;
    MSG msg;
    int ok = 1, reported = 0;

    if (argc < 4)
    {
        fprintf( stderr, "usage: %s <unaware|system|permonitor> <gdi|d3d9|d3d11|gl> <window|cover> [seconds]\n", argv[0] );
        return 2;
    }
    if (!strcmp( argv[1], "unaware" )) context = DPI_AWARENESS_CONTEXT_UNAWARE;
    else if (!strcmp( argv[1], "system" )) context = DPI_AWARENESS_CONTEXT_SYSTEM_AWARE;
    else context = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2;
    if (!SetProcessDpiAwarenessContext( context )) printf( "SetProcessDpiAwarenessContext failed: %lu\n", GetLastError() );
    api = argv[2];
    seconds = argc > 4 ? atoi( argv[4] ) : 10;

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA( NULL );
    wc.hCursor = LoadCursorA( NULL, (LPCSTR)IDC_ARROW );
    wc.lpszClassName = "dpi-surface";
    RegisterClassA( &wc );

    if (!strcmp( argv[3], "cover" ))
    {
        POINT zero = {0, 0};
        GetMonitorInfoA( MonitorFromPoint( zero, MONITOR_DEFAULTTOPRIMARY ), &info );
        rect = info.rcMonitor;
        style = WS_POPUP;
    }
    else
    {
        SetRect( &rect, 100, 100, 900, 600 );
        style = WS_OVERLAPPEDWINDOW;
        AdjustWindowRect( &rect, style, FALSE );
    }
    hwnd = CreateWindowA( "dpi-surface", "dpi-surface", style, rect.left, rect.top, rect.right - rect.left,
                          rect.bottom - rect.top, NULL, NULL, wc.hInstance, NULL );
    ShowWindow( hwnd, SW_SHOWNORMAL );
    GetClientRect( hwnd, &rect );
    width = rect.right;
    height = rect.bottom;

    if (!strcmp( api, "d3d9" )) ok = init_d3d9( hwnd );
    else if (!strcmp( api, "d3d11" )) ok = init_d3d11( hwnd );
    else if (!strcmp( api, "gl" )) ok = init_gl( hwnd );
    if (!ok) { printf( "%s: could not create the device\n", api ); return 1; }

    start = GetTickCount();
    while (GetTickCount() - start < seconds * 1000)
    {
        while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) { TranslateMessage( &msg ); DispatchMessageA( &msg ); }
        draw( hwnd );
        if (!reported && GetTickCount() - start > 1500) { report( hwnd ); reported = 1; }
    }
    DestroyWindow( hwnd );
    return 0;
}
