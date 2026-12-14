/* shellexecute-wait <file>: ShellExecuteEx with SEE_MASK_NOCLOSEPROCESS, as start /wait does; report the process
   handle, how long the wait took and the exit code. */
#include <stdio.h>
#include <windows.h>
#include <shellapi.h>
int wmain(int argc, WCHAR **argv)
{
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    DWORD code = 12345, t0;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = argv[1];
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) { printf("ShellExecuteEx failed %lu\n", GetLastError()); return 1; }
    t0 = GetTickCount();
    if (sei.hProcess) { WaitForSingleObject(sei.hProcess, 60000); GetExitCodeProcess(sei.hProcess, &code); }
    printf("hProcess %s, waited %lu ms, exit code %lu\n", sei.hProcess ? "returned" : "NULL", GetTickCount() - t0, code);
    return 0;
}
