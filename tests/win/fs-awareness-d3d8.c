/* fs-awareness.exe's Direct3D 8 device, kept apart because d3d8.h and d3d9.h define the same names. */
#include <windows.h>
#include <d3d8.h>

static IDirect3D8 *d3d;
static IDirect3DDevice8 *device;

HRESULT d3d8_create_fullscreen( HWND hwnd, UINT width, UINT height )
{
    D3DPRESENT_PARAMETERS pp = {.BackBufferWidth = width, .BackBufferHeight = height, .BackBufferFormat = D3DFMT_X8R8G8B8,
                                .BackBufferCount = 1, .SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = hwnd,
                                .Windowed = FALSE};

    /* The toolchain has no import library for d3d8.dll. */
    IDirect3D8 *(WINAPI *create)( UINT ) = (void *)GetProcAddress( LoadLibraryA( "d3d8.dll" ), "Direct3DCreate8" );

    if (!create || !(d3d = create( D3D_SDK_VERSION ))) return E_FAIL;
    return IDirect3D8_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING,
                                    &pp, &device );
}

void d3d8_present(void)
{
    IDirect3DDevice8_Clear( device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB( 0, 96, 160 ), 1.0f, 0 );
    IDirect3DDevice8_Present( device, NULL, NULL, NULL, NULL );
}

void d3d8_release(void)
{
    IDirect3DDevice8_Release( device );
    IDirect3D8_Release( d3d );
}
