/* The game's side of Steam's DRM (CEG) start handshake, as hadron-steam.exe answers it (issue
 * #214): take the request slot (SREAM_DIPC_PRODUCE), make a STEAM_START_ACK_EVENT... event,
 * release STEAM_DIPC_CONSUME and wait for the event to be set. Twice, with a different event
 * each time, as a game that starts another executable asks again. Prints PASS or FAIL and
 * returns 0 or 1. The names are the ones Steam uses; the order is the one Proton's steam.exe
 * answers, since the game's side is in Steam's DRM and not documented.
 *
 * Build: i686-w64-mingw32-clang -municode -o steam-drm-start.exe steam-drm-start.c
 * Run:   wine hadron-steam.exe steam-drm-start.exe */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

static BOOL ask( int round )
{
    HANDLE consume, produce, ack;
    WCHAR name[64];
    DWORD ret;

    if (!(consume = OpenSemaphoreW( SEMAPHORE_MODIFY_STATE, FALSE, L"STEAM_DIPC_CONSUME" )) ||
        !(produce = OpenSemaphoreW( SYNCHRONIZE, FALSE, L"SREAM_DIPC_PRODUCE" )))
    {
        wprintf( L"round %d: no Steam DRM semaphores (error %lu)\n", round, GetLastError() );
        return FALSE;
    }
    if (WaitForSingleObject( produce, 5000 ))
    {
        wprintf( L"round %d: the request slot stayed taken\n", round );
        return FALSE;
    }
    swprintf( name, 64, L"STEAM_START_ACK_EVENT_%lu_%d", GetCurrentProcessId(), round );
    ack = CreateEventW( NULL, FALSE, FALSE, name );
    ReleaseSemaphore( consume, 1, NULL );
    ret = WaitForSingleObject( ack, 5000 );
    wprintf( L"round %d: %ls %ls\n", round, name, ret ? L"not acknowledged" : L"acknowledged" );
    CloseHandle( ack );
    CloseHandle( produce );
    CloseHandle( consume );
    return !ret;
}

int wmain(void)
{
    BOOL ok = ask( 1 ) && ask( 2 );

    wprintf( ok ? L"PASS\n" : L"FAIL\n" );
    return !ok;
}
