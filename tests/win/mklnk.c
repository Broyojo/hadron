#define COBJMACROS
#include <windows.h>
#include <shobjidl.h>
#include <shlguid.h>
/* mklnk <link.lnk> <target> <arguments> */
int wmain(int argc, WCHAR **argv)
{
    IShellLinkW *link; IPersistFile *file;
    CoInitialize(NULL);
    if (CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link)) return 1;
    IShellLinkW_SetPath(link, argv[2]);
    IShellLinkW_SetArguments(link, argv[3]);
    IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file);
    return IPersistFile_Save(file, argv[1], TRUE) ? 2 : 0;
}
