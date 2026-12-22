/* Reports which Direct3D 9 and 10/11 a program gets, without making a device or a window: loads
 * d3d9.dll, d3d11.dll, d3d10core.dll and dxgi.dll and prints, for each, where it was loaded from,
 * whether it is a Wine builtin (Wine's PE builds carry "Wine builtin DLL" in their DOS stub) and
 * whether the Metal side of Hadron's renderer came with it:
 *   d3d9  mtld3d: a native d3d9.dll that loads mtld3d.dll; Wine's own is a builtin (wined3d)
 *   d3d11 DXMT: builtins that load winemetal.dll; Wine's own would load wined3d.dll
 * tests/mac/test-prefix-first-run.sh runs it in a new prefix.
 * Usage: d3d-modules.exe */
#include <stdio.h>
#include <string.h>
#include <windows.h>

static int is_wine_builtin( HMODULE module )
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)module;
    return dos->e_lfanew >= 0x40 + 16 && !memcmp( (const char *)module + 0x40, "Wine builtin DLL", 16 );
}

int main(void)
{
    static const char *names[] = { "d3d9.dll", "d3d11.dll", "d3d10core.dll", "dxgi.dll" };
    char path[MAX_PATH];
    unsigned int i;

    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    {
        HMODULE module = LoadLibraryA( names[i] );
        if (!module) { printf( "%s not loaded, error %lu\n", names[i], GetLastError() ); continue; }
        GetModuleFileNameA( module, path, sizeof(path) );
        printf( "%s %s %s\n", names[i], is_wine_builtin( module ) ? "builtin" : "native", path );
    }
    printf( "mtld3d.dll %s\n", GetModuleHandleA( "mtld3d.dll" ) ? "loaded" : "not loaded" );
    printf( "winemetal.dll %s\n", GetModuleHandleA( "winemetal.dll" ) ? "loaded" : "not loaded" );
    printf( "wined3d.dll %s\n", GetModuleHandleA( "wined3d.dll" ) ? "loaded" : "not loaded" );
    return 0;
}
