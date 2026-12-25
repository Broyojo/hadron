/* A thread suspends another, reads its context, allocates and frees memory and resumes it, the way a
 * garbage collector stops the world (Mono's does, with SuspendThread and GetThreadContext), while
 * the other thread changes the protection of its own pages and allocates and frees memory. On
 * Windows the suspender never waits for the suspended thread: a thread suspended in a system call
 * holds nothing the suspender needs. A watchdog reports a hang when a thread makes no progress for
 * five seconds, and what each was doing.
 *
 * Exit codes: 0 ok, 3 hang, other: failure.
 * Build: i686-w64-mingw32-clang -O2 suspend-alloc-race.c -o suspend-alloc-race.exe (and x86_64)
 * Usage: suspend-alloc-race.exe [seconds=20, at least 6] [workers=2] */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#define MAXW 8

static volatile LONG stop;
static volatile LONG worker_steps[MAXW], worker_stage[MAXW];
static volatile LONG suspender_steps, suspender_stage;
static HANDLE workers[MAXW];
static int nworkers = 2;

static const char *worker_stages[] = { "VirtualProtect RW", "VirtualProtect RX", "VirtualAlloc", "VirtualFree" };
static const char *suspender_stages[] = { "SuspendThread", "GetThreadContext", "VirtualAlloc", "VirtualFree",
                                          "ResumeThread" };

static DWORD WINAPI worker( void *arg )
{
    int i = (int)(INT_PTR)arg;
    char *page = VirtualAlloc( NULL, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READ );
    DWORD old;

    while (!stop)
    {
        worker_stage[i] = 0;
        if (!VirtualProtect( page, 65536, PAGE_READWRITE, &old )) { printf( "VirtualProtect failed %lu\n", GetLastError() ); exit( 1 ); }
        page[worker_steps[i] % 65536]++;
        worker_stage[i] = 1;
        if (!VirtualProtect( page, 65536, PAGE_EXECUTE_READ, &old )) { printf( "VirtualProtect failed %lu\n", GetLastError() ); exit( 1 ); }
        worker_stage[i] = 2;
        void *p = VirtualAlloc( NULL, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE );
        worker_stage[i] = 3;
        VirtualFree( p, 0, MEM_RELEASE );
        InterlockedIncrement( &worker_steps[i] );
    }
    return 0;
}

static DWORD WINAPI suspender( void *arg )
{
    CONTEXT ctx;
    int i = 0;

    while (!stop)
    {
        HANDLE t = workers[i++ % nworkers];
        suspender_stage = 0;
        if (SuspendThread( t ) == (DWORD)-1) { printf( "SuspendThread failed %lu\n", GetLastError() ); exit( 1 ); }
        suspender_stage = 1;
        ctx.ContextFlags = CONTEXT_FULL;
        if (!GetThreadContext( t, &ctx )) { printf( "GetThreadContext failed %lu\n", GetLastError() ); exit( 1 ); }
        suspender_stage = 2;
        void *p = VirtualAlloc( NULL, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE );
        suspender_stage = 3;
        VirtualFree( p, 0, MEM_RELEASE );
        suspender_stage = 4;
        ResumeThread( t );
        InterlockedIncrement( &suspender_steps );
    }
    return 0;
}

int main( int argc, char **argv )
{
    int seconds = argc > 1 ? atoi( argv[1] ) : 20, i, still = 0;
    LONG last_s = -1, last_w[MAXW];
    HANDLE s;

    if (seconds < 6) seconds = 6;
    if (argc > 2) nworkers = max( 1, min( MAXW, atoi( argv[2] ) ) );
    for (i = 0; i < nworkers; i++)
    {
        last_w[i] = -1;
        workers[i] = CreateThread( NULL, 0, worker, (void *)(INT_PTR)i, 0, NULL );
    }
    s = CreateThread( NULL, 0, suspender, NULL, 0, NULL );

    for (int t = 0; t < seconds; t++)
    {
        Sleep( 1000 );
        int moved = suspender_steps != last_s;
        for (i = 0; i < nworkers; i++) moved = moved && worker_steps[i] != last_w[i];
        still = moved ? 0 : still + 1;
        last_s = suspender_steps;
        for (i = 0; i < nworkers; i++) last_w[i] = worker_steps[i];
        if (still >= 5)
        {
            printf( "HANG suspender_steps=%ld in %s", suspender_steps, suspender_stages[suspender_stage] );
            for (i = 0; i < nworkers; i++)
                printf( ", worker%d_steps=%ld in %s", i, worker_steps[i], worker_stages[worker_stage[i]] );
            printf( "\n" );
            fflush( stdout );
            TerminateProcess( GetCurrentProcess(), 3 );
        }
    }
    stop = 1;
    WaitForSingleObject( s, 5000 );
    printf( "ok suspender_steps=%ld", suspender_steps );
    for (i = 0; i < nworkers; i++) printf( " worker%d_steps=%ld", i, worker_steps[i] );
    printf( "\n" );
    return 0;
}
