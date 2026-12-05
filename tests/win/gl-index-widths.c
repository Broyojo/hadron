/* With primitive restart off, the largest 8- and 16-bit index (0xff, 0xffff) is an ordinary vertex.
 * Draws a triangle strip, a triangle fan and a line strip from client-memory indices through such a
 * vertex, with GL_UNSIGNED_BYTE, GL_UNSIGNED_SHORT and GL_UNSIGNED_INT, and reads back pixels the
 * shape must cover: "drawn" is right, "missing" means the index was taken for a restart. Also
 * draws the same from an index buffer object. Checks #231's index widening.
 * Usage: gl-index-widths.exe [log file|-]
 * Build: i686-w64-mingw32-clang -O2 gl-index-widths.c -o gl-index-widths.exe -lopengl32 -lgdi32 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <GL/gl.h>

#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STATIC_DRAW 0x88e4
typedef void (APIENTRY *PFNGLGENBUFFERS)( GLsizei, GLuint * );
typedef void (APIENTRY *PFNGLBINDBUFFER)( GLenum, GLuint );
typedef void (APIENTRY *PFNGLBUFFERDATA)( GLenum, ptrdiff_t, const void *, GLenum );

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static GLfloat verts[65537 * 2];
static int failures;

/* Puts vertex `top` at the top right, vertices 0 and 1 at the bottom left and bottom right; the
 * rest far off screen, so only a primitive that uses `top` covers the top right quarter. */
static void place( unsigned top )
{
    for (unsigned i = 0; i < 65537; i++) { verts[2 * i] = 10; verts[2 * i + 1] = 10; }
    verts[0] = -1; verts[1] = -1;
    verts[2] = 1; verts[3] = -1;
    verts[2 * top] = 1; verts[2 * top + 1] = 1;
}

static void check( const char *what, GLenum mode, GLenum type, const void *indices, GLsizei count, int line )
{
    unsigned char px[4];
    glClear( GL_COLOR_BUFFER_BIT );
    glDrawElements( mode, count, type, indices );
    glFinish();
    /* (x, y) from the bottom left of the 256x256 viewport: inside the triangle (-1,-1) (1,-1) (1,1),
     * or next to the diagonal from (-1,-1) to (1,1) for the line strip. */
    int drawn = 0;
    for (int d = -1; d <= 1 && !drawn; d++)
    {
        glReadPixels( line ? 128 + d : 200, 128, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px );
        drawn = px[1] > 128;
    }
    printf( "%-40s %s\n", what, drawn ? "drawn" : "MISSING" );
    if (!drawn) failures++;
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { CS_OWNDC, wndproc, 0, 0, GetModuleHandleA( NULL ), NULL, NULL, NULL, NULL, "glindexwidths" };
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
                                  PFD_TYPE_RGBA, 32, 0, 0, 0, 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 24 };
    unsigned char b[3] = { 0, 1, 0xff };
    unsigned short s[3] = { 0, 1, 0xffff };
    unsigned int u[3] = { 0, 1, 0xffff };
    unsigned char bl[2] = { 0, 0xff };
    unsigned short sl[2] = { 0, 0xffff };
    HWND hwnd;
    HDC dc;

    if (argc > 1 && strcmp( argv[1], "-" ) && !freopen( argv[1], "w", stdout )) return 2;
    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    hwnd = CreateWindowExA( 0, "glindexwidths", "gl-index-widths", WS_POPUP | WS_VISIBLE, 100, 100, 256, 256,
                            NULL, NULL, wc.hInstance, NULL );
    dc = GetDC( hwnd );
    SetPixelFormat( dc, ChoosePixelFormat( dc, &pfd ), &pfd );
    wglMakeCurrent( dc, wglCreateContext( dc ) );
    printf( "%s\n", (const char *)glGetString( GL_RENDERER ) );
    glViewport( 0, 0, 256, 256 );
    glClearColor( 0, 0, 0, 1 );
    glColor3f( 0, 1, 0 );
    glEnableClientState( GL_VERTEX_ARRAY );
    glVertexPointer( 2, GL_FLOAT, 0, verts );

    place( 0xff );
    check( "ubyte triangle strip 0,1,0xff", GL_TRIANGLE_STRIP, GL_UNSIGNED_BYTE, b, 3, 0 );
    check( "ubyte triangle fan 0,1,0xff", GL_TRIANGLE_FAN, GL_UNSIGNED_BYTE, b, 3, 0 );
    check( "ubyte triangles 0,1,0xff", GL_TRIANGLES, GL_UNSIGNED_BYTE, b, 3, 0 );
    check( "ubyte line strip 0,0xff", GL_LINE_STRIP, GL_UNSIGNED_BYTE, bl, 2, 1 );
    place( 0xffff );
    check( "ushort triangle strip 0,1,0xffff", GL_TRIANGLE_STRIP, GL_UNSIGNED_SHORT, s, 3, 0 );
    check( "ushort triangle fan 0,1,0xffff", GL_TRIANGLE_FAN, GL_UNSIGNED_SHORT, s, 3, 0 );
    check( "ushort triangles 0,1,0xffff", GL_TRIANGLES, GL_UNSIGNED_SHORT, s, 3, 0 );
    check( "ushort line strip 0,0xffff", GL_LINE_STRIP, GL_UNSIGNED_SHORT, sl, 2, 1 );
    check( "uint triangle strip 0,1,0xffff", GL_TRIANGLE_STRIP, GL_UNSIGNED_INT, u, 3, 0 );

    {
        PFNGLGENBUFFERS gen = (PFNGLGENBUFFERS)wglGetProcAddress( "glGenBuffers" );
        PFNGLBINDBUFFER bind = (PFNGLBINDBUFFER)wglGetProcAddress( "glBindBuffer" );
        PFNGLBUFFERDATA data = (PFNGLBUFFERDATA)wglGetProcAddress( "glBufferData" );
        GLuint ib;
        if (gen && bind && data)
        {
            gen( 1, &ib );
            bind( GL_ELEMENT_ARRAY_BUFFER, ib );
            data( GL_ELEMENT_ARRAY_BUFFER, sizeof(s), s, GL_STATIC_DRAW );
            check( "ushort triangle strip, index buffer", GL_TRIANGLE_STRIP, GL_UNSIGNED_SHORT, NULL, 3, 0 );
            data( GL_ELEMENT_ARRAY_BUFFER, sizeof(b), b, GL_STATIC_DRAW );
            place( 0xff );
            check( "ubyte triangle strip, index buffer", GL_TRIANGLE_STRIP, GL_UNSIGNED_BYTE, NULL, 3, 0 );
            bind( GL_ELEMENT_ARRAY_BUFFER, 0 );
        }
    }
    printf( "%d missing, glGetError %#x\n", failures, glGetError() );
    return failures != 0;
}
