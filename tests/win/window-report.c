/* The visible top-level windows of a running Wine session as the system sees them: each one's
 * process, DPI awareness and DPI, and its window and client rectangles in the monitor's real
 * pixels, with the monitor and the display mode. Run it in a game's prefix, with the same Wine,
 * while the game runs, to see what the game was given (issue #210): a window that isn't DPI aware
 * reports DPI 96 and a rectangle twice its own size on a 192 DPI monitor; a fullscreen game that
 * holds a mode reports the monitor at the mode's size.
 * Build: x86_64-w64-mingw32-clang -O2 window-report.c -o window-report.exe -luser32
 * Usage: window-report.exe */
#define _WIN32_WINNT 0x0A00
#include <stdio.h>
#include <windows.h>

static const char *awareness_name( HWND hwnd )
{
    switch (GetAwarenessFromDpiAwarenessContext( GetWindowDpiAwarenessContext( hwnd ) ))
    {
    case DPI_AWARENESS_UNAWARE: return "unaware";
    case DPI_AWARENESS_SYSTEM_AWARE: return "system aware";
    case DPI_AWARENESS_PER_MONITOR_AWARE: return "per-monitor aware";
    default: return "?";
    }
}

static BOOL CALLBACK report_window( HWND hwnd, LPARAM param )
{
    char title[128] = "", class[64] = "";
    RECT window, client;
    POINT origin = {0, 0};
    DWORD pid;

    if (!IsWindowVisible( hwnd ) || GetParent( hwnd )) return TRUE;
    GetWindowRect( hwnd, &window );
    if (window.right - window.left <= 1 || window.bottom - window.top <= 1) return TRUE;
    GetClientRect( hwnd, &client );
    ClientToScreen( hwnd, &origin );
    GetWindowTextA( hwnd, title, sizeof(title) );
    GetClassNameA( hwnd, class, sizeof(class) );
    GetWindowThreadProcessId( hwnd, &pid );
    printf( "window %p pid %lu \"%s\" (%s): %s, DPI %u; window (%ld,%ld)-(%ld,%ld), client %ldx%ld at %ld,%ld%s%s\n",
            hwnd, pid, title, class, awareness_name( hwnd ), GetDpiForWindow( hwnd ), window.left, window.top,
            window.right, window.bottom, client.right, client.bottom, origin.x, origin.y,
            GetForegroundWindow() == hwnd ? ", foreground" : "", IsIconic( hwnd ) ? ", minimized" : "" );
    return TRUE;
}

static BOOL CALLBACK report_monitor( HMONITOR monitor, HDC hdc, RECT *rect, LPARAM param )
{
    MONITORINFOEXA info = {.cbSize = sizeof(info)};
    DEVMODEA mode = {.dmSize = sizeof(mode)}, reg = {.dmSize = sizeof(reg)};

    GetMonitorInfoA( monitor, (MONITORINFO *)&info );
    EnumDisplaySettingsA( info.szDevice, ENUM_CURRENT_SETTINGS, &mode );
    EnumDisplaySettingsA( info.szDevice, ENUM_REGISTRY_SETTINGS, &reg );
    printf( "%s: monitor (%ld,%ld)-(%ld,%ld), current mode %lux%lu, desktop mode %lux%lu\n", info.szDevice,
            info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right, info.rcMonitor.bottom,
            mode.dmPelsWidth, mode.dmPelsHeight, reg.dmPelsWidth, reg.dmPelsHeight );
    return TRUE;
}

int main( void )
{
    /* Per-monitor aware: rectangles in the monitor's real pixels, nothing virtualized. */
    SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    printf( "system DPI %u\n", GetDpiForSystem() );
    EnumDisplayMonitors( NULL, NULL, report_monitor, 0 );
    EnumWindows( report_window, 0 );
    return 0;
}
