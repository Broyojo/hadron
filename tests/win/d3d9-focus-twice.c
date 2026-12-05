/* A fullscreen Direct3D 9 device that loses the focus a second time before its Reset: native D3D9
 * loses it again, so TestCooperativeLevel and Reset answer D3DERR_DEVICELOST until the program is
 * active again. Follows Wine's test_lost_device (dlls/d3d9/tests/device.c): the focus goes to the
 * desktop window and comes back with SetForegroundWindow. Prints each step and "N failed".
 * Build: i686-w64-mingw32-clang -O2 d3d9-focus-twice.c -o d3d9-focus-twice.exe -ld3d9 */
#include <stdio.h>
#include <windows.h>
#include <d3d9.h>

static int failed;

static void pump( void )
{
    MSG msg;
    while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
}

static void check( const char *step, HRESULT hr, HRESULT expect )
{
    if (hr != expect) failed++;
    printf( "%-40s %#lx (expected %#lx) %s\n", step, (unsigned long)hr, (unsigned long)expect,
            hr == expect ? "ok" : "WRONG" );
}

static void lose( HWND window )
{
    SetForegroundWindow( GetDesktopWindow() );
    pump();
    Sleep( 500 );
    pump();
}

static void regain( HWND window )
{
    ShowWindow( window, SW_RESTORE );
    SetForegroundWindow( window );
    pump();
    Sleep( 500 );
    pump();
}

int main( int argc, char **argv )
{
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3DDevice9 *device;
    D3DDISPLAYMODE mode;
    IDirect3D9 *d3d;
    HWND window;
    HRESULT hr;

    if (argc > 1 && !freopen( argv[1], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    d3d = Direct3DCreate9( D3D_SDK_VERSION );
    IDirect3D9_GetAdapterDisplayMode( d3d, D3DADAPTER_DEFAULT, &mode );
    window = CreateWindowA( "static", "d3d9 focus twice", WS_POPUP | WS_VISIBLE, 0, 0, mode.Width,
                            mode.Height, NULL, NULL, NULL, NULL );
    SetForegroundWindow( window );
    pump();
    pp.Windowed = FALSE;
    pp.BackBufferWidth = mode.Width;
    pp.BackBufferHeight = mode.Height;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = window;
    hr = IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                                  D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device );
    if (FAILED(hr)) { printf( "CreateDevice %#lx\n", (unsigned long)hr ); return 1; }

    check( "fullscreen", IDirect3DDevice9_TestCooperativeLevel( device ), D3D_OK );
    lose( window );
    check( "first loss", IDirect3DDevice9_TestCooperativeLevel( device ), D3DERR_DEVICELOST );
    regain( window );
    check( "active again", IDirect3DDevice9_TestCooperativeLevel( device ), D3DERR_DEVICENOTRESET );
    lose( window );
    check( "second loss before Reset", IDirect3DDevice9_TestCooperativeLevel( device ), D3DERR_DEVICELOST );
    check( "Reset while inactive", IDirect3DDevice9_Reset( device, &pp ), D3DERR_DEVICELOST );
    regain( window );
    check( "active again", IDirect3DDevice9_TestCooperativeLevel( device ), D3DERR_DEVICENOTRESET );
    check( "Reset", IDirect3DDevice9_Reset( device, &pp ), D3D_OK );
    check( "after Reset", IDirect3DDevice9_TestCooperativeLevel( device ), D3D_OK );

    IDirect3DDevice9_Release( device );
    IDirect3D9_Release( d3d );
    DestroyWindow( window );
    printf( "%d failed\n", failed );
    return failed ? 1 : 0;
}
