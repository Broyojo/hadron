/* Switching an OpenGL game between a window and fullscreen the way SDL 2 does it (Ren'Py's Doki
 * Doki Literature Club, findings #147): each switch destroys the window and its context and makes
 * new ones, a captioned 800x600 window or a borderless popup the size of the monitor.
 * auto: switches every half second for the given number of switches, drawing a few frames in each,
 *       and logs the process's private bytes after each one (Wine reports 0 for now; the
 *       watchdog's .mem.log has the footprint), to see what a switch leaks.
 * key:  switches when F is pressed (a WM_KEYDOWN that wasn't a repeat), as Ren'Py does, for the
 *       given seconds, and logs every key message and GetAsyncKeyState(F) once a second: one press
 *       must make one switch.
 * The pixel format asked for has the given colour bits (32, 8 of them alpha; 16 asks for no alpha)
 * and a 24-bit depth buffer; the one chosen is logged.
 * Usage: gl-mode-toggle.exe [auto|key] [switches|seconds] [log file|-] [colour bits]
 * Build: i686-w64-mingw32-clang -O2 gl-mode-toggle.c -o gl-mode-toggle.exe -lgdi32 -lopengl32 -lpsapi */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <psapi.h>
#include <GL/gl.h>

static FILE *out;
static int color_bits = 32;
static BOOL want_toggle;
static unsigned keydowns, keyups, repeats;

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (lp & (1 << 30)) repeats++;
        else keydowns++;
        fprintf( out, "%lu keydown vk %#Ix lparam %#lx%s\n", GetTickCount(), wp, (unsigned long)lp, lp & (1 << 30) ? " (repeat)" : "" );
        if (wp == 'F' && !(lp & (1 << 30))) want_toggle = TRUE;
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        keyups++;
        fprintf( out, "%lu keyup vk %#Ix lparam %#lx\n", GetTickCount(), wp, (unsigned long)lp );
        return 0;
    case WM_CLOSE:
        PostQuitMessage( 0 );
        return 0;
    }
    return DefWindowProcA( hwnd, msg, wp, lp );
}

struct gl_window
{
    HWND hwnd;
    HDC dc;
    HGLRC ctx;
};

static BOOL open_window( struct gl_window *w, BOOL fullscreen )
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, color_bits };
    PIXELFORMATDESCRIPTOR chosen;
    static BOOL logged;
    int format, x = 100, y = 100, width = 800, height = 600;
    DWORD style = WS_OVERLAPPEDWINDOW | WS_VISIBLE;

    if (fullscreen)
    {
        style = WS_POPUP | WS_VISIBLE;
        x = y = 0;
        width = GetSystemMetrics( SM_CXSCREEN );
        height = GetSystemMetrics( SM_CYSCREEN );
    }
    w->hwnd = CreateWindowExA( fullscreen ? WS_EX_TOPMOST : 0, "gl-mode-toggle", "Hadron OpenGL mode toggle", style,
                               x, y, width, height, NULL, NULL, GetModuleHandleA( NULL ), NULL );
    if (!w->hwnd) { fprintf( out, "CreateWindow failed: %lu\n", GetLastError() ); return FALSE; }
    SetForegroundWindow( w->hwnd );
    SetFocus( w->hwnd );
    w->dc = GetDC( w->hwnd );
    pfd.cDepthBits = 24;
    pfd.cAlphaBits = color_bits >= 32 ? 8 : 0;
    if (!(format = ChoosePixelFormat( w->dc, &pfd )) || !SetPixelFormat( w->dc, format, &pfd ))
    { fprintf( out, "no pixel format: %lu\n", GetLastError() ); return FALSE; }
    if (!logged && DescribePixelFormat( w->dc, format, sizeof(chosen), &chosen ))
    {
        fprintf( out, "pixel format %d: colour %u (r%u g%u b%u a%u), depth %u, stencil %u\n", format, chosen.cColorBits,
                 chosen.cRedBits, chosen.cGreenBits, chosen.cBlueBits, chosen.cAlphaBits, chosen.cDepthBits, chosen.cStencilBits );
        logged = TRUE;
    }
    if (!(w->ctx = wglCreateContext( w->dc )) || !wglMakeCurrent( w->dc, w->ctx ))
    { fprintf( out, "no context: %lu\n", GetLastError() ); return FALSE; }
    return TRUE;
}

static void close_window( struct gl_window *w )
{
    wglMakeCurrent( NULL, NULL );
    wglDeleteContext( w->ctx );
    ReleaseDC( w->hwnd, w->dc );
    DestroyWindow( w->hwnd );
    memset( w, 0, sizeof(*w) );
}

static void draw( struct gl_window *w, unsigned frame )
{
    RECT rect;

    GetClientRect( w->hwnd, &rect );
    glViewport( 0, 0, rect.right, rect.bottom );
    glClearColor( (frame % 64) / 64.0f, 0.2f, 0.4f, 1.0f );
    glClear( GL_COLOR_BUFFER_BIT );
    glBegin( GL_TRIANGLES );
    glColor3f( 1, 0, 0 ); glVertex2f( -0.5f, -0.5f );
    glColor3f( 0, 1, 0 ); glVertex2f( 0.5f, -0.5f );
    glColor3f( 0, 0, 1 ); glVertex2f( 0.0f, 0.5f );
    glEnd();
    SwapBuffers( w->dc );
}

static BOOL pump(void)
{
    MSG msg;

    while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE ))
    {
        if (msg.message == WM_QUIT) return FALSE;
        TranslateMessage( &msg );
        DispatchMessageA( &msg );
    }
    return TRUE;
}

static SIZE_T private_bytes(void)
{
    PROCESS_MEMORY_COUNTERS_EX pmc = { sizeof(pmc) };

    GetProcessMemoryInfo( GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc) );
    return pmc.PrivateUsage;
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ), NULL, NULL, "gl-mode-toggle" };
    BOOL key_mode = argc > 1 && !strcmp( argv[1], "key" );
    double amount = argc > 2 ? atof( argv[2] ) : (key_mode ? 30 : 40);
    struct gl_window w = {0};
    BOOL fullscreen = FALSE;
    unsigned switches = 0, frame = 0;
    DWORD start, last_report;

    out = argc > 3 && strcmp( argv[3], "-" ) ? fopen( argv[3], "w" ) : stdout;
    if (argc > 4) color_bits = atoi( argv[4] );
    if (!out) return 1;
    setvbuf( out, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    if (!open_window( &w, fullscreen )) return 1;
    fprintf( out, "renderer: %s, version %s\n", glGetString( GL_RENDERER ), glGetString( GL_VERSION ) );
    fprintf( out, "start private %lu KB\n", (unsigned long)(private_bytes() / 1024) );

    start = last_report = GetTickCount();
    for (;;)
    {
        DWORD now = GetTickCount();

        if (!pump()) break;
        draw( &w, frame++ );

        if (key_mode)
        {
            if (now - start > amount * 1000) break;
            if (now - last_report >= 1000)
            {
                last_report = now;
                fprintf( out, "%lu F async %#x, switches %u, keydowns %u, repeats %u, keyups %u\n", now,
                         (unsigned short)GetAsyncKeyState( 'F' ), switches, keydowns, repeats, keyups );
            }
            if (!want_toggle) continue;
            want_toggle = FALSE;
        }
        else
        {
            if (switches >= amount) break;
            if (now - last_report < 500) continue;
            last_report = now;
        }

        close_window( &w );
        fullscreen = !fullscreen;
        if (!open_window( &w, fullscreen )) return 1;
        switches++;
        fprintf( out, "%lu switch %u to %s, private %lu KB\n", GetTickCount(), switches,
                 fullscreen ? "fullscreen" : "window", (unsigned long)(private_bytes() / 1024) );
    }

    fprintf( out, "done: %u switches, %u keydowns, %u repeats, %u keyups, private %lu KB\n",
             switches, keydowns, repeats, keyups, (unsigned long)(private_bytes() / 1024) );
    close_window( &w );
    return 0;
}
