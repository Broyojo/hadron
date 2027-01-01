/* hadron-steam.exe: minimal stand-in for Steam's Windows process, like Proton's steam.exe.
 *
 * Games' steam_api checks HKCU\Software\Valve\Steam\ActiveProcess to decide whether Steam is
 * running and where steamclient.dll lives. Register this process there, launch the game and
 * wait for it and every process it starts; Wine redirects the game's steamclient.dll to
 * lsteamclient, which talks to the native Mac Steam client.
 *
 * Usage: hadron-steam.exe <game.exe> [args...]
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

/* ntdll's object directory calls, which the toolchain's headers leave out */
typedef struct
{
    UNICODE_STRING ObjectName;
    UNICODE_STRING ObjectTypeName;
} OBJECT_DIRECTORY_ENTRY;
NTSTATUS NTAPI NtOpenDirectoryObject( HANDLE *dir, ACCESS_MASK access, OBJECT_ATTRIBUTES *attr );
NTSTATUS NTAPI NtQueryDirectoryObject( HANDLE dir, void *buffer, ULONG size, BOOLEAN single, BOOLEAN restart,
                                       ULONG *context, ULONG *ret_size );
#define DIRECTORY_QUERY 0x0001

static void set_dword( HKEY key, const WCHAR *name, DWORD value )
{
    RegSetValueExW( key, name, 0, REG_DWORD, (const BYTE *)&value, sizeof(value) );
}

static void set_string( HKEY key, const WCHAR *name, const WCHAR *value )
{
    RegSetValueExW( key, name, 0, REG_SZ, (const BYTE *)value, (wcslen( value ) + 1) * sizeof(WCHAR) );
}

/* Keep the registered version of the Visual C++ runtime from being lower than the runtime that
 * is there. Steam's install script runs the redistributable a game shipped with. On Windows an
 * older one stops when a newer one is installed; in a prefix it installs, leaves Wine's newer
 * libraries in place, since their file versions are higher, and writes its own version over the
 * registered one. A launcher that reads that version (Unreal's does) then asks for the game's
 * prerequisite installer. The version of msvcp140.dll in the system directory says what is
 * there. */
static void keep_vc_runtime_version( const WCHAR *arch, const WCHAR *system_dir, REGSAM view )
{
    static const WCHAR *names[] = { L"Major", L"Minor", L"Bld" };
    WCHAR path[MAX_PATH], text[48];
    DWORD handle, size, type, len, have[3], registered[3] = { 0, 0, 0 };
    VS_FIXEDFILEINFO *info;
    UINT info_len;
    void *data;
    HKEY key;
    int i;

    swprintf( path, MAX_PATH, L"%ls\\msvcp140.dll", system_dir );
    if (!(size = GetFileVersionInfoSizeW( path, &handle )) || !(data = malloc( size ))) return;
    if (!GetFileVersionInfoW( path, 0, size, data ) || !VerQueryValueW( data, L"\\", (void **)&info, &info_len ))
    {
        free( data );
        return;
    }
    have[0] = HIWORD( info->dwFileVersionMS );
    have[1] = LOWORD( info->dwFileVersionMS );
    have[2] = HIWORD( info->dwFileVersionLS );
    free( data );

    /* only a key that exists: an architecture without a registered runtime stays without one */
    swprintf( path, MAX_PATH, L"Software\\Microsoft\\VisualStudio\\14.0\\VC\\Runtimes\\%ls", arch );
    if (RegOpenKeyExW( HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE | KEY_SET_VALUE | view, &key )) return;
    for (i = 0; i < 3; i++)
    {
        len = sizeof(registered[i]);
        if (RegQueryValueExW( key, names[i], NULL, &type, (BYTE *)&registered[i], &len ) || type != REG_DWORD)
            registered[i] = 0;
    }
    for (i = 0; i < 3 && registered[i] == have[i]; i++) ;
    if (i < 3 && registered[i] < have[i])
    {
        for (i = 0; i < 3; i++) set_dword( key, names[i], have[i] );
        set_dword( key, L"Rbld", 0 );
        set_dword( key, L"Installed", 1 );
        swprintf( text, 48, L"%lu.%lu.%lu.0", have[0], have[1], have[2] );
        set_string( key, L"Version", text );
    }
    RegCloseKey( key );
}

static void keep_vc_runtime_versions(void)
{
    static const REGSAM views[] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    WCHAR system[MAX_PATH], wow64[MAX_PATH];
    int i;

    if (!GetSystemDirectoryW( system, MAX_PATH )) system[0] = 0;
    if (!GetSystemWow64DirectoryW( wow64, MAX_PATH )) wow64[0] = 0;
    for (i = 0; i < 2; i++)
    {
        if (system[0]) keep_vc_runtime_version( L"x64", system, views[i] );
        if (wow64[0]) keep_vc_runtime_version( L"x86", wow64, views[i] );
    }
}

static void register_steam_process( const WCHAR *steam_dir )
{
    static const REGSAM views[] = { KEY_WOW64_64KEY, KEY_WOW64_32KEY };
    WCHAR path[MAX_PATH];
    HKEY key;
    int i;

    if (RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, NULL, 0,
                         KEY_ALL_ACCESS, NULL, &key, NULL )) return;
    set_dword( key, L"pid", GetCurrentProcessId() );
    set_dword( key, L"ActiveUser", 1 );
    swprintf( path, MAX_PATH, L"%ls\\steamclient.dll", steam_dir );
    set_string( key, L"SteamClientDll", path );
    swprintf( path, MAX_PATH, L"%ls\\steamclient64.dll", steam_dir );
    set_string( key, L"SteamClientDll64", path );
    RegCloseKey( key );

    if (RegCreateKeyExW( HKEY_CURRENT_USER, L"Software\\Valve\\Steam", 0, NULL, 0,
                         KEY_ALL_ACCESS, NULL, &key, NULL )) return;
    set_string( key, L"SteamPath", steam_dir );
    swprintf( path, MAX_PATH, L"%ls\\steam.exe", steam_dir );
    set_string( key, L"SteamExe", path );
    RegCloseKey( key );

    /* Where Steam is installed, as Steam's installer records it machine-wide. Some games read
     * it before they start (Red Alert 3); a 32-bit one sees only the 32-bit view. */
    for (i = 0; i < 2; i++)
    {
        if (RegCreateKeyExW( HKEY_LOCAL_MACHINE, L"Software\\Valve\\Steam", 0, NULL, 0,
                             KEY_SET_VALUE | views[i], NULL, &key, NULL )) continue;
        set_string( key, L"InstallPath", steam_dir );
        RegCloseKey( key );
    }

    /* The steam:// protocol, as Steam's installer registers it: games open their store and
     * workshop pages with ShellExecute("steam://url/..."). Machine-wide, like the installer:
     * Wine's shell looks protocols up in HKLM's classes only. */
    if (RegCreateKeyExW( HKEY_LOCAL_MACHINE, L"Software\\Classes\\steam", 0, NULL, 0,
                         KEY_ALL_ACCESS, NULL, &key, NULL )) return;
    set_string( key, NULL, L"URL:steam protocol" );
    set_string( key, L"URL Protocol", L"" );
    RegCloseKey( key );
    if (RegCreateKeyExW( HKEY_LOCAL_MACHINE, L"Software\\Classes\\steam\\shell\\open\\command", 0, NULL, 0,
                         KEY_ALL_ACCESS, NULL, &key, NULL )) return;
    swprintf( path, MAX_PATH, L"\"%ls\\steam.exe\" -- \"%%1\"", steam_dir );
    set_string( key, NULL, path );
    RegCloseKey( key );
}

/* Steam's DRM (CEG) start handshake. A game whose executable Steam made for its user's licence
 * asks the running Steam to acknowledge its start: it makes an event whose name begins with
 * STEAM_START_ACK_EVENT_, releases the STEAM_DIPC_CONSUME semaphore and waits for the event. On
 * Windows the Steam process answers (the names are in Valve's Windows steamclient.dll, with
 * SREAM_DIPC_PRODUCE spelt that way); here nothing did, and Call of Duty: Black Ops quit with
 * status 173 about 30 s after starting (#214). As Proton's steam.exe does: set the event and
 * release SREAM_DIPC_PRODUCE for the next request. That only tells the game a Steam is running,
 * which it is; nothing is checked in Steam's place. */
static HANDLE drm_consume, drm_produce;

/* Set every start event that a game has made: the request does not say whose it is. */
static int ack_drm_start(void)
{
    static const WCHAR prefix[] = L"STEAM_START_ACK_EVENT";
    const size_t prefix_len = ARRAYSIZE(prefix) - 1;
    union { OBJECT_DIRECTORY_ENTRY entry; BYTE bytes[1024]; } buffer;
    WCHAR path[64], name[MAX_PATH];
    UNICODE_STRING str;
    OBJECT_ATTRIBUTES attr;
    ULONG context, size;
    DWORD session = 0;
    HANDLE dir, event;
    BOOLEAN restart = TRUE;
    int acked = 0;

    ProcessIdToSessionId( GetCurrentProcessId(), &session );
    swprintf( path, ARRAYSIZE(path), L"\\Sessions\\%lu\\BaseNamedObjects", session );
    RtlInitUnicodeString( &str, path );
    InitializeObjectAttributes( &attr, &str, 0, NULL, NULL );
    if (NtOpenDirectoryObject( &dir, DIRECTORY_QUERY, &attr )) return 0;
    while (!NtQueryDirectoryObject( dir, &buffer, sizeof(buffer), TRUE, restart, &context, &size ))
    {
        const UNICODE_STRING *n = &buffer.entry.ObjectName;
        size_t len = n->Length / sizeof(WCHAR);

        restart = FALSE;
        if (len < prefix_len || len >= ARRAYSIZE(name) || wcsncmp( n->Buffer, prefix, prefix_len )) continue;
        memcpy( name, n->Buffer, len * sizeof(WCHAR) );
        name[len] = 0;
        if (!(event = OpenEventW( EVENT_MODIFY_STATE, FALSE, name ))) continue;
        SetEvent( event );
        CloseHandle( event );
        fwprintf( stderr, L"hadron-steam: acknowledged a Steam DRM start request (%ls)\n", name );
        acked++;
    }
    CloseHandle( dir );
    return acked;
}

static DWORD WINAPI drm_thread( void *arg )
{
    while (WaitForSingleObject( drm_consume, INFINITE ) == WAIT_OBJECT_0)
    {
        if (!ack_drm_start()) fwprintf( stderr, L"hadron-steam: Steam DRM start request without an event\n" );
        ReleaseSemaphore( drm_produce, 1, NULL );
    }
    return 0;
}

/* Made before the game starts, so that its first request finds them. */
static void start_drm_handshake(void)
{
    HANDLE thread;

    if (!(drm_consume = CreateSemaphoreW( NULL, 0, 512, L"STEAM_DIPC_CONSUME" ))) return;
    if (!(drm_produce = CreateSemaphoreW( NULL, 1, 512, L"SREAM_DIPC_PRODUCE" ))) return;
    if ((thread = CreateThread( NULL, 0, drm_thread, NULL, 0, NULL ))) CloseHandle( thread );
}

static void clear_steam_process(void)
{
    HKEY key;

    if (RegOpenKeyExW( HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", 0, KEY_ALL_ACCESS, &key )) return;
    set_dword( key, L"pid", 0 );
    RegCloseKey( key );
}

/* Hand a steam:// URL to Mac Steam: winebrowser opens it with the host's URL handler. */
static int open_steam_url( const WCHAR *url )
{
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    WCHAR cmd[2048];

    swprintf( cmd, sizeof(cmd) / sizeof(cmd[0]), L"winebrowser \"%ls\"", url );
    if (!CreateProcessW( NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi )) return 1;
    WaitForSingleObject( pi.hProcess, INFINITE );
    CloseHandle( pi.hThread );
    CloseHandle( pi.hProcess );
    return 0;
}

/* Games run the SteamExe registered below (this program, staged as steam.exe) to talk to the
 * Steam client: steam:// links (also as "-- <link>", the registered protocol command),
 * "-applaunch <appid>", or nothing to bring Steam up. Forward
 * those to Mac Steam. Returns -1 when argv is a game to launch instead. */
static int forward_steam_request( int argc, WCHAR **argv )
{
    WCHAR url[64];

    if (argc < 2) return open_steam_url( L"steam://open/main" );
    if (!wcscmp( argv[1], L"--" ) && argc > 2) return open_steam_url( argv[2] );
    if (!wcsnicmp( argv[1], L"steam:", 6 )) return open_steam_url( argv[1] );
    if (!wcsicmp( argv[1], L"-applaunch" ) && argc > 2)
    {
        swprintf( url, sizeof(url) / sizeof(url[0]), L"steam://rungameid/%ls", argv[2] );
        return open_steam_url( url );
    }
    return -1;
}

/* Wait until no process is left in the job. The count is read before each wait, so the end
 * is seen even when it came before the wait started. */
static void wait_for_job( HANDLE job, HANDLE port )
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
    ULONG_PTR key;
    OVERLAPPED *overlapped;
    DWORD message;

    for (;;)
    {
        if (QueryInformationJobObject( job, JobObjectBasicAccountingInformation, &info, sizeof(info), NULL )
            && !info.ActiveProcesses) return;
        if (!GetQueuedCompletionStatus( port, &message, &key, &overlapped, INFINITE )) return;
        if (key == (ULONG_PTR)job && message == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) return;
    }
}

/* Windows gives a console program that a windowed program (Steam) starts a console of its own.
 * Started by this console program, which has none, the game would inherit none, and a game that
 * sets its console's title or clears it at start dies (#184). So: is the executable a console
 * program? The subsystem is at the same offset in the 32- and 64-bit optional headers. */
static BOOL is_console_program( const WCHAR *path )
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    DWORD got;
    BOOL ret = FALSE;
    HANDLE file = CreateFileW( path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL, OPEN_EXISTING, 0, NULL );

    if (file == INVALID_HANDLE_VALUE) return FALSE;
    if (ReadFile( file, &dos, sizeof(dos), &got, NULL ) && got == sizeof(dos) && dos.e_magic == IMAGE_DOS_SIGNATURE &&
        SetFilePointer( file, dos.e_lfanew, NULL, FILE_BEGIN ) != INVALID_SET_FILE_POINTER &&
        ReadFile( file, &nt, sizeof(nt), &got, NULL ) &&
        got >= offsetof( IMAGE_NT_HEADERS64, OptionalHeader.Subsystem ) + sizeof(WORD) &&
        nt.Signature == IMAGE_NT_SIGNATURE)
        ret = nt.OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_CUI;
    CloseHandle( file );
    return ret;
}

int wmain( int argc, WCHAR **argv )
{
    int forwarded = forward_steam_request( argc, argv );

    const WCHAR *steam_dir = L"C:\\Program Files (x86)\\Steam";
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE job, port;
    WCHAR *cmdline, config_dir[MAX_PATH];
    DWORD exit_code = 1, flags = CREATE_SUSPENDED;

    if (forwarded >= 0) return forwarded;

    /* everything after our own name is the game's command line, passed through verbatim */
    cmdline = GetCommandLineW();
    if (*cmdline == '"') cmdline = wcschr( cmdline + 1, '"' ) + 1;
    else while (*cmdline && *cmdline != ' ') cmdline++;
    while (*cmdline == ' ') cmdline++;

    register_steam_process( steam_dir );
    keep_vc_runtime_versions();
    /* Steam's config directory, which a Windows Steam always has: the DRM looks for it */
    swprintf( config_dir, MAX_PATH, L"%ls\\config", steam_dir );
    CreateDirectoryW( config_dir, NULL );
    start_drm_handshake();

    /* A game may start its real executable and exit (DOOM (2016) starts DOOMx64vk.exe), and
     * that one finds Steam through the pid registered above: stay registered until every
     * process the game started has exited, which a job counts. Wine's desktop (explorer.exe)
     * is started by the first process that needs a window, and in the job it would keep the
     * game running for as long as anything in the prefix has a window (5 s after the last
     * one in tests/win/steam-relaunch.c), so it is started from here first, outside the job. */
    GetDesktopWindow();
    job = CreateJobObjectW( NULL, NULL );
    port = CreateIoCompletionPort( INVALID_HANDLE_VALUE, NULL, 0, 1 );
    if (job && port)
    {
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT assoc = { .CompletionKey = job, .CompletionPort = port };
        if (!SetInformationJobObject( job, JobObjectAssociateCompletionPortInformation, &assoc, sizeof(assoc) ))
        {
            CloseHandle( job );
            job = NULL;
        }
    }

    /* the game starts in the directory this was started in: Steam's working directory for the
     * launch, which is not always the executable's own */
    if (is_console_program( argv[1] )) flags |= CREATE_NEW_CONSOLE;
    if (!CreateProcessW( NULL, cmdline, NULL, NULL, FALSE, flags, NULL, NULL, &si, &pi ))
    {
        fwprintf( stderr, L"hadron-steam: failed to start %ls: error %lu\n", argv[1], GetLastError() );
        clear_steam_process();
        return 1;
    }
    if (job && !AssignProcessToJobObject( job, pi.hProcess ))
    {
        CloseHandle( job );
        job = NULL;
    }
    ResumeThread( pi.hThread );
    WaitForSingleObject( pi.hProcess, INFINITE );
    GetExitCodeProcess( pi.hProcess, &exit_code );
    if (job) wait_for_job( job, port );
    clear_steam_process();
    return exit_code;
}
