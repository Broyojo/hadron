/* A child process that holds a mutex is killed; the parent's wait must return WAIT_ABANDONED and
 * give it the mutex, as on Windows. Three parts:
 *   1. the parent waits while the child holds the mutex, and the child is killed during the wait;
 *   2. the child is killed first, and the parent waits afterwards;
 *   3. rounds of a child whose threads take and release the mutex as fast as they can, killed at a
 *      random moment: the parent's wait must then return WAIT_OBJECT_0 or WAIT_ABANDONED within
 *      5 s, never time out. A kill can land while the child is inside msync's own lock, which a
 *      later process must take over from the dead holder (docs/findings.md #144).
 * After each part an event and a semaphore are checked to still work.
 *
 * Exit codes: 0 ok, 1 a result differs from Windows', 3 a wait timed out (hang).
 * Build: i686-w64-mingw32-clang -O2 msync-abandoned.c -o msync-abandoned32.exe (and x86_64)
 * Usage: msync-abandoned.exe [rounds=200]
 *
 * Copyright 2026 David Andrews */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static char name_mutex[64], name_held[64];

static const char *wait_name( DWORD r )
{
    switch (r)
    {
    case WAIT_OBJECT_0: return "WAIT_OBJECT_0";
    case WAIT_ABANDONED: return "WAIT_ABANDONED";
    case WAIT_TIMEOUT: return "WAIT_TIMEOUT";
    case WAIT_FAILED: return "WAIT_FAILED";
    default: return "other";
    }
}

static DWORD WINAPI churn( void *arg )
{
    HANDLE m = arg;
    for (;;)
    {
        if (WaitForSingleObject( m, INFINITE ) == WAIT_FAILED) return 1;
        ReleaseMutex( m );
    }
}

static int child( const char *mode, const char *tag )
{
    HANDLE m, held;
    snprintf( name_mutex, sizeof(name_mutex), "msync-abandoned-mutex-%s", tag );
    snprintf( name_held, sizeof(name_held), "msync-abandoned-held-%s", tag );
    m = OpenMutexA( SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name_mutex );
    held = OpenEventA( EVENT_MODIFY_STATE, FALSE, name_held );
    if (!m || !held) return 2;
    if (!strcmp( mode, "hold" ))
    {
        if (WaitForSingleObject( m, INFINITE ) != WAIT_OBJECT_0) return 2;
        SetEvent( held );
        Sleep( INFINITE );
    }
    else  /* churn: four threads take and release the mutex until the process is killed */
    {
        int i;
        for (i = 0; i < 4; i++) CloseHandle( CreateThread( NULL, 0, churn, m, 0, NULL ));
        SetEvent( held );
        Sleep( INFINITE );
    }
    return 0;
}

static HANDLE start_child( const char *mode, const char *tag )
{
    char exe[MAX_PATH], cmd[2 * MAX_PATH];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    GetModuleFileNameA( NULL, exe, sizeof(exe) );
    snprintf( cmd, sizeof(cmd), "\"%s\" child %s %s", exe, mode, tag );
    if (!CreateProcessA( exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return NULL;
    CloseHandle( pi.hThread );
    return pi.hProcess;
}

static int check_others( const char *when )
{
    HANDLE e = CreateEventA( NULL, FALSE, FALSE, NULL ), s = CreateSemaphoreA( NULL, 0, 2, NULL );
    DWORD r1, r2, r3;
    SetEvent( e );
    ReleaseSemaphore( s, 1, NULL );
    r1 = WaitForSingleObject( e, 1000 );
    r2 = WaitForSingleObject( s, 1000 );
    r3 = WaitForSingleObject( s, 0 );
    CloseHandle( e );
    CloseHandle( s );
    if (r1 != WAIT_OBJECT_0 || r2 != WAIT_OBJECT_0 || r3 != WAIT_TIMEOUT)
    {
        printf( "FAIL after %s: event %s, semaphore %s then %s\n", when, wait_name( r1 ), wait_name( r2 ),
                wait_name( r3 ));
        return 1;
    }
    return 0;
}

struct waiter { HANDLE m; DWORD result; };

static DWORD WINAPI wait_thread( void *arg )
{
    struct waiter *w = arg;
    w->result = WaitForSingleObject( w->m, 10000 );
    if (w->result == WAIT_OBJECT_0 || w->result == WAIT_ABANDONED) ReleaseMutex( w->m );
    return 0;
}

int main( int argc, char **argv )
{
    int rounds = 200, i, failures = 0, hangs = 0, abandoned = 0, clean = 0;
    char tag[32];
    HANDLE m, held, proc, thread;
    struct waiter w;
    DWORD r;

    if (argc >= 4 && !strcmp( argv[1], "child" )) return child( argv[2], argv[3] );
    if (argc >= 2) rounds = atoi( argv[1] );
    srand( GetTickCount() );
    snprintf( tag, sizeof(tag), "%lu", GetCurrentProcessId() );
    snprintf( name_mutex, sizeof(name_mutex), "msync-abandoned-mutex-%s", tag );
    snprintf( name_held, sizeof(name_held), "msync-abandoned-held-%s", tag );
    m = CreateMutexA( NULL, FALSE, name_mutex );
    held = CreateEventA( NULL, FALSE, FALSE, name_held );
    if (!m || !held) { printf( "FAIL: cannot create objects: %lu\n", GetLastError() ); return 1; }

    /* 1. waiting while the holder is killed */
    proc = start_child( "hold", tag );
    if (!proc || WaitForSingleObject( held, 10000 ) != WAIT_OBJECT_0) { printf( "FAIL: child did not start\n" ); return 1; }
    w.m = m; w.result = 0xdead;
    thread = CreateThread( NULL, 0, wait_thread, &w, 0, NULL );
    Sleep( 200 );
    TerminateProcess( proc, 9 );
    WaitForSingleObject( proc, INFINITE );
    WaitForSingleObject( thread, INFINITE );
    printf( "1. wait during the kill: %s (Windows: WAIT_ABANDONED)\n", wait_name( w.result ));
    if (w.result == WAIT_TIMEOUT) hangs++;
    else if (w.result != WAIT_ABANDONED) failures++;
    r = WaitForSingleObject( m, 0 );
    printf( "   then a new wait: %s (Windows: WAIT_OBJECT_0)\n", wait_name( r ));
    if (r != WAIT_OBJECT_0) failures++;
    else ReleaseMutex( m );
    CloseHandle( thread );
    CloseHandle( proc );
    failures += check_others( "part 1" );

    /* 2. the holder is killed, then the wait */
    proc = start_child( "hold", tag );
    if (!proc || WaitForSingleObject( held, 10000 ) != WAIT_OBJECT_0) { printf( "FAIL: child did not start\n" ); return 1; }
    TerminateProcess( proc, 9 );
    WaitForSingleObject( proc, INFINITE );
    CloseHandle( proc );
    r = WaitForSingleObject( m, 5000 );
    printf( "2. wait after the kill: %s (Windows: WAIT_ABANDONED)\n", wait_name( r ));
    if (r == WAIT_TIMEOUT) hangs++;
    else if (r != WAIT_ABANDONED) failures++;
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED)
    {
        DWORD again = WaitForSingleObject( m, 0 );  /* recursive: we own it */
        printf( "   owned: a second wait %s (Windows: WAIT_OBJECT_0)\n", wait_name( again ));
        if (again != WAIT_OBJECT_0) failures++;
        else ReleaseMutex( m );
        ReleaseMutex( m );
    }
    failures += check_others( "part 2" );

    /* 3. random kills of a churning holder */
    for (i = 0; i < rounds && !hangs; i++)
    {
        proc = start_child( "churn", tag );
        if (!proc || WaitForSingleObject( held, 10000 ) != WAIT_OBJECT_0) { printf( "FAIL: child did not start (round %d)\n", i ); failures++; break; }
        Sleep( rand() % 30 );
        TerminateProcess( proc, 9 );
        WaitForSingleObject( proc, INFINITE );
        CloseHandle( proc );
        r = WaitForSingleObject( m, 5000 );
        if (r == WAIT_ABANDONED) abandoned++;
        else if (r == WAIT_OBJECT_0) clean++;
        else if (r == WAIT_TIMEOUT) { printf( "HANG: round %d, the mutex not given in 5 s\n", i ); hangs++; break; }
        else { printf( "FAIL: round %d: %s\n", i, wait_name( r )); failures++; }
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) ReleaseMutex( m );
        if (check_others( "a round" )) { failures++; break; }
    }
    printf( "3. %d rounds: %d WAIT_ABANDONED, %d WAIT_OBJECT_0, %d hangs\n", i, abandoned, clean, hangs );

    if (hangs) { printf( "HANG\n" ); return 3; }
    printf( "%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures );
    return failures ? 1 : 0;
}
