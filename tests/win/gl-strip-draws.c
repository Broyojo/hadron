/* Many small indexed triangle strips from client arrays, as Z (issue #231) draws its frames:
 * each quad is glBindTexture + glDrawElements(GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, pointer),
 * with primitive restart off (fixed-function GL has none). Reports frames per second.
 * Usage: gl-strip-draws.exe [draws per frame] [seconds] [log file|-] [ushort|uint|ubyte] [idle seconds]
 * idle seconds: after the run, glFinish and stay alive without drawing, to measure memory then.
 * Build: i686-w64-mingw32-clang -O2 gl-strip-draws.c -o gl-strip-draws.exe -lopengl32 -lgdi32 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <GL/gl.h>

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcA( hwnd, msg, wp, lp );
}

int main( int argc, char **argv )
{
    int draws = argc > 1 ? atoi( argv[1] ) : 2700;
    double seconds = argc > 2 ? atof( argv[2] ) : 10;
    const char *type = argc > 4 ? argv[4] : "ushort";
    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, LoadCursorA( NULL, (LPCSTR)IDC_ARROW ), NULL,
                     NULL, "glstripdraws" };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                  PFD_TYPE_RGBA, 32, 0, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 24 };
    unsigned short idx16[4] = { 0, 1, 2, 3 };
    unsigned int idx32[4] = { 0, 1, 2, 3 };
    unsigned char idx8[4] = { 0, 1, 2, 3 };
    GLfloat verts[8], uv[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
    GLuint tex[16];
    DWORD start, last, frames = 0, total = 0;
    HWND hwnd;
    HDC dc;
    MSG msg;

    if (argc > 3 && strcmp( argv[3], "-" ) && !freopen( argv[3], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    hwnd = CreateWindowExA( 0, "glstripdraws", "gl-strip-draws", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 800, 600,
                            NULL, NULL, wc.hInstance, NULL );
    dc = GetDC( hwnd );
    SetPixelFormat( dc, ChoosePixelFormat( dc, &pfd ), &pfd );
    wglMakeCurrent( dc, wglCreateContext( dc ) );
    printf( "%s, %d draws a frame, %s indices\n", (const char *)glGetString( GL_RENDERER ), draws, type );

    glGenTextures( 16, tex );
    for (int i = 0; i < 16; i++)
    {
        unsigned int pixels[16];
        for (int p = 0; p < 16; p++) pixels[p] = 0xff000000 | (i * 0x0f0f0f) | (p & 1 ? 0x404040 : 0);
        glBindTexture( GL_TEXTURE_2D, tex[i] );
        glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST );
        glTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST );
        glTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels );
    }
    glEnable( GL_TEXTURE_2D );
    glEnableClientState( GL_VERTEX_ARRAY );
    glEnableClientState( GL_TEXTURE_COORD_ARRAY );
    glVertexPointer( 2, GL_FLOAT, 0, verts );
    glTexCoordPointer( 2, GL_FLOAT, 0, uv );

    start = last = GetTickCount();
    while (GetTickCount() - start < seconds * 1000)
    {
        while (PeekMessageA( &msg, NULL, 0, 0, PM_REMOVE )) DispatchMessageA( &msg );
        glClearColor( 0.1f, 0.1f, 0.2f, 1 );
        glClear( GL_COLOR_BUFFER_BIT );
        for (int i = 0; i < draws; i++)
        {
            float x = -1 + 2.0f * (i % 60) / 60, y = -1 + 2.0f * (i / 60 % 45) / 45, w = 2.0f / 60, h = 2.0f / 45;
            verts[0] = x; verts[1] = y; verts[2] = x + w; verts[3] = y;
            verts[4] = x; verts[5] = y + h; verts[6] = x + w; verts[7] = y + h;
            glBindTexture( GL_TEXTURE_2D, tex[i % 16] );
            if (!strcmp( type, "uint" )) glDrawElements( GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_INT, idx32 );
            else if (!strcmp( type, "ubyte" )) glDrawElements( GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_BYTE, idx8 );
            else glDrawElements( GL_TRIANGLE_STRIP, 4, GL_UNSIGNED_SHORT, idx16 );
        }
        SwapBuffers( dc );
        frames++;
        total++;
        if (GetTickCount() - last >= 2000)
        {
            printf( "%5lu ms: %.1f fps\n", GetTickCount() - start, frames * 1000.0 / (GetTickCount() - last) );
            frames = 0;
            last = GetTickCount();
        }
    }
    printf( "average %.1f fps (glGetError %#x)\n", total * 1000.0 / (GetTickCount() - start), glGetError() );
    if (argc > 5)
    {
        glFinish();
        printf( "idle for %s s\n", argv[5] );
        Sleep( atof( argv[5] ) * 1000 );
    }
    return 0;
}
