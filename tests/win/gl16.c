/* 16-bit OpenGL pixel formats: Half-Life (GoldSrc) asks for one first. For every 5/6/5 and
 * 5/5/5/1 window format, make a context, clear to magenta and read the buffer drawn to; an
 * incomplete surface reads back black or fails. Prints one line per format and a summary,
 * to the file given as the first argument if there is one.
 * Build: x86_64-w64-mingw32-clang -O1 gl16.c -o gl16.exe -lopengl32 -lgdi32 */
#include <stdio.h>
#include <windows.h>
#include <GL/gl.h>

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static int try_format( HINSTANCE inst, int format, const PIXELFORMATDESCRIPTOR *pfd )
{
    HWND hwnd = CreateWindowA( "gl16", "Hadron 16-bit OpenGL test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               100, 100, 320, 240, NULL, NULL, inst, NULL );
    HDC dc = GetDC( hwnd );
    unsigned char px[4] = {0};
    HGLRC ctx;
    GLenum err;
    int ok;

    if (!SetPixelFormat( dc, format, pfd ))
    {
        printf( "format %d: SetPixelFormat failed %lu\n", format, GetLastError() );
        DestroyWindow( hwnd );
        return 0;
    }
    if (!(ctx = wglCreateContext( dc )) || !wglMakeCurrent( dc, ctx ))
    {
        printf( "format %d: no context %lu\n", format, GetLastError() );
        DestroyWindow( hwnd );
        return 0;
    }
    glViewport( 0, 0, 320, 240 );
    glClearColor( 1.0f, 0.0f, 1.0f, 1.0f );
    glClear( GL_COLOR_BUFFER_BIT );
    glReadBuffer( (pfd->dwFlags & PFD_DOUBLEBUFFER) ? GL_BACK : GL_FRONT );
    glReadPixels( 10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px );
    err = glGetError();
    ok = !err && px[0] > 200 && px[1] < 50 && px[2] > 200;
    printf( "format %d: %u/%u/%u/%u %s %s, read %u,%u,%u error %#x: %s\n", format, pfd->cRedBits,
            pfd->cGreenBits, pfd->cBlueBits, pfd->cAlphaBits,
            (pfd->dwFlags & PFD_GENERIC_FORMAT) ? "generic" : "accelerated",
            (pfd->dwFlags & PFD_DOUBLEBUFFER) ? "double" : "single",
            px[0], px[1], px[2], err, ok ? "ok" : "WRONG" );
    SwapBuffers( dc );
    wglMakeCurrent( NULL, NULL );
    wglDeleteContext( ctx );
    ReleaseDC( hwnd, dc );
    DestroyWindow( hwnd );
    return ok ? 1 : -1;
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, NULL, NULL, NULL, "gl16" };
    PIXELFORMATDESCRIPTOR pfd;
    int count, i, tried = 0, good = 0, bad = 0, r;
    HWND probe;
    HDC dc;

    if (argc > 1 && !freopen( argv[1], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    probe = CreateWindowA( "gl16", "probe", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, NULL, NULL, wc.hInstance, NULL );
    dc = GetDC( probe );
    count = DescribePixelFormat( dc, 1, sizeof(pfd), &pfd );
    for (i = 1; i <= count; i++)
    {
        DescribePixelFormat( dc, i, sizeof(pfd), &pfd );
        if (!(pfd.dwFlags & PFD_DRAW_TO_WINDOW) || !(pfd.dwFlags & PFD_SUPPORT_OPENGL)) continue;
        if (pfd.iPixelType != PFD_TYPE_RGBA || pfd.cColorBits != 16) continue;
        tried++;
        r = try_format( wc.hInstance, i, &pfd );
        if (r > 0) good++; else bad++;
    }
    /* A format that makes no context counts as wrong: the test exercises nothing on it. */
    printf( "%d formats, %d 16-bit window formats: %d ok, %d wrong or unusable\n", count, tried, good, bad );
    return bad ? 1 : 0;
}
