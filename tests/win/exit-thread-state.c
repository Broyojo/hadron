/* What a program's other threads look like during its exit cleanup (issue #133: Portal 2 sometimes
 * asserted "Illegal termination of worker thread" when quitting, from Source's CThread destructor,
 * which runs in tier0.dll's DLL_PROCESS_DETACH and checks GetExitCodeThread for STILL_ACTIVE).
 *
 * The program starts worker threads that sleep, wait on an event, or spin, then calls ExitProcess.
 * Two places record each worker's GetExitCodeThread and whether its handle is signaled: a DLL's
 * DllMain at DLL_PROCESS_DETACH (this file built with -DTEST_DLL), and the program's own TLS
 * callback at DLL_PROCESS_DETACH. The order of the lines is the order they were called in.
 * Usage: exit-thread-state.exe log-file   (appends a line per call)
 * Build: i686-w64-mingw32-clang -O2 -shared -DTEST_DLL exit-thread-state.c -o exit-thread-state-dll.dll
 *        i686-w64-mingw32-clang -O2 exit-thread-state.c -o exit-thread-state.exe
 * (x86_64 alike, as exit-thread-state64.exe with exit-thread-state64-dll.dll)
 * With -DSTATIC_IMPORT and the DLL on the link line, the program imports the DLL instead of loading
 * it, so the DLL is initialized before the program's TLS callback, as a game's own DLLs are. */
#include <stdio.h>
#include <string.h>
#include <windows.h>

#define WORKERS 6

static HANDLE *threads, log_file = INVALID_HANDLE_VALUE;

static void report( const char *where )
{
    char line[512];
    int len, i, alive = 0;
    DWORD written;

    if (!threads || log_file == INVALID_HANDLE_VALUE) return;
    len = sprintf( line, "%s:", where );
    for (i = 0; i < WORKERS; i++)
    {
        DWORD code = 0;
        BOOL signaled = !WaitForSingleObject( threads[i], 0 );
        GetExitCodeThread( threads[i], &code );
        if (code == STILL_ACTIVE) alive++;
        len += sprintf( line + len, " %s=%s%s", i < 2 ? "sleep" : i < 4 ? "wait" : "spin",
                        code == STILL_ACTIVE ? "STILL_ACTIVE" : "exited", signaled ? "" : "(unsignaled)" );
    }
    len += sprintf( line + len, " -> %d still active\r\n", alive );
    WriteFile( log_file, line, len, &written, NULL );
}

#ifdef TEST_DLL

__declspec(dllexport) void watch_threads( HANDLE *handles, HANDLE log )
{
    threads = handles;
    log_file = log;
}

BOOL WINAPI DllMain( HINSTANCE instance, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_DETACH) report( "dll detach" );
    return TRUE;
}

#else

static HANDLE workers[WORKERS], never;
static volatile LONG running;

static DWORD WINAPI sleeper( void *arg ) { InterlockedIncrement( &running ); for (;;) Sleep( 5 ); }
static DWORD WINAPI waiter( void *arg ) { InterlockedIncrement( &running ); WaitForSingleObject( never, INFINITE ); return 0; }
static DWORD WINAPI spinner( void *arg )
{
    volatile unsigned int x = 0;
    InterlockedIncrement( &running );
    for (;;) x = x * 1664525 + 1013904223;
}

static void NTAPI tls_callback( void *module, DWORD reason, void *reserved )
{
    if (reason == DLL_PROCESS_DETACH) report( "exe TLS detach" );
}

#ifdef _MSC_VER
#pragma section(".CRT$XLB", read)
__declspec(allocate(".CRT$XLB"))
#else
__attribute__((section(".CRT$XLB"), used))
#endif
PIMAGE_TLS_CALLBACK exit_thread_state_tls = tls_callback;
#ifndef _MSC_VER
/* mingw's TLS directory, which lists the callback: referenced so that the linker keeps it. */
extern const IMAGE_TLS_DIRECTORY _tls_used;
const void * volatile tls_directory = &_tls_used;
#endif

#ifdef STATIC_IMPORT
__declspec(dllimport) void watch_threads( HANDLE *handles, HANDLE log );
#endif

int main( int argc, char **argv )
{
    void (*watch)( HANDLE *, HANDLE );
    int i;

    if (argc < 2) return 2;
    log_file = CreateFileA( argv[1], FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL );
#ifdef STATIC_IMPORT
    watch = watch_threads;
#else
    {
        HMODULE dll = LoadLibraryA( sizeof(void *) == 8 ? "exit-thread-state64-dll.dll" : "exit-thread-state-dll.dll" );
        watch = dll ? (void *)GetProcAddress( dll, "watch_threads" ) : NULL;
    }
    if (!watch) return 3;
#endif
    never = CreateEventW( NULL, TRUE, FALSE, NULL );
    for (i = 0; i < WORKERS; i++)
        workers[i] = CreateThread( NULL, 0, i < 2 ? sleeper : i < 4 ? waiter : spinner, NULL, 0, NULL );
    while (running < WORKERS) Sleep( 1 );
    threads = workers;
    watch( workers, log_file );
    Sleep( 100 );
    ExitProcess( 0 );
}

#endif
