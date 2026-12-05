/* What Direct3D 9 tells a program about the display's modes, by DPI awareness: the adapter's current
 * mode and the largest mode in its list, next to GetSystemMetrics and EnumDisplaySettings. Games such
 * as Portal 2 build their resolution list from these, and cap windowed sizes at the desktop's.
 * Usage: d3d9-modes.exe [unaware|system|permonitor]   (default: never set, so unaware)
 * Build: x86_64-w64-mingw32-clang -O2 d3d9-modes.c -o d3d9-modes.exe -ld3d9 -luser32 */
#define _WIN32_WINNT 0x0A00
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <d3d9.h>

int main( int argc, char **argv )
{
    DEVMODEA dm = {.dmSize = sizeof(dm)};
    D3DDISPLAYMODE mode, best = {0};
    IDirect3D9 *d3d;
    UINT i, count;

    if (argc > 1 && !strcmp( argv[1], "unaware" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_UNAWARE );
    if (argc > 1 && !strcmp( argv[1], "system" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_SYSTEM_AWARE );
    if (argc > 1 && !strcmp( argv[1], "permonitor" )) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE );
    EnumDisplaySettingsA( NULL, ENUM_CURRENT_SETTINGS, &dm );
    printf( "awareness %d; screen %dx%d; EnumDisplaySettings current %lux%lu\n",
            (int)GetAwarenessFromDpiAwarenessContext( GetThreadDpiAwarenessContext() ),
            GetSystemMetrics( SM_CXSCREEN ), GetSystemMetrics( SM_CYSCREEN ), dm.dmPelsWidth, dm.dmPelsHeight );
    if (!(d3d = Direct3DCreate9( D3D_SDK_VERSION ))) return 1;
    IDirect3D9_GetAdapterDisplayMode( d3d, D3DADAPTER_DEFAULT, &mode );
    count = IDirect3D9_GetAdapterModeCount( d3d, D3DADAPTER_DEFAULT, D3DFMT_X8R8G8B8 );
    for (i = 0; i < count; i++)
    {
        D3DDISPLAYMODE m;
        if (FAILED(IDirect3D9_EnumAdapterModes( d3d, D3DADAPTER_DEFAULT, D3DFMT_X8R8G8B8, i, &m ))) continue;
        if (m.Width * m.Height > best.Width * best.Height) best = m;
    }
    printf( "d3d9 GetAdapterDisplayMode %ux%u; %u modes, largest %ux%u\n", mode.Width, mode.Height, count, best.Width, best.Height );
    IDirect3D9_Release( d3d );
    return 0;
}
