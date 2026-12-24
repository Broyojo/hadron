/* A child process or a thread that holds a mutex dies; the next wait must return WAIT_ABANDONED and
 * give the mutex, as on Windows. Five parts:
 *   1. the parent waits while the child holds the mutex, and the child is killed during the wait;
 *   2. the child is killed first, and the parent waits afterwards;
 *   3. rounds of a child whose threads take and release the mutex as fast as they can, killed at a
 *      random moment: the parent's wait must then return WAIT_OBJECT_0 or WAIT_ABANDONED within
 *      5 s, never time out. A kill can land while the child is inside msync's own lock, which a
 *      later process must take over from the dead holder (docs/findings.md #144);
 *   4. a thread of this process takes the mutex and calls ExitThread() holding it, once while
 *      another thread waits for it and once before the wait;
 *   5. rounds of threads of this process that take and release a mutex, ended at a random moment
 *      with TerminateThread(): the next wait must not time out;
 *   6. a live thread's mutex wait interrupted by a user APC, then suspended and resumed, then a
 *      timed-out wait: the thread must live on and get the mutex when it is released.
 * After each part an event and a semaphore are checked to still work.
 *
 * Exit codes: 0 ok, 1 a result differs from Windows', 3 a wait timed out (hang).
 * Build: i686-w64-mingw32-clang -O2 msync-abandoned.c -o msync-abandoned32.exe (and x86_64)
 * Usage: msync-abandoned.exe [rounds=200] [parts=123456]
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

static LONG churning;

/* part 5: a churn thread that says when it is in its loop, so that it is not terminated in the
 * middle of its start (inside the loader lock, as TerminateThread() allows on Windows too) */
static DWORD WINAPI churn_counted( void *arg )
{
    HANDLE m = arg;
    if (WaitForSingleObject( m, INFINITE ) == WAIT_FAILED) return 1;
    ReleaseMutex( m );
    InterlockedIncrement( &churning );
    return churn( arg );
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

struct exiter { HANDLE m, held, go; };

static int apcs;
static void CALLBACK apc( ULONG_PTR arg ) { apcs++; }

struct live { HANDLE m, ready; DWORD r_apc, r_timeout, r_suspend; };

static DWORD WINAPI live_waiter( void *arg )
{
    struct live *l = arg;
    SetEvent( l->ready );
    l->r_apc = WaitForSingleObjectEx( l->m, INFINITE, TRUE );  /* the APC ends this one */
    l->r_timeout = WaitForSingleObject( l->m, 50 );
    SetEvent( l->ready );
    l->r_suspend = WaitForSingleObject( l->m, INFINITE );  /* suspended and resumed in it */
    if (l->r_suspend == WAIT_OBJECT_0) ReleaseMutex( l->m );
    return 42;
}

static DWORD WINAPI exit_holding( void *arg )
{
    struct exiter *x = arg;
    if (WaitForSingleObject( x->m, INFINITE ) != WAIT_OBJECT_0) return 1;
    SetEvent( x->held );
    WaitForSingleObject( x->go, INFINITE );
    ExitThread( 0 );
}

static DWORD WINAPI wait_thread( void *arg )
{
    struct waiter *w = arg;
    w->result = WaitForSingleObject( w->m, 10000 );
    if (w->result == WAIT_OBJECT_0 || w->result == WAIT_ABANDONED) ReleaseMutex( w->m );
    return 0;
}

int main( int argc, char **argv )
{
    int rounds = 200, i = 0, failures = 0, hangs = 0, abandoned = 0, clean = 0;
    const char *parts = "123456";
    char tag[32];
    HANDLE m, held, proc, thread;
    struct waiter w;
    DWORD r;

    if (argc >= 4 && !strcmp( argv[1], "child" )) return child( argv[2], argv[3] );
    if (argc >= 2) rounds = atoi( argv[1] );
    if (argc >= 3) parts = argv[2];
    srand( GetTickCount() );
    snprintf( tag, sizeof(tag), "%lu", GetCurrentProcessId() );
    snprintf( name_mutex, sizeof(name_mutex), "msync-abandoned-mutex-%s", tag );
    snprintf( name_held, sizeof(name_held), "msync-abandoned-held-%s", tag );
    m = CreateMutexA( NULL, FALSE, name_mutex );
    held = CreateEventA( NULL, FALSE, FALSE, name_held );
    if (!m || !held) { printf( "FAIL: cannot create objects: %lu\n", GetLastError() ); return 1; }

    /* 1. waiting while the holder is killed */
    if (strchr( parts, '1' ))
    {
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
    }

    /* 2. the holder is killed, then the wait */
    if (strchr( parts, '2' ))
    {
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
    }

    /* 3. random kills of a churning holder */
    for (i = 0; strchr( parts, '3' ) && i < rounds && !hangs; i++)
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
    if (strchr( parts, '3' ))
        printf( "3. %d rounds: %d WAIT_ABANDONED, %d WAIT_OBJECT_0, %d hangs\n", i, abandoned, clean, hangs );
    if (hangs) { printf( "HANG\n" ); return 3; }

    /* 4. ExitThread() holding the mutex, with a wait during the exit and one after it */
    if (strchr( parts, '4' ))
    {
        struct exiter x = { m, CreateEventA( NULL, FALSE, FALSE, NULL ), CreateEventA( NULL, FALSE, FALSE, NULL ) };
        HANDLE t;
        int k;
        for (k = 0; k < 2; k++)
        {
            t = CreateThread( NULL, 0, exit_holding, &x, 0, NULL );
            if (WaitForSingleObject( x.held, 5000 ) != WAIT_OBJECT_0) { printf( "HANG: part 4 did not take the mutex\n" ); hangs++; break; }
            if (!k)
            {
                w.m = m; w.result = 0xdead;
                thread = CreateThread( NULL, 0, wait_thread, &w, 0, NULL );
                Sleep( 200 );
                SetEvent( x.go );
                WaitForSingleObject( t, INFINITE );
                WaitForSingleObject( thread, INFINITE );
                CloseHandle( thread );
                r = w.result;
            }
            else
            {
                SetEvent( x.go );
                WaitForSingleObject( t, INFINITE );
                r = WaitForSingleObject( m, 5000 );
                if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) ReleaseMutex( m );
            }
            CloseHandle( t );
            printf( "4. ExitThread() holding it, wait %s: %s (Windows: WAIT_ABANDONED)\n", k ? "after" : "during",
                    wait_name( r ));
            if (r == WAIT_TIMEOUT) hangs++;
            else if (r != WAIT_ABANDONED) failures++;
        }
        CloseHandle( x.held );
        CloseHandle( x.go );
        failures += check_others( "part 4" );
    }

    /* 5. random TerminateThread() of threads churning on a mutex of this process */
    if (strchr( parts, '5' ))
    {
        HANDLE m2 = CreateMutexA( NULL, FALSE, NULL ), t[4];
        int k;
        abandoned = clean = 0;
        for (i = 0; i < rounds && !hangs; i++)
        {
            DWORD start = GetTickCount();
            churning = 0;
            for (k = 0; k < 4; k++) t[k] = CreateThread( NULL, 0, churn_counted, m2, 0, NULL );
            while (churning < 4 && GetTickCount() - start < 5000) Sleep( 1 );
            if (churning < 4) { printf( "HANG: part 5 round %d, the threads did not start\n", i ); hangs++; break; }
            Sleep( rand() % 30 );
            for (k = 0; k < 4; k++) TerminateThread( t[k], 9 );
            if (WaitForMultipleObjects( 4, t, TRUE, 5000 ) == WAIT_TIMEOUT) { printf( "HANG: part 5 round %d, terminated threads not signalled\n", i ); hangs++; break; }
            for (k = 0; k < 4; k++) CloseHandle( t[k] );
            r = WaitForSingleObject( m2, 5000 );
            if (r == WAIT_ABANDONED) abandoned++;
            else if (r == WAIT_OBJECT_0) clean++;
            else if (r == WAIT_TIMEOUT) { printf( "HANG: part 5 round %d, the mutex not given in 5 s\n", i ); hangs++; break; }
            else { printf( "FAIL: part 5 round %d: %s\n", i, wait_name( r )); failures++; }
            if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) ReleaseMutex( m2 );
            if (check_others( "a part 5 round" )) { failures++; break; }
        }
        CloseHandle( m2 );
        printf( "5. %d rounds: %d WAIT_ABANDONED, %d WAIT_OBJECT_0, %d hangs\n", i, abandoned, clean, hangs );
    }

    /* 6. a live thread's wait is interrupted, but not ended */
    if (strchr( parts, '6' ) && !hangs)
    {
        struct live l = { m, CreateEventA( NULL, FALSE, FALSE, NULL ) };
        DWORD code = 0, wr;
        HANDLE t;
        int k;
        WaitForSingleObject( m, INFINITE );  /* held here, so the thread has to wait */
        t = CreateThread( NULL, 0, live_waiter, &l, 0, NULL );
        WaitForSingleObject( l.ready, INFINITE );
        Sleep( 100 );
        QueueUserAPC( apc, t, 0 );
        if (WaitForSingleObject( l.ready, 5000 ) != WAIT_OBJECT_0) { printf( "HANG: part 6, the APC did not end the wait\n" ); hangs++; }
        Sleep( 100 );
        for (k = 0; k < 20; k++) { SuspendThread( t ); Sleep( 5 ); ResumeThread( t ); Sleep( 5 ); }
        ReleaseMutex( m );
        wr = WaitForSingleObject( t, 5000 );
        GetExitCodeThread( t, &code );
        CloseHandle( t );
        CloseHandle( l.ready );
        printf( "6. live thread: APC %s (Windows: WAIT_IO_COMPLETION, 1 APC), %d APC; timed wait %s (Windows: WAIT_TIMEOUT);"
                " after suspends %s (Windows: WAIT_OBJECT_0); exit code %lu (Windows: 42)\n",
                l.r_apc == WAIT_IO_COMPLETION ? "WAIT_IO_COMPLETION" : wait_name( l.r_apc ), apcs,
                wait_name( l.r_timeout ), wait_name( l.r_suspend ), code );
        if (wr == WAIT_TIMEOUT) hangs++;
        else if (l.r_apc != WAIT_IO_COMPLETION || apcs != 1 || l.r_timeout != WAIT_TIMEOUT ||
                 l.r_suspend != WAIT_OBJECT_0 || code != 42) failures++;
        failures += check_others( "part 6" );
    }

    if (hangs) { printf( "HANG\n" ); return 3; }
    printf( "%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures );
    return failures ? 1 : 0;
}
