/* Copyright 2026 David Andrews
 *
 * Compiles and links many large GLSL programs on several threads at once, each thread with its
 * own context sharing objects with the first, as SpaceEngine does when it builds its shader cache
 * (docs/findings.md #124), and prints the process's memory as it goes and at the end, after
 * waiting for the driver's background work. The programs are kept; the shaders are deleted after
 * linking, so what remains is the driver's.
 * Usage: gl-link-threads.exe [threads] [programs per thread] [statements per shader]
 *        (default 8, 40, 400)
 * Every program's fragment shader differs in a constant, so that no shader cache can share them;
 * run it with a fresh MESA_SHADER_CACHE_DIR to start from nothing. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <psapi.h>
#include <GL/gl.h>
#include <GL/glext.h>

static PFNGLCREATESHADERPROC pglCreateShader;
static PFNGLSHADERSOURCEPROC pglShaderSource;
static PFNGLCOMPILESHADERPROC pglCompileShader;
static PFNGLGETSHADERIVPROC pglGetShaderiv;
static PFNGLCREATEPROGRAMPROC pglCreateProgram;
static PFNGLATTACHSHADERPROC pglAttachShader;
static PFNGLLINKPROGRAMPROC pglLinkProgram;
static PFNGLDETACHSHADERPROC pglDetachShader;
static PFNGLDELETESHADERPROC pglDeleteShader;
static PFNGLGETPROGRAMIVPROC pglGetProgramiv;
static PFNGLGETPROGRAMINFOLOGPROC pglGetProgramInfoLog;

static HGLRC share_ctx;
static int programs_per_thread = 40, statements = 400;
static LONG linked, failed;

static double memory_mb( SIZE_T *peak )
{
    PROCESS_MEMORY_COUNTERS_EX pmc = { sizeof(pmc) };
    GetProcessMemoryInfo( GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc) );
    if (peak) *peak = pmc.PeakWorkingSetSize;
    return pmc.WorkingSetSize / 1048576.0;
}

/* A fragment shader of `statements` dependent steps, each with a texture read, so that nothing
 * folds away and the NIR is large; `seed` makes it unique. */
static char *fragment_source( unsigned seed )
{
    size_t size = 4096 + statements * 128, len = 0;
    char *s = malloc( size );
    int i;

    len += sprintf( s + len, "#version 330 core\nuniform vec4 u[8];\nuniform sampler2D t;\n"
                    "in vec2 uv;\nout vec4 o;\nvoid main() {\n vec4 a = vec4(uv, %u.0, 1.0);\n", seed );
    for (i = 0; i < statements; i++)
        len += sprintf( s + len, " a = sin(a * %d.25 + u[%d]) * texture(t, a.zw + %d.5) + a.yzwx;\n",
                        i % 13 + 1, i % 8, i );
    len += sprintf( s + len, " o = a;\n}\n" );
    return s;
}

static const char vertex_source[] =
    "#version 330 core\nlayout(location = 0) in vec4 p;\nout vec2 uv;\n"
    "void main() { uv = p.zw; gl_Position = vec4(p.xy, 0.0, 1.0); }\n";

static GLuint compile( GLenum type, const char *src )
{
    GLuint sh = pglCreateShader( type );
    pglShaderSource( sh, 1, &src, NULL );
    pglCompileShader( sh );
    return sh;
}

static HWND make_window( void )
{
    return CreateWindowA( "gl-link-threads", "gl-link-threads", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                          NULL, NULL, GetModuleHandleA( NULL ), NULL );
}

static HGLRC make_context( HDC dc )
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    int format = ChoosePixelFormat( dc, &pfd );
    if (!format || !SetPixelFormat( dc, format, &pfd )) return NULL;
    return wglCreateContext( dc );
}

static DWORD WINAPI worker( void *arg )
{
    unsigned index = (unsigned)(UINT_PTR)arg;
    HWND hwnd = make_window();
    HDC dc = GetDC( hwnd );
    HGLRC ctx = make_context( dc );
    int i;

    if (!ctx || !wglShareLists( share_ctx, ctx ) || !wglMakeCurrent( dc, ctx ))
    {
        printf( "thread %u: no shared context: %lu\n", index, GetLastError() );
        return 1;
    }
    for (i = 0; i < programs_per_thread; i++)
    {
        unsigned seed = index * 100000 + i + 1;
        char *fs_src = fragment_source( seed );
        GLuint vs = compile( GL_VERTEX_SHADER, vertex_source ), fs = compile( GL_FRAGMENT_SHADER, fs_src );
        GLuint prog = pglCreateProgram();
        GLint ok = 0;

        pglAttachShader( prog, vs );
        pglAttachShader( prog, fs );
        pglLinkProgram( prog );
        pglGetProgramiv( prog, GL_LINK_STATUS, &ok );
        if (ok) InterlockedIncrement( &linked );
        else if (InterlockedIncrement( &failed ) == 1)
        {
            char log[1024] = "";
            pglGetProgramInfoLog( prog, sizeof(log), NULL, log );
            printf( "link failed: %s\n", log );
        }
        /* the program stays; the shaders go, so that what they keep does not hide the driver's */
        pglDetachShader( prog, vs );
        pglDetachShader( prog, fs );
        pglDeleteShader( vs );
        pglDeleteShader( fs );
        free( fs_src );
    }
    glFinish();
    wglMakeCurrent( NULL, NULL );
    return 0;
}

int main( int argc, char **argv )
{
    WNDCLASSA wc = { CS_OWNDC, DefWindowProcA, 0, 0, GetModuleHandleA( NULL ), NULL, NULL, NULL, NULL, "gl-link-threads" };
    int threads = argc > 1 ? atoi( argv[1] ) : 8, i;
    LARGE_INTEGER freq, start, now;
    HANDLE handles[64];
    double peak_seen = 0;
    SIZE_T peak;
    HDC dc;

    if (argc > 2) programs_per_thread = atoi( argv[2] );
    if (argc > 3) statements = atoi( argv[3] );
    if (threads < 1 || threads > 64) threads = 8;
    setvbuf( stdout, NULL, _IONBF, 0 );
    RegisterClassA( &wc );
    dc = GetDC( make_window() );
    if (!(share_ctx = make_context( dc )) || !wglMakeCurrent( dc, share_ctx ))
    {
        printf( "no context: %lu\n", GetLastError() );
        return 1;
    }
    printf( "renderer: %s, version %s\n", glGetString( GL_RENDERER ), glGetString( GL_VERSION ) );
#define LOAD(f) if (!(p##f = (void *)wglGetProcAddress( #f ))) { printf( "no %s\n", #f ); return 1; }
    LOAD(glCreateShader) LOAD(glShaderSource) LOAD(glCompileShader) LOAD(glGetShaderiv)
    LOAD(glCreateProgram) LOAD(glAttachShader) LOAD(glLinkProgram) LOAD(glGetProgramiv)
    LOAD(glGetProgramInfoLog) LOAD(glDetachShader) LOAD(glDeleteShader)
#undef LOAD
    /* the workers share with this context, which must not be current while they are made */
    wglMakeCurrent( NULL, NULL );

    printf( "%d threads, %d programs each, %d statements per fragment shader\n", threads,
            programs_per_thread, statements );
    QueryPerformanceFrequency( &freq );
    QueryPerformanceCounter( &start );
    for (i = 0; i < threads; i++) handles[i] = CreateThread( NULL, 0, worker, (void *)(UINT_PTR)i, 0, NULL );
    while (WaitForMultipleObjects( threads, handles, TRUE, 2000 ) == WAIT_TIMEOUT)
    {
        double mb = memory_mb( NULL );
        if (mb > peak_seen) peak_seen = mb;
        QueryPerformanceCounter( &now );
        printf( "%6.1f s: %ld linked, %.0f MB\n", (double)(now.QuadPart - start.QuadPart) / freq.QuadPart,
                linked, mb );
    }
    QueryPerformanceCounter( &now );
    printf( "all linked after %.1f s (%ld programs, %ld failed), %.0f MB\n",
            (double)(now.QuadPart - start.QuadPart) / freq.QuadPart, linked, failed, memory_mb( NULL ) );
    /* the driver may still be finishing programs in the background */
    Sleep( 20000 );
    printf( "20 s later: %.0f MB; peak working set %.0f MB\n", memory_mb( &peak ), peak / 1048576.0 );
    return failed != 0;
}
