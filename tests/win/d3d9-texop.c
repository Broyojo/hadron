/* Fixed-function texture operations D3DTOP_MULTIPLYADD, D3DTOP_LERP and D3DTOP_PREMODULATE
 * (findings #120). Draws a quad into a 64x64 A8R8G8B8 render target for each case and reads the
 * centre pixel back. The MODULATE, MULTIPLYADD and LERP colour rows are those of Wine's
 * d3d9 visual.c texop_test, whose expected values come from Windows; the alpha, arg-0 modifier
 * and PREMODULATE rows follow the operations' definitions (DXVK's and wined3d's), as noted.
 * Prints each case and "ok"/"FAIL"; exits non-zero on a failure.
 * Usage: d3d9-texop.exe
 * Build: i686-w64-mingw32-clang -O2 d3d9-texop.c -o d3d9-texop.exe -ld3d9 */
#define COBJMACROS
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
#include <d3d9.h>

struct vertex
{
    float x, y, z, rhw;
    D3DCOLOR diffuse;
    float u0, v0, u1, v1;
};

#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX2)
#define SIZE 64

/* The inputs of Wine's texop_test. */
#define DIFFUSE D3DCOLOR_ARGB(0x55, 0xff, 0x00, 0x00)
#define TEX0 D3DCOLOR_ARGB(0x99, 0x00, 0xff, 0x00)
#define TFACTOR 0xdd333333
#define TEX1 D3DCOLOR_ARGB(0x80, 0x40, 0x80, 0xff)

struct tss
{
    DWORD stage, type, value;
};

struct test
{
    const char *name;
    struct tss states[12];
    BOOL bind_tex1;
    D3DCOLOR expect;
    BOOL check_alpha;
};

static const struct test tests[] =
{
    /* Wine texop_test rows (colour only, Windows' values). */
    {"MODULATE (Wine row)",
        {{0, D3DTSS_COLOROP, D3DTOP_MODULATE}}, FALSE, D3DCOLOR_ARGB(0, 0x00, 0x33, 0x00), FALSE},
    {"MULTIPLYADD (Wine row)",
        {{0, D3DTSS_COLOROP, D3DTOP_MULTIPLYADD}}, FALSE, D3DCOLOR_ARGB(0, 0xff, 0x33, 0x00), FALSE},
    {"LERP (Wine row)",
        {{0, D3DTSS_COLOROP, D3DTOP_LERP}}, FALSE, D3DCOLOR_ARGB(0, 0x00, 0x33, 0x33), FALSE},
    /* Alpha: 0x99 * 0xdd + 0x55 = 0.6 * 0.867 + 0.333 = 0.853. */
    {"MULTIPLYADD alpha",
        {{0, D3DTSS_COLOROP, D3DTOP_SELECTARG1}, {0, D3DTSS_ALPHAOP, D3DTOP_MULTIPLYADD},
         {0, D3DTSS_ALPHAARG0, D3DTA_DIFFUSE}, {0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE},
         {0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR}},
        FALSE, D3DCOLOR_ARGB(0xd9, 0x00, 0xff, 0x00), TRUE},
    /* Alpha: 0.6 * 0.867 + 0.4 * 0.333 = 0.653. */
    {"LERP alpha",
        {{0, D3DTSS_COLOROP, D3DTOP_SELECTARG1}, {0, D3DTSS_ALPHAOP, D3DTOP_LERP},
         {0, D3DTSS_ALPHAARG0, D3DTA_TEXTURE}, {0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR},
         {0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE}},
        FALSE, D3DCOLOR_ARGB(0xa7, 0x00, 0xff, 0x00), TRUE},
    /* (1 - diffuse) weights the texture: (0,1,1)*(0,1,0) + (1,0,0)*0.2 = (0.2,1,0). */
    {"LERP complemented arg 0",
        {{0, D3DTSS_COLOROP, D3DTOP_LERP}, {0, D3DTSS_COLORARG0, D3DTA_DIFFUSE | D3DTA_COMPLEMENT}},
        FALSE, D3DCOLOR_ARGB(0, 0x33, 0xff, 0x00), FALSE},
    /* Stage 1 reads CURRENT premodulated by its texture: diffuse * TEX1, colour and alpha. */
    {"PREMODULATE colour and alpha",
        {{0, D3DTSS_COLOROP, D3DTOP_PREMODULATE}, {0, D3DTSS_COLORARG1, D3DTA_DIFFUSE},
         {0, D3DTSS_ALPHAOP, D3DTOP_PREMODULATE}, {0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE},
         {1, D3DTSS_COLOROP, D3DTOP_SELECTARG1}, {1, D3DTSS_COLORARG1, D3DTA_CURRENT},
         {1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1}, {1, D3DTSS_ALPHAARG1, D3DTA_CURRENT}},
        TRUE, D3DCOLOR_ARGB(0x2b, 0x40, 0x00, 0x00), TRUE},
    {"PREMODULATE colour only",
        {{0, D3DTSS_COLOROP, D3DTOP_PREMODULATE}, {0, D3DTSS_COLORARG1, D3DTA_DIFFUSE},
         {0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1}, {0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE},
         {1, D3DTSS_COLOROP, D3DTOP_SELECTARG1}, {1, D3DTSS_COLORARG1, D3DTA_CURRENT},
         {1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1}, {1, D3DTSS_ALPHAARG1, D3DTA_CURRENT}},
        TRUE, D3DCOLOR_ARGB(0x55, 0x40, 0x00, 0x00), TRUE},
    /* With no stage after it, PREMODULATE selects its first argument. */
    {"PREMODULATE on the last stage",
        {{0, D3DTSS_COLOROP, D3DTOP_PREMODULATE}, {0, D3DTSS_COLORARG1, D3DTA_DIFFUSE},
         {0, D3DTSS_ALPHAOP, D3DTOP_PREMODULATE}, {0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE}},
        TRUE, D3DCOLOR_ARGB(0x55, 0xff, 0x00, 0x00), TRUE},
    /* The next stage has no texture: nothing to modulate by. */
    {"PREMODULATE before an untextured stage",
        {{0, D3DTSS_COLOROP, D3DTOP_PREMODULATE}, {0, D3DTSS_COLORARG1, D3DTA_DIFFUSE},
         {0, D3DTSS_ALPHAOP, D3DTOP_PREMODULATE}, {0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE},
         {1, D3DTSS_COLOROP, D3DTOP_SELECTARG1}, {1, D3DTSS_COLORARG1, D3DTA_CURRENT},
         {1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1}, {1, D3DTSS_ALPHAARG1, D3DTA_CURRENT}},
        FALSE, D3DCOLOR_ARGB(0x55, 0xff, 0x00, 0x00), TRUE},
};

static LRESULT CALLBACK wndproc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
    return DefWindowProcA( hwnd, msg, wp, lp );
}

static IDirect3DTexture9 *solid_texture( IDirect3DDevice9 *device, D3DCOLOR color )
{
    IDirect3DTexture9 *texture;
    D3DLOCKED_RECT lr;

    if (FAILED(IDirect3DDevice9_CreateTexture( device, 1, 1, 1, 0, D3DFMT_A8R8G8B8,
                                               D3DPOOL_MANAGED, &texture, NULL )))
        return NULL;
    IDirect3DTexture9_LockRect( texture, 0, &lr, NULL, 0 );
    *(DWORD *)lr.pBits = color;
    IDirect3DTexture9_UnlockRect( texture, 0 );
    return texture;
}

/* Restore every stage state a case can change to its Direct3D 9 default. */
static void reset_stages( IDirect3DDevice9 *device )
{
    DWORD i;

    for (i = 0; i < 2; i++)
    {
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_COLOROP, i ? D3DTOP_DISABLE : D3DTOP_MODULATE );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_ALPHAOP, i ? D3DTOP_DISABLE : D3DTOP_SELECTARG1 );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_COLORARG0, D3DTA_CURRENT );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_COLORARG1, D3DTA_TEXTURE );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_COLORARG2, D3DTA_CURRENT );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_ALPHAARG0, D3DTA_CURRENT );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_ALPHAARG1, D3DTA_TEXTURE );
        IDirect3DDevice9_SetTextureStageState( device, i, D3DTSS_ALPHAARG2, D3DTA_CURRENT );
    }
    /* Wine's texop_test arguments for stage 0. */
    IDirect3DDevice9_SetTextureStageState( device, 0, D3DTSS_COLORARG0, D3DTA_DIFFUSE );
    IDirect3DDevice9_SetTextureStageState( device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE );
    IDirect3DDevice9_SetTextureStageState( device, 0, D3DTSS_COLORARG2, D3DTA_TFACTOR );
}

static int channel_close( D3DCOLOR a, D3DCOLOR b, int shift )
{
    return abs( (int)((a >> shift) & 0xff) - (int)((b >> shift) & 0xff) ) <= 3;
}

int main( void )
{
    static const struct vertex quad[] =
    {
        {0.0f, 0.0f, 0.1f, 1.0f, DIFFUSE, 0.5f, 0.5f, 0.5f, 0.5f},
        {SIZE, 0.0f, 0.1f, 1.0f, DIFFUSE, 0.5f, 0.5f, 0.5f, 0.5f},
        {0.0f, SIZE, 0.1f, 1.0f, DIFFUSE, 0.5f, 0.5f, 0.5f, 0.5f},
        {SIZE, SIZE, 0.1f, 1.0f, DIFFUSE, 0.5f, 0.5f, 0.5f, 0.5f},
    };
    D3DPRESENT_PARAMETERS pp = {0};
    IDirect3DSurface9 *target, *readback;
    IDirect3DTexture9 *tex0, *tex1;
    IDirect3DDevice9 *device;
    D3DLOCKED_RECT lr;
    WNDCLASSA wc = {0};
    D3DCAPS9 caps;
    IDirect3D9 *d3d;
    int failures = 0;
    unsigned int i, j;
    HRESULT hr;
    HWND hwnd;

    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA( NULL );
    wc.lpszClassName = "d3d9texop";
    RegisterClassA( &wc );
    hwnd = CreateWindowA( "d3d9texop", "d3d9-texop", WS_OVERLAPPEDWINDOW, 0, 0, 200, 200,
                          NULL, NULL, wc.hInstance, NULL );

    d3d = Direct3DCreate9( D3D_SDK_VERSION );
    if (!d3d) { printf( "Direct3DCreate9 failed\n" ); return 1; }
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = hwnd;
    hr = IDirect3D9_CreateDevice( d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                  D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device );
    if (FAILED(hr)) { printf( "CreateDevice: hr %#lx\n", hr ); return 1; }

    IDirect3DDevice9_GetDeviceCaps( device, &caps );
    printf( "TextureOpCaps %#lx: PREMODULATE %s, MULTIPLYADD %s, LERP %s\n", caps.TextureOpCaps,
            caps.TextureOpCaps & D3DTEXOPCAPS_PREMODULATE ? "yes" : "no",
            caps.TextureOpCaps & D3DTEXOPCAPS_MULTIPLYADD ? "yes" : "no",
            caps.TextureOpCaps & D3DTEXOPCAPS_LERP ? "yes" : "no" );

    IDirect3DDevice9_CreateRenderTarget( device, SIZE, SIZE, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0,
                                         FALSE, &target, NULL );
    IDirect3DDevice9_CreateOffscreenPlainSurface( device, SIZE, SIZE, D3DFMT_A8R8G8B8,
                                                  D3DPOOL_SYSTEMMEM, &readback, NULL );
    IDirect3DDevice9_SetRenderTarget( device, 0, target );
    tex0 = solid_texture( device, TEX0 );
    tex1 = solid_texture( device, TEX1 );

    IDirect3DDevice9_SetFVF( device, FVF );
    IDirect3DDevice9_SetRenderState( device, D3DRS_LIGHTING, FALSE );
    IDirect3DDevice9_SetRenderState( device, D3DRS_ZENABLE, FALSE );
    IDirect3DDevice9_SetRenderState( device, D3DRS_TEXTUREFACTOR, TFACTOR );
    IDirect3DDevice9_SetTexture( device, 0, (IDirect3DBaseTexture9 *)tex0 );

    for (i = 0; i < ARRAYSIZE(tests); i++)
    {
        const struct test *t = &tests[i];
        D3DCOLOR got;
        BOOL ok;

        reset_stages( device );
        for (j = 0; j < ARRAYSIZE(t->states) && t->states[j].type; j++)
            IDirect3DDevice9_SetTextureStageState( device, t->states[j].stage, t->states[j].type,
                                                   t->states[j].value );
        IDirect3DDevice9_SetTexture( device, 1, t->bind_tex1 ? (IDirect3DBaseTexture9 *)tex1 : NULL );

        IDirect3DDevice9_Clear( device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1.0f, 0 );
        IDirect3DDevice9_BeginScene( device );
        hr = IDirect3DDevice9_DrawPrimitiveUP( device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(*quad) );
        IDirect3DDevice9_EndScene( device );
        if (FAILED(hr)) { printf( "%s: DrawPrimitiveUP hr %#lx  <-- FAIL\n", t->name, hr ); failures++; continue; }

        IDirect3DDevice9_GetRenderTargetData( device, target, readback );
        IDirect3DSurface9_LockRect( readback, &lr, NULL, D3DLOCK_READONLY );
        got = ((DWORD *)((BYTE *)lr.pBits + (SIZE / 2) * lr.Pitch))[SIZE / 2];
        IDirect3DSurface9_UnlockRect( readback );

        ok = channel_close( got, t->expect, 16 ) && channel_close( got, t->expect, 8 )
             && channel_close( got, t->expect, 0 )
             && (!t->check_alpha || channel_close( got, t->expect, 24 ));
        printf( "%-40s got %08lx expected %08lx%s  %s\n", t->name, got, t->expect,
                t->check_alpha ? "" : " (rgb)", ok ? "ok" : "FAIL" );
        if (!ok) failures++;
    }

    IDirect3DTexture9_Release( tex0 );
    IDirect3DTexture9_Release( tex1 );
    IDirect3DSurface9_Release( readback );
    IDirect3DSurface9_Release( target );
    IDirect3DDevice9_Release( device );
    IDirect3D9_Release( d3d );
    DestroyWindow( hwnd );
    printf( "%d failure(s)\n", failures );
    return failures ? 1 : 0;
}
