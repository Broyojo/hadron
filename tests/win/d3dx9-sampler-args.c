/* D3DXCompileShader with samplers passed to user functions. A shader declares a sampler of one
 * type and passes it to a function parameter of another: a plain `sampler` to a `sampler2D`
 * parameter, as code written for typed samplers (NVIDIA's FXAA 3.11 among them) is called from
 * shaders that declare untyped ones. Each case is compiled for ps_3_0 and its result compared with
 * what Microsoft's d3dx9_35.dll (AUG2007_d3dx9_35_x86.cab in the DirectX redistributable) gives.
 * A case that compiles also prints the type its sampler has in the constant table, which is what
 * a game reads back.
 *
 * Usage: d3dx9-sampler-args.exe [d3dx9 dll] [-v]
 *   The dll defaults to d3dx9_35.dll. Microsoft's was run under Wine copied to another name
 *   (ms_d3dx9_35.dll), so that no load order could put Wine's own in its place.
 *   -v prints the compiler's messages for every case.
 * Exit status 0 when every case gives what Microsoft's compiler gives. */
#include <stdio.h>
#include <string.h>
#include <windows.h>

typedef struct { const char *Name, *Definition; } MACRO;
typedef struct buffer buffer;
struct buffer_vtbl
{
    HRESULT (WINAPI *QueryInterface)(buffer *, const GUID *, void **);
    ULONG (WINAPI *AddRef)(buffer *);
    ULONG (WINAPI *Release)(buffer *);
    void *(WINAPI *GetBufferPointer)(buffer *);
    DWORD (WINAPI *GetBufferSize)(buffer *);
};
struct buffer { const struct buffer_vtbl *vtbl; };

typedef HRESULT (WINAPI *compile_fn)(const char *, UINT, const MACRO *, void *, const char *,
        const char *, DWORD, buffer **, buffer **, void **);

/* The D3DXSHADER_CONSTANTTABLE layout of a compiled shader's CTAB comment. */
typedef struct { DWORD Size, Creator, Version, Constants, ConstantInfo, Flags, Target; } CTAB;
typedef struct { DWORD Name; WORD RegisterSet, RegisterIndex, RegisterCount, Reserved; DWORD TypeInfo, DefaultValue; } CTAB_CONSTANT;
typedef struct { WORD Class, Type, Rows, Columns, Elements, StructMembers; DWORD StructMemberInfo; } CTAB_TYPE;

static const char *type_name(WORD type)
{
    switch (type)
    {
        case 10: return "sampler";
        case 11: return "sampler1D";
        case 12: return "sampler2D";
        case 13: return "sampler3D";
        case 14: return "samplerCUBE";
        default: return "other";
    }
}

/* Writes "name:type ..." for the samplers in a shader's constant table. */
static void ctab_samplers(const DWORD *code, DWORD size, char *out, size_t out_size)
{
    const DWORD *p = code + 1, *end = code + size / 4;

    out[0] = 0;
    while (p < end && *p != 0x0000ffff)
    {
        if ((*p & 0xffff) == 0xfffe && p + 1 < end && p[1] == MAKEFOURCC('C', 'T', 'A', 'B'))
        {
            const char *base = (const char *)(p + 2);
            const CTAB *ctab = (const CTAB *)base;
            const CTAB_CONSTANT *c = (const CTAB_CONSTANT *)(base + ctab->ConstantInfo);
            DWORD i;

            for (i = 0; i < ctab->Constants; ++i)
            {
                const CTAB_TYPE *t = (const CTAB_TYPE *)(base + c[i].TypeInfo);
                size_t len = strlen(out);

                if (t->Class != 4) /* D3DXPC_OBJECT */
                    continue;
                snprintf(out + len, out_size - len, "%s%s:%s", len ? " " : "",
                        base + c[i].Name, type_name(t->Type));
            }
            return;
        }
        if ((*p & 0xffff) == 0xfffe)
            p += 1 + (*p >> 16);
        else
            ++p;
    }
}

struct test
{
    const char *name;
    const char *source;
    const char *entry;
    BOOL compiles;      /* what Microsoft's d3dx9_35 does */
    const char *ctab;   /* its constant table's samplers, when it compiles */
};

static const struct test tests[] =
{
    {
        "sampler to sampler2D parameter",
        "sampler s;\n"
        "float4 f(sampler2D t, float2 c) { return tex2D(t, c); }\n"
        "float4 main(float2 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", TRUE, "s:sampler2D",
    },
    {
        "sampler to sampler3D parameter",
        "sampler s;\n"
        "float4 f(sampler3D t, float3 c) { return tex3D(t, c); }\n"
        "float4 main(float3 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", TRUE, "s:sampler3D",
    },
    {
        "sampler to samplerCUBE parameter",
        "sampler s;\n"
        "float4 f(samplerCUBE t, float3 c) { return texCUBE(t, c); }\n"
        "float4 main(float3 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", TRUE, "s:samplerCUBE",
    },
    {
        "sampler2D to sampler parameter",
        "sampler2D s;\n"
        "float4 f(sampler t, float2 c) { return tex2D(t, c); }\n"
        "float4 main(float2 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", FALSE, NULL,
    },
    {
        "sampler2D to sampler3D parameter",
        "sampler2D s;\n"
        "float4 f(sampler3D t, float3 c) { return tex3D(t, c); }\n"
        "float4 main(float3 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", FALSE, NULL,
    },
    {
        "sampler to sampler2D parameter, three samplers in one call",
        "sampler a : register(s0);\n"
        "sampler b : register(s1);\n"
        "float4 f(float2 c, sampler2D t, sampler2D u, sampler2D v, float k)\n"
        "{ return tex2D(t, c) * k + tex2D(u, c) + tex2D(v, c); }\n"
        "float4 main(float2 c : TEXCOORD0) : COLOR { return f(c, a, b, a, 0.5); }\n",
        "main", TRUE, "a:sampler2D b:sampler2D",
    },
    {
        "sampler to sampler2D and sampler3D parameters",
        "sampler s;\n"
        "float4 f(sampler2D t, float2 c) { return tex2D(t, c); }\n"
        "float4 g(sampler3D t, float3 c) { return tex3D(t, c); }\n"
        "float4 main(float3 c : TEXCOORD0) : COLOR { return f(s, c.xy) + g(s, c); }\n",
        "main", FALSE, NULL,
    },
    {
        "overloads for sampler and sampler2D, given a sampler",
        "sampler s;\n"
        "float4 f(sampler t, float2 c) { return tex3D(t, c.xyy); }\n"
        "float4 f(sampler2D t, float2 c) { return tex2D(t, c); }\n"
        "float4 main(float2 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", TRUE, "s:sampler3D", /* the exact match, f(sampler) */
    },
    {
        "overloads for sampler2D and sampler3D, given a sampler",
        "sampler s;\n"
        "float4 f(sampler2D t, float3 c) { return tex2D(t, c.xy); }\n"
        "float4 f(sampler3D t, float3 c) { return tex3D(t, c); }\n"
        "float4 main(float3 c : TEXCOORD0) : COLOR { return f(s, c); }\n",
        "main", FALSE, NULL,
    },
    {
        "sampler array element to sampler2D parameter",
        "sampler s[2];\n"
        "float4 f(sampler2D t, float2 c) { return tex2D(t, c); }\n"
        "float4 main(float2 c : TEXCOORD0) : COLOR { return f(s[0], c) + f(s[1], c); }\n",
        "main", TRUE, "s:sampler2D",
    },
    {
        "empty source",
        "",
        "main", FALSE, NULL,
    },
};

int main(int argc, char **argv)
{
    const char *dll = "d3dx9_35.dll";
    unsigned int i, failures = 0;
    compile_fn compile;
    BOOL verbose = FALSE;
    HMODULE module;
    int a;

    setvbuf(stdout, NULL, _IONBF, 0);
    for (a = 1; a < argc; ++a)
    {
        if (!strcmp(argv[a], "-v"))
            verbose = TRUE;
        else
            dll = argv[a];
    }
    if (!(module = LoadLibraryA(dll)) || !(compile = (compile_fn)GetProcAddress(module, "D3DXCompileShader")))
    {
        printf("cannot load D3DXCompileShader from %s (%lu)\n", dll, GetLastError());
        return 2;
    }

    for (i = 0; i < sizeof(tests) / sizeof(*tests); ++i)
    {
        const struct test *t = &tests[i];
        buffer *shader = NULL, *messages = NULL;
        char samplers[256] = "";
        BOOL ok;
        HRESULT hr;

        hr = compile(t->source, strlen(t->source), NULL, NULL, t->entry, "ps_3_0", 0,
                &shader, &messages, NULL);
        if (SUCCEEDED(hr) && shader)
            ctab_samplers(shader->vtbl->GetBufferPointer(shader), shader->vtbl->GetBufferSize(shader),
                    samplers, sizeof(samplers));
        ok = SUCCEEDED(hr) == t->compiles && (!t->compiles || !strcmp(samplers, t->ctab));
        printf("%-58s hr %#010lx %-24s %s\n", t->name, hr, samplers, ok ? "ok" : "FAIL");
        if ((verbose || !ok) && messages)
            printf("    %.*s\n", (int)messages->vtbl->GetBufferSize(messages),
                    (const char *)messages->vtbl->GetBufferPointer(messages));
        if (!ok)
            ++failures;
        if (shader)
            shader->vtbl->Release(shader);
        if (messages)
            messages->vtbl->Release(messages);
    }
    printf("%u failure(s)\n", failures);
    return failures ? 1 : 0;
}
