/* What a window shows in the Dock once it is minimized (issue #228: the thumbnail was black, with
 * the small minimized caption in its corner, where a Mac app's shows its last frame). Opens an
 * 800x600 captioned window painted with a red and blue split and a white cross, minimizes itself
 * with ShowWindow(SW_MINIMIZE) after 3 s, logs its rect, waits, restores itself and logs again.
 * With d3d9, a windowed Direct3D 9 device draws the same pattern and presents it every frame, also
 * while minimized, as a game does (Portal 2's thumbnail was the one seen black).
 * Whether the thumbnail shows the content is checked from outside, in screenshots of the Dock.
 * With mac, the program doesn't minimize itself: it waits up to 20 s for macOS to (Cmd-M, the
 * yellow button), logs, and restores itself the given seconds later.
 * Usage: minimize-thumbnail.exe [seconds minimized] [log file|-] [d3d9|gdi] [mac]
 * Build: i686-w64-mingw32-clang -O2 minimize-thumbnail.c -o minimize-thumbnail.exe -lgdi32 -ld3d9 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>

static IDirect3DDevice9 *device;

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint( hwnd, &ps );
        RECT client, half;
        HBRUSH red = CreateSolidBrush( RGB( 220, 40, 40 ) ), blue = CreateSolidBrush( RGB( 40, 80, 220 ) );

        GetClientRect( hwnd, &client );
        half = client;
        half.right = client.right / 2;
        FillRect( dc, &half, red );
        half.left = half.right;
        half.right = client.right;
        FillRect( dc, &half, blue );
        PatBlt( dc, client.right / 2 - 20, 0, 40, client.bottom, WHITENESS );
        PatBlt( dc, 0, client.bottom / 2 - 20, client.right, 40, WHITENESS );
        DeleteObject( red );
        DeleteObject( blue );
        EndPaint( hwnd, &ps );
        return 0;
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static void pump( DWORD ms )
{
    DWORD start = GetTickCount();
    MSG msg;
    while (GetTickCount() - start < ms)
    {
        while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        if (device)
        {
            D3DSURFACE_DESC desc;
            IDirect3DSurface9 *back;
            D3DRECT half;
            IDirect3DDevice9_GetBackBuffer( device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back );
            IDirect3DSurface9_GetDesc( back, &desc );
            IDirect3DSurface9_Release( back );
            half = (D3DRECT){ 0, 0, desc.Width / 2, desc.Height };
            IDirect3DDevice9_Clear( device, 1, &half, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 220, 40, 40 ), 1.0f, 0 );
            half = (D3DRECT){ desc.Width / 2, 0, desc.Width, desc.Height };
            IDirect3DDevice9_Clear( device, 1, &half, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 40, 80, 220 ), 1.0f, 0 );
            half = (D3DRECT){ desc.Width / 2 - 20, 0, desc.Width / 2 + 20, desc.Height };
            IDirect3DDevice9_Clear( device, 1, &half, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 255, 255, 255 ), 1.0f, 0 );
            half = (D3DRECT){ 0, desc.Height / 2 - 20, desc.Width, desc.Height / 2 + 20 };
            IDirect3DDevice9_Clear( device, 1, &half, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 255, 255, 255 ), 1.0f, 0 );
            IDirect3DDevice9_Present( device, NULL, NULL, NULL, NULL );
        }
        Sleep( 16 );
    }
}

static void log_rect( HWND hwnd, const char *when )
{
    RECT rect;
    GetWindowRect( hwnd, &rect );
    printf( "%s: iconic %d, rect %ld,%ld-%ld,%ld\n", when, IsIconic( hwnd ), rect.left, rect.top, rect.right, rect.bottom );
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { 0, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ), NULL,
                     NULL, "minimizethumbnail" };
    double seconds = argc > 1 ? atof( argv[1] ) : 8;
    HWND hwnd;

    if (argc > 2 && strcmp( argv[2], "-" ) && !freopen( argv[2], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    hwnd = CreateWindowExA( 0, "minimizethumbnail", "minimize-thumbnail", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            100, 100, 800, 600, NULL, NULL, wc.hInstance, NULL );
    if (argc > 3 && !strcmp( argv[3], "d3d9" ))
    {
        IDirect3D9 *d3d = Direct3DCreate9( D3D_SDK_VERSION );
        D3DPRESENT_PARAMETERS pp = { 0 };
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = hwnd;
        pp.Windowed = TRUE;
        printf( "CreateDevice windowed: %#lx\n", IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device ) );
    }
    pump( 3000 );
    log_rect( hwnd, "shown" );
    if (argc > 4 && !strcmp( argv[4], "mac" ))
    {
        DWORD wait = GetTickCount();
        while (!IsIconic( hwnd ) && GetTickCount() - wait < 20000) pump( 50 );
    }
    else ShowWindow( hwnd, SW_MINIMIZE );
    pump( 500 );
    log_rect( hwnd, "minimized" );
    pump( seconds * 1000 );
    ShowWindow( hwnd, SW_RESTORE );
    pump( 1000 );
    log_rect( hwnd, "restored" );
    DestroyWindow( hwnd );
    return 0;
}
