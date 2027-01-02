/* Very many render passes without a Present or a Flush between them, then a check of what they drew
 * (issue #285). Found with Luma Island, whose save load records so many that DXMT's encoder list
 * outgrew its 1 MB heap chunk and the allocation never returned; below that, Metal refused the
 * command buffer and everything in it was lost.
 *
 *   clear  clears two textures in turn, each pass to another value: the last two have to remain
 *   chain  draws to two textures in turn, each pass reading what the one before wrote and adding
 *          one, so that a lost, repeated or reordered pass changes the result
 *   blend  adds one to two unrelated textures in turn, with nothing that orders them
 *   spread adds one to each of 64 unrelated textures in turn
 *
 * "imm" issues the passes on the immediate context, "def" records them into one command list and
 * "lists" into lists of 1000 passes, all executed before the readback. An occlusion query spans
 * the drawn passes and has to count every pixel of them; a timestamp after them has to come back.
 *
 * Usage: d3d11-many-passes.exe [passes|all] [imm|def|lists|all] [clear|chain|blend|spread|all]
 *
 * On a build with the bug, more than 131,071 passes allocate without end, and fast enough to panic
 * a 16 GB Mac. The memory and time limits in here did not stop that. So nothing above 60,000 runs
 * until 60,000 clears came out right, which they do not on such a build. Exit 0 when every case is
 * right, 1 when one is wrong, 3 when a limit was hit. Keep a watchdog outside the process as well.
 * Build: x86_64-w64-mingw32-clang -O2 d3d11-many-passes.c -o d3d11-many-passes.exe \
 *        -ld3d11 -ld3dcompiler -ldxguid -lpsapi     (i686-w64-mingw32-clang for 32-bit) */
#define COBJMACROS
#define INITGUID
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <psapi.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#define SIZE 4
#define SPREAD 64
#ifndef MEMORY_LIMIT
#define MEMORY_LIMIT (3ull << 30)
#endif
#ifndef TIME_LIMIT_MS
#define TIME_LIMIT_MS 60000
#endif
#define SAFE_PASSES 60000

static const char src[] =
    "Texture2D<float> t : register(t0);\n"
    "float4 vs(uint id : SV_VertexID) : SV_Position { return float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); }\n"
    "float4 chain(float4 p : SV_Position) : SV_Target { return t.Load(int3(p.xy, 0)) + 1; }\n"
    "float4 one() : SV_Target { return 1; }\n";

static ID3D11Device *dev;
static ID3D11DeviceContext *imm;
static ID3D11Texture2D *tex[SPREAD], *staging;
static ID3D11RenderTargetView *rtv[SPREAD];
static ID3D11ShaderResourceView *srv[SPREAD];
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps_chain, *ps_one;
static ID3D11BlendState *add;

static volatile LONG case_start;
static volatile SIZE_T peak;

static SIZE_T memory_used( void )
{
    PROCESS_MEMORY_COUNTERS pmc = {sizeof(pmc)};
    GetProcessMemoryInfo( GetCurrentProcess(), &pmc, sizeof(pmc) );
    return pmc.WorkingSetSize;  /* Wine's PagefileUsage counts reserved address space too */
}

static DWORD WINAPI guard( void *arg )
{
    (void)arg;
    for (;;)
    {
        SIZE_T used = memory_used();
        DWORD ms = GetTickCount() - (DWORD)case_start;
        if (used > peak) peak = used;
        if (used > MEMORY_LIMIT || ms > TIME_LIMIT_MS)
        {
            TerminateProcess( GetCurrentProcess(), 3 );  /* and no printf, which could wait for a lock */
        }
        Sleep( 10 );
    }
}

static void check( HRESULT hr, const char *what )
{
    if (SUCCEEDED(hr)) return;
    printf( "%s: %#lx\n", what, hr );
    exit( 2 );
}

static ID3DBlob *compile( const char *entry, const char *target )
{
    ID3DBlob *blob = NULL, *err = NULL;
    HRESULT hr = D3DCompile( src, sizeof(src) - 1, "p", NULL, NULL, entry, target, 0, 0, &blob, &err );
    if (FAILED(hr) && err) printf( "%s\n", (char *)ID3D10Blob_GetBufferPointer( err ) );
    check( hr, entry );
    return blob;
}

enum kind { CLEAR, CHAIN, BLEND, SPREADING, KINDS };
static const char *const kinds[] = {"clear", "chain", "blend", "spread"};
enum how { IMM, DEF, LISTS, HOWS };
static const char *const hows[] = {"imm", "def", "lists"};

static void state( ID3D11DeviceContext *ctx, enum kind kind )
{
    static const float factor[4];
    D3D11_VIEWPORT vp = {0, 0, SIZE, SIZE, 0, 1};
    ID3D11DeviceContext_RSSetViewports( ctx, 1, &vp );
    ID3D11DeviceContext_IASetPrimitiveTopology( ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST );
    ID3D11DeviceContext_VSSetShader( ctx, vs, NULL, 0 );
    ID3D11DeviceContext_PSSetShader( ctx, kind == CHAIN ? ps_chain : ps_one, NULL, 0 );
    ID3D11DeviceContext_OMSetBlendState( ctx, kind == CHAIN ? NULL : add, factor, ~0u );
}

static void pass( ID3D11DeviceContext *ctx, enum kind kind, unsigned i )
{
    if (kind == CLEAR)
    {
        float c[4] = {(float)(i + 1)};
        ID3D11DeviceContext_ClearRenderTargetView( ctx, rtv[i % 2], c );
        return;
    }
    if (kind == CHAIN)
    {
        ID3D11ShaderResourceView *none = NULL;
        ID3D11DeviceContext_PSSetShaderResources( ctx, 0, 1, &none );
        ID3D11DeviceContext_OMSetRenderTargets( ctx, 1, &rtv[i % 2], NULL );
        ID3D11DeviceContext_PSSetShaderResources( ctx, 0, 1, &srv[(i + 1) % 2] );
    }
    else ID3D11DeviceContext_OMSetRenderTargets( ctx, 1, &rtv[i % (kind == BLEND ? 2 : SPREAD)], NULL );
    ID3D11DeviceContext_Draw( ctx, 3, 0 );
}

/* The texture's value, or -1 when its pixels differ */
static float value( unsigned t )
{
    D3D11_MAPPED_SUBRESOURCE map;
    float v;
    unsigned x, y;
    ID3D11DeviceContext_CopyResource( imm, (ID3D11Resource *)staging, (ID3D11Resource *)tex[t] );
    check( ID3D11DeviceContext_Map( imm, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map ), "Map" );
    v = *(float *)map.pData;
    for (y = 0; y < SIZE; y++)
        for (x = 0; x < SIZE; x++)
            if (((float *)((char *)map.pData + y * map.RowPitch))[x] != v) v = -1;
    ID3D11DeviceContext_Unmap( imm, (ID3D11Resource *)staging, 0 );
    return v;
}

/* S_FALSE when it does not come within five seconds */
static HRESULT result( ID3D11Query *query, UINT64 *value )
{
    DWORD start = GetTickCount();
    HRESULT hr;
    while ((hr = ID3D11DeviceContext_GetData( imm, (ID3D11Asynchronous *)query, value, sizeof(*value), 0 )) == S_FALSE
           && GetTickCount() - start < 5000) Sleep( 1 );
    return hr;
}

/* An occlusion query that ends after a flush, with nothing drawn in between. Splitting a command
 * buffer puts any query into this position now and then. */
static int query_over_flush( void )
{
    D3D11_QUERY_DESC desc = {D3D11_QUERY_OCCLUSION, 0};
    ID3D11Query *query;
    UINT64 samples = 0;
    HRESULT hr;
    check( ID3D11Device_CreateQuery( dev, &desc, &query ), "CreateQuery" );
    state( imm, BLEND );
    ID3D11DeviceContext_Begin( imm, (ID3D11Asynchronous *)query );
    pass( imm, BLEND, 0 );
    ID3D11DeviceContext_Flush( imm );
    ID3D11DeviceContext_End( imm, (ID3D11Asynchronous *)query );
    hr = result( query, &samples );
    ID3D11Query_Release( query );
    if (hr == S_OK && samples == SIZE * SIZE) return 0;
    printf( "query over a flush: %#lx, %llu samples, not %u; WRONG\n", hr, samples, SIZE * SIZE );
    return 1;
}

static int run( unsigned passes, enum how how, enum kind kind )
{
    static const float zero[4];
    D3D11_QUERY_DESC occlusion_desc = {D3D11_QUERY_OCCLUSION, 0}, time_desc = {D3D11_QUERY_TIMESTAMP, 0};
    unsigned i, t, textures = kind == SPREADING ? SPREAD : 2, per_list = how == LISTS ? 1000 : passes, wrong = 0;
    ID3D11Query *occlusion, *time;
    ID3D11DeviceContext *ctx = imm;
    UINT64 samples = 0, stamp = 0, want_samples = kind == CLEAR ? 0 : (UINT64)passes * SIZE * SIZE;
    HRESULT hr;
    DWORD start;

    printf( "%7u %-5s %-6s", passes, hows[how], kinds[kind] );
    start = GetTickCount();
    InterlockedExchange( &case_start, start );
    peak = 0;

    check( ID3D11Device_CreateQuery( dev, &occlusion_desc, &occlusion ), "CreateQuery" );
    check( ID3D11Device_CreateQuery( dev, &time_desc, &time ), "CreateQuery" );
    for (t = 0; t < SPREAD; t++) ID3D11DeviceContext_ClearRenderTargetView( imm, rtv[t], zero );
    ID3D11DeviceContext_Flush( imm );

    ID3D11DeviceContext_Begin( imm, (ID3D11Asynchronous *)occlusion );
    if (how == IMM)
    {
        state( ctx, kind );
        for (i = 0; i < passes; i++) pass( ctx, kind, i );
        ID3D11DeviceContext_End( imm, (ID3D11Asynchronous *)occlusion );
    }
    else
    {
        /* A query may not span ExecuteCommandList in a way every driver counts, so the lists go without */
        ID3D11DeviceContext_End( imm, (ID3D11Asynchronous *)occlusion );
        want_samples = 0;
        check( ID3D11Device_CreateDeferredContext( dev, 0, &ctx ), "CreateDeferredContext" );
        for (i = 0; i < passes;)
        {
            ID3D11CommandList *list;
            unsigned end = min( i + per_list, passes );
            ID3D11Query *inner;
            check( ID3D11Device_CreateQuery( dev, &occlusion_desc, &inner ), "CreateQuery" );
            state( ctx, kind );
            ID3D11DeviceContext_Begin( ctx, (ID3D11Asynchronous *)inner );
            for (; i < end; i++) pass( ctx, kind, i );
            ID3D11DeviceContext_End( ctx, (ID3D11Asynchronous *)inner );
            check( ID3D11DeviceContext_FinishCommandList( ctx, FALSE, &list ), "FinishCommandList" );
            ID3D11DeviceContext_ExecuteCommandList( imm, list, FALSE );
            ID3D11CommandList_Release( list );
            /* The last list's query stands for the others */
            if (i == passes)
            {
                ID3D11Query_Release( occlusion );
                occlusion = inner;
                if (kind != CLEAR) want_samples = (UINT64)((passes - 1) % per_list + 1) * SIZE * SIZE;
            }
            else ID3D11Query_Release( inner );
        }
        ID3D11DeviceContext_Release( ctx );
    }
    ID3D11DeviceContext_End( imm, (ID3D11Asynchronous *)time );

    for (t = 0; t < textures; t++)
    {
        float got = value( t ), want;
        if (kind == CLEAR || kind == CHAIN) want = (float)(passes - (passes - 1 - t) % 2);
        else want = (float)(passes / textures + (t < passes % textures));
        if (got != want && !wrong++) printf( " texture %u is %g, not %g;", t, got, want );
    }
    hr = result( occlusion, &samples );
    if (hr != S_OK || samples != want_samples)
    {
        printf( " %llu samples, not %llu;", samples, want_samples );
        wrong++;
    }
    hr = result( time, &stamp );
    if (hr != S_OK || !stamp) { printf( " no timestamp;" ); wrong++; }
    ID3D11Query_Release( occlusion );
    ID3D11Query_Release( time );
    ID3D11DeviceContext_ClearState( imm );
    printf( " %s, %lu ms, peak %u MB\n", wrong ? "WRONG" : "ok", GetTickCount() - start, (unsigned)(peak >> 20) );
    return wrong != 0;
}

static int pick( const char *arg, const char *const *names, int count )
{
    int i;
    for (i = 0; i < count; i++) if (!strcmp( arg, names[i] )) return i;
    return -1;
}

int main( int argc, char **argv )
{
    static const unsigned all[] = {1000, 20000, 60000, 140000, 200000};
    unsigned only = argc > 1 ? strtoul( argv[1], NULL, 10 ) : 0, n;
    int only_how = argc > 2 ? pick( argv[2], hows, HOWS ) : -1, only_kind = argc > 3 ? pick( argv[3], kinds, KINDS ) : -1;
    int how, kind, failed, probed = 0;
    D3D11_TEXTURE2D_DESC td = {SIZE, SIZE, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                               D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_BLEND_DESC bd = {0};
    ID3DBlob *b;

    setvbuf( stdout, NULL, _IONBF, 0 );
    InterlockedExchange( &case_start, GetTickCount() );
    CreateThread( NULL, 0, guard, NULL, 0, NULL );

    check( D3D11CreateDevice( NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &dev, NULL, &imm ), "D3D11CreateDevice" );
    for (n = 0; n < SPREAD; n++)
    {
        check( ID3D11Device_CreateTexture2D( dev, &td, NULL, &tex[n] ), "CreateTexture2D" );
        check( ID3D11Device_CreateRenderTargetView( dev, (ID3D11Resource *)tex[n], NULL, &rtv[n] ), "CreateRenderTargetView" );
        check( ID3D11Device_CreateShaderResourceView( dev, (ID3D11Resource *)tex[n], NULL, &srv[n] ), "CreateShaderResourceView" );
    }
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check( ID3D11Device_CreateTexture2D( dev, &td, NULL, &staging ), "CreateTexture2D" );
    b = compile( "vs", "vs_5_0" );
    check( ID3D11Device_CreateVertexShader( dev, ID3D10Blob_GetBufferPointer( b ), ID3D10Blob_GetBufferSize( b ), NULL, &vs ), "vs" );
    b = compile( "chain", "ps_5_0" );
    check( ID3D11Device_CreatePixelShader( dev, ID3D10Blob_GetBufferPointer( b ), ID3D10Blob_GetBufferSize( b ), NULL, &ps_chain ), "chain" );
    b = compile( "one", "ps_5_0" );
    check( ID3D11Device_CreatePixelShader( dev, ID3D10Blob_GetBufferPointer( b ), ID3D10Blob_GetBufferSize( b ), NULL, &ps_one ), "one" );
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].SrcBlendAlpha = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    check( ID3D11Device_CreateBlendState( dev, &bd, &add ), "CreateBlendState" );

    failed = query_over_flush();
    for (n = 0; n < (only ? 1 : ARRAYSIZE(all)); n++)
    {
        unsigned passes = only ? only : all[n];
        if (passes > SAFE_PASSES && !probed++ && run( SAFE_PASSES, IMM, CLEAR ))
        {
            printf( "%u passes are lost: not trying %u\n", SAFE_PASSES, passes );
            return 1;
        }
        for (how = 0; how < HOWS; how++)
            for (kind = 0; kind < KINDS; kind++)
                if ((only_how < 0 || how == only_how) && (only_kind < 0 || kind == only_kind))
                    failed += run( passes, how, kind );
    }
    printf( "%d wrong\n", failed );
    return failed != 0;
}
