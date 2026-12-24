/* OpenGL in a window of a given size and style: clears to green with a red triangle, so a black
 * window shows that nothing was presented. A captioned window whose client area is the size of
 * the screen puts its caption above the screen, as games do that start "windowed" at the
 * desktop's resolution. "grow" does what SDL does in Half-Life: a 640x480 captioned window with
 * its client area at the top left, which Cocoa moves below the menu bar, sized after a second to
 * the size given; at the screen's size it went black, as winemac's menu bar hiding looped.
 *
 * Usage: gl-window-sizes.exe [caption|popup|grow] [width] [height] [seconds] [x y]
 *        width and height are the client area's (default 1280x720), 0 means the screen's;
 *        the window is centred unless x and y are given.
 * Build: i686-w64-mingw32-clang -O2 gl-window-sizes.c -o gl-window-sizes.exe -lopengl32 -lgdi32
 *
 * Copyright 2026 David Andrews */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <GL/gl.h>

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    if (msg == WM_DESTROY) PostQuitMessage( 0 );
    if (msg == WM_GETMINMAXINFO)
    {
        /* as SDL does: no limit from the screen's size, so the client area can cover it */
        MINMAXINFO *info = (MINMAXINFO *)lp;
        info->ptMaxTrackSize.x = info->ptMaxTrackSize.y = 16384;
        return 0;
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static void print_rects( HWND hwnd, double t )
{
    RECT win, client;
    GetWindowRect( hwnd, &win );
    GetClientRect( hwnd, &client );
    printf( "%.1f s: window (%ld,%ld)-(%ld,%ld), client %ldx%ld\n", t, win.left, win.top, win.right,
            win.bottom, client.right, client.bottom );
}

int main( int argc, char **argv )
{
    BOOL popup = argc > 1 && !strcmp( argv[1], "popup" );
    BOOL grow = argc > 1 && !strcmp( argv[1], "grow" );
    int screen_w = GetSystemMetrics( SM_CXSCREEN ), screen_h = GetSystemMetrics( SM_CYSCREEN );
    int width = argc > 2 ? atoi( argv[2] ) : 1280, height = argc > 3 ? atoi( argv[3] ) : 720;
    double seconds = argc > 4 ? atof( argv[4] ) : 10.0, next_print = 0;
    DWORD style = popup ? WS_POPUP | WS_VISIBLE : WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ), NULL, NULL, "glwinsizes" };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    LARGE_INTEGER freq, start, t;
    unsigned frames = 0;
    RECT rect;
    RECT first = { 0, 0, 640, 480 };
    int format, x, y;
    HGLRC ctx;
    HWND hwnd;
    HDC dc;
    MSG msg;

    setvbuf( stdout, NULL, _IONBF, 0 );
    if (!width) width = screen_w;
    if (!height) height = screen_h;
    SetRect( &rect, 0, 0, width, height );
    AdjustWindowRect( &rect, style, FALSE );
    x = argc > 6 ? atoi( argv[5] ) : (screen_w - width) / 2 + rect.left;
    y = argc > 6 ? atoi( argv[6] ) : (screen_h - height) / 2 + rect.top;
    printf( "screen %dx%d, %s window, client %dx%d at (%d,%d)\n", screen_w, screen_h,
            popup ? "popup" : grow ? "captioned, from 640x480," : "captioned", width, height, x, y );

    RegisterClassA( &wc );
    AdjustWindowRect( &first, style, FALSE );
    if (grow)
        hwnd = CreateWindowA( "glwinsizes", "Hadron OpenGL window sizes", style, first.left, first.top,
                              first.right - first.left, first.bottom - first.top, NULL, NULL, wc.hInstance, NULL );
    else
        hwnd = CreateWindowA( "glwinsizes", "Hadron OpenGL window sizes", style, x, y,
                              rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, wc.hInstance, NULL );
    if (!hwnd) { printf( "CreateWindow failed: %lu\n", GetLastError() ); return 1; }
    /* SDL sizes its window again after creating it, past what CreateWindow allows */
    if (!grow)
        SetWindowPos( hwnd, NULL, x, y, rect.right - rect.left, rect.bottom - rect.top,
                      SWP_NOZORDER | SWP_NOACTIVATE );
    dc = GetDC( hwnd );
    pfd.cDepthBits = 24;
    if (!(format = ChoosePixelFormat( dc, &pfd )) || !SetPixelFormat( dc, format, &pfd ))
    { printf( "no pixel format: %lu\n", GetLastError() ); return 1; }
    if (!(ctx = wglCreateContext( dc )) || !wglMakeCurrent( dc, ctx ))
    { printf( "no context: %lu\n", GetLastError() ); return 1; }
    printf( "pixel format %d, renderer: %s, version %s\n", format, glGetString( GL_RENDERER ),
            glGetString( GL_VERSION ) );

    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &start );
    for (;;)
    {
        RECT rc;
        double elapsed;

        while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE ))
        {
            if (msg.message == WM_QUIT) goto done;
            DispatchMessageA( &msg );
        }
        QueryPerformanceCounter( &t );
        elapsed = (double)(t.QuadPart - start.QuadPart) / freq.QuadPart;
        if (elapsed >= seconds) break;
        if (grow && elapsed >= 1)
        {
            SetWindowPos( hwnd, NULL, x, y, rect.right - rect.left, rect.bottom - rect.top,
                          SWP_NOZORDER | SWP_NOACTIVATE );
            grow = FALSE;
        }
        if (elapsed >= next_print)
        {
            print_rects( hwnd, elapsed );
            next_print += 2;
        }

        GetClientRect( hwnd, &rc );
        glViewport( 0, 0, rc.right, rc.bottom );
        glClearColor( 0.0f, 0.6f, 0.2f, 1.0f );
        glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );
        glLoadIdentity();
        glRotatef( (float)(elapsed * 90.0), 0, 0, 1 );
        glBegin( GL_TRIANGLES );
        glColor3f( 1, 0, 0 ); glVertex2f( 0, 0.8f );
        glColor3f( 1, 0, 0 ); glVertex2f( -0.7f, -0.6f );
        glColor3f( 1, 1, 0 ); glVertex2f( 0.7f, -0.6f );
        glEnd();
        SwapBuffers( dc );
        frames++;
    }
done:
    QueryPerformanceCounter( &t );
    printf( "%u frames in %.1f s, glGetError %#x\n", frames,
            (double)(t.QuadPart - start.QuadPart) / freq.QuadPart, glGetError() );
    wglMakeCurrent( NULL, NULL );
    wglDeleteContext( ctx );
    ReleaseDC( hwnd, dc );
    DestroyWindow( hwnd );
    return 0;
}
