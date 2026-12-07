/* A window that draws its own frame, as many desktop apps do (ribbon toolbars, apps with their
 * own title bar), to see how Wine's Mac driver shows it and how Mac window tools (Rectangle, the
 * green button's tiles) treat it (docs/findings.md #83). Mac-side, read the window and resize it
 * with tests/mac/ax-window.swift, and drag its edge with tests/mac/drag-pid.swift; Windows-side,
 * hold logs every move and size.
 *
 * Usage: own-frame.exe [standard|popup|nccalc|border] [check|hold|hold-maximized] [default-minmax]
 *                      [region|shape] [hit-client] [no-sizing] [layered] [unaware]
 *                      [monitor-minmax] [strip] [second] [elsewhere] [mode] [enter-maximize]
 *   standard        WS_OVERLAPPEDWINDOW: Wine gives it a Mac title bar (the control)
 *   popup           no caption, a sizing border, its own title strip (WS_POPUP | WS_THICKFRAME)
 *   nccalc          caption styles, but the app takes the whole window as client area
 *                   (WM_NCCALCSIZE) and draws its own frame, as ribbon libraries do
 *   border          caption styles; the app takes all but the sizing border as client area
 *   check           maximize, compare the window's rect on the Windows side with the area Windows
 *                   maximizes it over (the work area; the whole monitor for a window without a
 *                   caption or a maximize box, and for monitor-minmax), print PASS or FAIL and
 *                   exit with 0 or 1 (the default). Where Windows' own maximize hangs the
 *                   sizing border past the area's edges, it expects that too, so for what the
 *                   Mac shows, use hold and ax-window
 *   hold            stay open and log every move and size, the size/move loop's start and end, and
 *                   when it is activated or deactivated:
 *                   try a window tool on it, or run
 *                   tests/mac/ax-window from a Mac terminal
 *   hold-maximized  the same, starting maximized
 *   default-minmax  leave WM_GETMINMAXINFO to Windows. Without it, the own-frame kinds answer as
 *                   apps that draw their own frame usually do: the work area, relative to the
 *                   monitor. Windows maximizes a captionless popup over the whole monitor, so
 *                   popup with default-minmax is expected to cover the menu bar and the Dock.
 *                   nccalc default-minmax is the frame of Enterprise Architect, for one: its
 *                   sizing border hangs past the work area when it is maximized
 *   region          give the window a region while it isn't maximized: one rectangle a pixel
 *                   larger than the window, set again on every size change, and none while it is
 *                   maximized, as some ribbon libraries do. It changes nothing on screen, but Wine
 *                   counted any region as a shape and wouldn't let macOS resize a shaped window.
 *   shape           a region that does change the outline (an ellipse): the window is shaped, and
 *                   window tools are expected not to resize it
 *   hit-client      answer WM_NCHITTEST with HTCLIENT everywhere, keeping WS_THICKFRAME (for the
 *                   shadow and snapping), as CEF, Qt and launchers do. Windows resizes such a
 *                   window from no edge, so a drag at its edge is expected to resize nothing
 *   no-sizing       popup only: no WS_THICKFRAME, so nothing may resize the window
 *   monitor-minmax  answer WM_GETMINMAXINFO with the whole monitor, as games maximizing for borderless
 *                   fullscreen do: the window is expected to cover the menu bar and the Dock
 *   strip           standard only: take WS_CAPTION and WS_THICKFRAME away after creating the window,
 *                   keeping WS_MAXIMIZEBOX, as games do for borderless fullscreen. Windows maximizes
 *                   it over the whole monitor
 *   layered         a layered window (WS_EX_LAYERED, opaque): Wine draws no frame for it either
 *   unaware         stay DPI unaware: Windows scales the window, and its region, from 96 DPI,
 *                   which in Retina mode is half the Mac window's pixels
 *   second          also open a plain window in front, so a window tool (ax-window sets every
 *                   window's frame) arranges the first one while it is in the background
 *   elsewhere       create the window on a display other than the main one, so with
 *                   hold-maximized it starts maximized there
 *   mode            hold only: 3 s after it is shown, change the display mode to a smaller one, as
 *                   a game does, and 3 s later back; logs each display change and whether the
 *                   window is still maximized, which it is expected to stay
 *   enter-maximize  hold only: maximize the window when a move or size starts (WM_ENTERSIZEMOVE),
 *                   as an app that keeps its own placement may; a window tool's frame then
 *                   mustn't restore it, as it wasn't maximized when the frame changed
 *
 * Build: toolchains/llvm-mingw/bin/x86_64-w64-mingw32-clang -Os -o own-frame.exe tests/win/own-frame.c -luser32 -lgdi32 */
#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <windowsx.h>

enum frame { STANDARD, POPUP, NCCALC, BORDER };

static enum frame frame = POPUP;
static BOOL hold, second, start_maximized, default_minmax, region, shape, hit_client, no_sizing, layered, unaware, monitor_minmax, strip,
            elsewhere, mode, enter_maximize;
static int step, result = 2;
static char last[512];

static const char *frame_name( void )
{
    return frame == STANDARD ? "standard" : frame == POPUP ? "popup" : frame == NCCALC ? "nccalc" : "border";
}

static int scaled( HWND hwnd, int value )
{
    return MulDiv( value, GetDpiForWindow( hwnd ), 96 );
}

static int caption( HWND hwnd )
{
    return frame == STANDARD ? 0 : scaled( hwnd, 32 );
}

static void monitor_rects( HWND hwnd, RECT *work, RECT *monitor )
{
    MONITORINFO info = {.cbSize = sizeof(info)};

    GetMonitorInfoW( MonitorFromWindow( hwnd, MONITOR_DEFAULTTONEAREST ), &info );
    *work = info.rcWork;
    *monitor = info.rcMonitor;
}

/* What the user sees of the window. The own-frame kinds take the whole window as client area, so
 * all of it. The standard frame loses its sizing border, which Windows hangs off the work area
 * when it maximizes; its caption stays. */
static RECT visible_rect( HWND hwnd )
{
    RECT win, border = {0};
    DWORD style = GetWindowLongW( hwnd, GWL_STYLE ) & ~WS_CAPTION;

    GetWindowRect( hwnd, &win );
    if (frame != STANDARD) return win;
    AdjustWindowRectExForDpi( &border, style, FALSE, 0, GetDpiForWindow( hwnd ) );
    win.left -= border.left;
    win.top -= border.top;
    win.right -= border.right;
    win.bottom -= border.bottom;
    return win;
}

static void describe( HWND hwnd, const char *event )
{
    RECT vis = visible_rect( hwnd ), work, mon;

    monitor_rects( hwnd, &work, &mon );
    snprintf( last, sizeof(last),
              "%s: visible %ld,%ld %ldx%ld; work area %ld,%ld %ldx%ld; monitor %ld,%ld %ldx%ld; %u dpi%s",
              event, vis.left, vis.top, vis.right - vis.left, vis.bottom - vis.top, work.left, work.top,
              work.right - work.left, work.bottom - work.top, mon.left, mon.top, mon.right - mon.left,
              mon.bottom - mon.top, GetDpiForWindow( hwnd ), IsZoomed( hwnd ) ? "; maximized" : "" );
    if (hold)
    {
        printf( "%s\n", last );
        fflush( stdout );
    }
    InvalidateRect( hwnd, NULL, TRUE );
}

/* Whether Windows maximizes the window over the whole monitor rather than the work area: a window
 * without a caption or a maximize box, unless the app answers WM_GETMINMAXINFO itself */
static BOOL over_monitor( HWND hwnd )
{
    DWORD style = GetWindowLongW( hwnd, GWL_STYLE );

    if (monitor_minmax) return TRUE;
    if (frame != STANDARD && frame != BORDER && !default_minmax) return FALSE; /* the work area */
    return !(style & WS_MAXIMIZEBOX) || (style & WS_CAPTION) != WS_CAPTION;
}

static int verdict( HWND hwnd )
{
    RECT vis = visible_rect( hwnd ), work, mon, area;
    BOOL monitor = over_monitor( hwnd );
    long left, top, right, bottom;

    monitor_rects( hwnd, &work, &mon );
    area = monitor ? mon : work;
    /* Windows' own maximize hangs the sizing border past the area; visible_rect takes it off the
     * standard frame, and the other kinds are all window */
    if (frame != STANDARD && !monitor_minmax && (frame == BORDER || default_minmax))
    {
        RECT border = {0};

        AdjustWindowRectExForDpi( &border, GetWindowLongW( hwnd, GWL_STYLE ) & ~WS_CAPTION, FALSE, 0,
                                  GetDpiForWindow( hwnd ) );
        area.left += border.left;
        area.top += border.top;
        area.right += border.right;
        area.bottom += border.bottom;
    }
    describe( hwnd, "maximized" );
    printf( "%s %s\n", frame_name(), last );
    if (!IsZoomed( hwnd ))
    {
        printf( "FAIL: the window did not maximize\n" );
        return 1;
    }
    left = vis.left - area.left;
    top = vis.top - area.top;
    right = vis.right - area.right;
    bottom = vis.bottom - area.bottom;
    if (!left && !top && !right && !bottom)
    {
        printf( "PASS: it fills the %s exactly\n", monitor ? "monitor" : "work area" );
        return 0;
    }
    printf( "FAIL: its edges are off the %s's by left %+ld, top %+ld, right %+ld, bottom %+ld px\n",
            monitor ? "monitor" : "work area", left, top, right, bottom );
    return 1;
}

/* As a game does while its window is maximized: a smaller mode, and later the one from the
 * registry again. Hadron emulates modes, so the Mac's displays don't change. */
static void change_mode( HWND hwnd )
{
    static int changes;
    DEVMODEW current = {.dmSize = sizeof(current)}, mode = {.dmSize = sizeof(mode)};
    LONG ret;
    DWORD i;

    if (changes++)
    {
        KillTimer( hwnd, 2 );
        ret = ChangeDisplaySettingsW( NULL, 0 );
        printf( "mode back from the registry: %ld\n", ret );
        fflush( stdout );
        return;
    }
    EnumDisplaySettingsW( NULL, ENUM_CURRENT_SETTINGS, &current );
    for (i = 0; EnumDisplaySettingsW( NULL, i, &mode ); i++)
        if (mode.dmPelsWidth < current.dmPelsWidth && mode.dmPelsHeight < current.dmPelsHeight)
            break;
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
    ret = ChangeDisplaySettingsW( &mode, CDS_FULLSCREEN );
    printf( "mode %lux%lu from %lux%lu: %ld\n", mode.dmPelsWidth, mode.dmPelsHeight,
            current.dmPelsWidth, current.dmPelsHeight, ret );
    fflush( stdout );
}

/* Where to create the window: on the main display, or on the first other one */
static POINT origin( UINT dpi )
{
    POINT pt = {MulDiv( 120, dpi, 96 ), MulDiv( 120, dpi, 96 )};
    MONITORINFO info = {.cbSize = sizeof(info)};
    POINT probe;

    if (!elsewhere) return pt;
    for (probe.x = GetSystemMetrics( SM_XVIRTUALSCREEN );
         probe.x < GetSystemMetrics( SM_XVIRTUALSCREEN ) + GetSystemMetrics( SM_CXVIRTUALSCREEN );
         probe.x += 64)
        for (probe.y = GetSystemMetrics( SM_YVIRTUALSCREEN );
             probe.y < GetSystemMetrics( SM_YVIRTUALSCREEN ) + GetSystemMetrics( SM_CYVIRTUALSCREEN );
             probe.y += 64)
        {
            HMONITOR monitor = MonitorFromPoint( probe, MONITOR_DEFAULTTONULL );

            if (monitor && GetMonitorInfoW( monitor, &info ) && !(info.dwFlags & MONITORINFOF_PRIMARY))
            {
                pt.x = info.rcWork.left + MulDiv( 60, dpi, 96 );
                pt.y = info.rcWork.top + MulDiv( 60, dpi, 96 );
                return pt;
            }
        }
    fprintf( stderr, "elsewhere: there is no display other than the main one\n" );
    exit( 2 );
}

static LRESULT hit_test( HWND hwnd, LPARAM lp )
{
    POINT pt = {GET_X_LPARAM( lp ), GET_Y_LPARAM( lp )};
    RECT win;
    int b = scaled( hwnd, 6 );
    BOOL l, r, t, d;

    GetWindowRect( hwnd, &win );
    if (!IsZoomed( hwnd ))
    {
        l = pt.x < win.left + b;
        r = pt.x >= win.right - b;
        t = pt.y < win.top + b;
        d = pt.y >= win.bottom - b;
        if (t && l) return HTTOPLEFT;
        if (t && r) return HTTOPRIGHT;
        if (d && l) return HTBOTTOMLEFT;
        if (d && r) return HTBOTTOMRIGHT;
        if (l) return HTLEFT;
        if (r) return HTRIGHT;
        if (t) return HTTOP;
        if (d) return HTBOTTOM;
    }
    return pt.y < win.top + caption( hwnd ) ? HTCAPTION : HTCLIENT;
}

static void paint( HWND hwnd )
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint( hwnd, &ps );
    RECT rc, strip, body;
    HBRUSH brush;
    HFONT font, old;
    char title[128];

    GetClientRect( hwnd, &rc );
    strip = body = rc;
    strip.bottom = body.top = caption( hwnd );
    FillRect( dc, &body, GetSysColorBrush( COLOR_WINDOW ) );
    font = CreateFontW( -scaled( hwnd, 13 ), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                        CLEARTYPE_QUALITY, 0, L"Tahoma" );
    old = SelectObject( dc, font );
    SetBkMode( dc, TRANSPARENT );
    if (strip.bottom > strip.top)
    {
        brush = CreateSolidBrush( RGB( 0x3d, 0x6f, 0xa8 ) );
        FillRect( dc, &strip, brush );
        DeleteObject( brush );
        snprintf( title, sizeof(title), "own-frame (%s): drag here; double-click to maximize", frame_name() );
        strip.left += scaled( hwnd, 10 );
        SetTextColor( dc, RGB( 0xff, 0xff, 0xff ) );
        DrawTextA( dc, title, -1, &strip, DT_SINGLELINE | DT_VCENTER );
    }
    InflateRect( &body, -scaled( hwnd, 10 ), -scaled( hwnd, 10 ) );
    SetTextColor( dc, GetSysColor( COLOR_WINDOWTEXT ) );
    DrawTextA( dc, last, -1, &body, DT_WORDBREAK );
    SelectObject( dc, old );
    DeleteObject( font );
    EndPaint( hwnd, &ps );
}

static LRESULT CALLBACK window_proc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_NCCALCSIZE:
        if (frame == BORDER && wp)
        {
            RECT *r = &((NCCALCSIZE_PARAMS *)lp)->rgrc[0], border = {0};

            AdjustWindowRectExForDpi( &border, GetWindowLongW( hwnd, GWL_STYLE ) & ~WS_CAPTION, FALSE, 0,
                                      GetDpiForWindow( hwnd ) );
            r->left -= border.left;
            r->top -= border.top;
            r->right -= border.right;
            r->bottom -= border.bottom;
            return 0; /* all but the sizing border is client area */
        }
        if (frame != STANDARD && wp) return 0; /* the whole window is client area */
        break;
    case WM_NCHITTEST:
        if (frame != STANDARD) return hit_client ? HTCLIENT : hit_test( hwnd, lp );
        break;
    case WM_GETMINMAXINFO:
        if (monitor_minmax)
        {
            MINMAXINFO *info = (MINMAXINFO *)lp;
            RECT work, mon;

            monitor_rects( hwnd, &work, &mon );
            info->ptMaxPosition.x = info->ptMaxPosition.y = 0;
            info->ptMaxSize.x = mon.right - mon.left;
            info->ptMaxSize.y = mon.bottom - mon.top;
            return 0;
        }
        if (frame != STANDARD && frame != BORDER && !default_minmax)
        {
            MINMAXINFO *info = (MINMAXINFO *)lp;
            RECT work, mon;

            monitor_rects( hwnd, &work, &mon );
            info->ptMaxPosition.x = work.left - mon.left;
            info->ptMaxPosition.y = work.top - mon.top;
            info->ptMaxSize.x = work.right - work.left;
            info->ptMaxSize.y = work.bottom - work.top;
            return 0;
        }
        break;
    case WM_WINDOWPOSCHANGED:
        describe( hwnd, "moved or sized" );
        break;
    case WM_ENTERSIZEMOVE:
    case WM_EXITSIZEMOVE:
        /* a move or size from the Mac side (a window tool) comes between these, as a drag does */
        if (hold)
        {
            printf( "%s\n", msg == WM_ENTERSIZEMOVE ? "enter size/move" : "exit size/move" );
            fflush( stdout );
        }
        if (hold && enter_maximize && msg == WM_ENTERSIZEMOVE && !IsZoomed( hwnd ))
            ShowWindow( hwnd, SW_MAXIMIZE );
        break;
    case WM_ACTIVATE:
        /* a window tool arranging a window in the background mustn't activate it */
        if (hold)
        {
            char title[64];

            GetWindowTextA( hwnd, title, sizeof(title) );
            printf( "%s %s\n", LOWORD( wp ) == WA_INACTIVE ? "deactivated" : "activated", title );
            fflush( stdout );
        }
        break;
    case WM_SIZE:
        if (region)
        {
            static int width, height;
            RECT rect;

            GetWindowRect( hwnd, &rect );
            if (IsZoomed( hwnd ))
            {
                if (width || height) SetWindowRgn( hwnd, NULL, TRUE );
                width = height = 0;
            }
            else if (rect.right - rect.left != width || rect.bottom - rect.top != height)
            {
                width = rect.right - rect.left;
                height = rect.bottom - rect.top;
                SetWindowRgn( hwnd, CreateRectRgn( 0, 0, width + 1, height + 1 ), TRUE );
            }
        }
        break;
    case WM_PAINT:
        paint( hwnd );
        return 0;
    case WM_DISPLAYCHANGE:
        if (hold)
        {
            printf( "display changed to %ux%u; %s\n", LOWORD( lp ), HIWORD( lp ),
                    IsZoomed( hwnd ) ? "maximized" : "not maximized" );
            fflush( stdout );
        }
        break;
    case WM_TIMER:
        if (wp == 2)
        {
            change_mode( hwnd );
            return 0;
        }
        if (step++ == 0) ShowWindow( hwnd, SW_MAXIMIZE );
        else
        {
            KillTimer( hwnd, 1 );
            result = verdict( hwnd );
            if (!hold) DestroyWindow( hwnd );
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage( result );
        return 0;
    }
    return DefWindowProcW( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    static const WCHAR class_name[] = L"own-frame";
    WNDCLASSW wc = {0};
    DWORD style;
    UINT dpi;
    POINT at;
    HWND hwnd;
    MSG msg;
    int i;

    for (i = 1; i < argc; i++)
    {
        if (!strcmp( argv[i], "standard" )) frame = STANDARD;
        else if (!strcmp( argv[i], "popup" )) frame = POPUP;
        else if (!strcmp( argv[i], "nccalc" )) frame = NCCALC;
        else if (!strcmp( argv[i], "border" )) frame = BORDER;
        else if (!strcmp( argv[i], "hold" )) hold = TRUE;
        else if (!strcmp( argv[i], "hold-maximized" )) hold = start_maximized = TRUE;
        else if (!strcmp( argv[i], "check" )) hold = FALSE;
        else if (!strcmp( argv[i], "default-minmax" )) default_minmax = TRUE;
        else if (!strcmp( argv[i], "region" )) region = TRUE;
        else if (!strcmp( argv[i], "shape" )) shape = TRUE;
        else if (!strcmp( argv[i], "hit-client" )) hit_client = TRUE;
        else if (!strcmp( argv[i], "no-sizing" )) no_sizing = TRUE;
        else if (!strcmp( argv[i], "layered" )) layered = TRUE;
        else if (!strcmp( argv[i], "unaware" )) unaware = TRUE;
        else if (!strcmp( argv[i], "monitor-minmax" )) monitor_minmax = TRUE;
        else if (!strcmp( argv[i], "strip" )) strip = TRUE;
        else if (!strcmp( argv[i], "second" )) second = TRUE;
        else if (!strcmp( argv[i], "elsewhere" )) elsewhere = TRUE;
        else if (!strcmp( argv[i], "enter-maximize" )) enter_maximize = TRUE;
        else if (!strcmp( argv[i], "mode" )) mode = TRUE;
        else
        {
            fprintf( stderr, "usage: own-frame.exe [standard|popup|nccalc|border] [check|hold|hold-maximized] "
                             "[default-minmax] [region|shape] [hit-client] [no-sizing] [layered] [unaware] "
                             "[monitor-minmax] [strip] [second] [elsewhere] [mode] "
                             "[enter-maximize]\n" );
            return 2;
        }
    }

    if (!unaware) SetProcessDpiAwarenessContext( DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 );
    dpi = GetDpiForSystem();
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW( NULL );
    wc.hCursor = LoadCursorW( NULL, (LPCWSTR)IDC_ARROW );
    wc.lpszClassName = class_name;
    RegisterClassW( &wc );
    at = origin( dpi );

    style = frame == POPUP ? WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX
                           : WS_OVERLAPPEDWINDOW;
    if (no_sizing) style &= ~WS_THICKFRAME;
    hwnd = CreateWindowExW( layered ? WS_EX_LAYERED : 0, class_name, frame == STANDARD ? L"own-frame (standard)"
                                         : frame == POPUP    ? L"own-frame (popup)"
                                         : frame == NCCALC   ? L"own-frame (nccalc)"
                                                             : L"own-frame (border)",
                            style, at.x, at.y, MulDiv( 900, dpi, 96 ),
                            MulDiv( 600, dpi, 96 ), NULL, NULL, wc.hInstance, NULL );
    if (!hwnd)
    {
        fprintf( stderr, "CreateWindowEx failed: %lu\n", GetLastError() );
        return 2;
    }
    if (layered) SetLayeredWindowAttributes( hwnd, 0, 255, LWA_ALPHA );
    if (strip)
    {
        SetWindowLongW( hwnd, GWL_STYLE, GetWindowLongW( hwnd, GWL_STYLE ) & ~(WS_CAPTION | WS_THICKFRAME) );
        SetWindowPos( hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED );
    }
    if (shape)
    {
        RECT rect;

        GetWindowRect( hwnd, &rect );
        SetWindowRgn( hwnd, CreateEllipticRgn( 0, 0, rect.right - rect.left, rect.bottom - rect.top ), FALSE );
    }
    ShowWindow( hwnd, start_maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL );
    UpdateWindow( hwnd );
    if (second)
    {
        HWND front = CreateWindowExW( 0, class_name, L"own-frame second", WS_OVERLAPPEDWINDOW, MulDiv( 300, dpi, 96 ),
                                      MulDiv( 300, dpi, 96 ), MulDiv( 500, dpi, 96 ), MulDiv( 300, dpi, 96 ),
                                      NULL, NULL, wc.hInstance, NULL );
        if (front) ShowWindow( front, SW_SHOWNORMAL );
    }
    if (hold) printf( "own-frame (%s): close the window to end\n", frame_name() );
    else SetTimer( hwnd, 1, 700, NULL );
    if (hold && mode) SetTimer( hwnd, 2, 3000, NULL );

    while (GetMessageW( &msg, NULL, 0, 0 ) > 0)
    {
        TranslateMessage( &msg );
        DispatchMessageW( &msg );
    }
    return (int)msg.wParam;
}
