// Target outline para WoW 3.3.5a (12340) - proxy d3d9.dll
// Compilar (MinGW-w64, 32 bits):
//   i686-w64-mingw32-g++ -shared -O2 -static -static-libgcc -static-libstdc++ \
//       -Wl,--kill-at -o d3d9.dll d3d9_outline.cpp
// Visual Studio: proyecto DLL x86, sin librerias extra.
// Instalar: copiar d3d9.dll junto a Wow.exe. Requiere d3dx9_43.dll (DirectX June 2010 runtime).
//
// SIN PROBAR contra tu cliente. Los offsets de abajo son los habituales de 12340;
// si el contorno aparece desplazado o no aparece, verifica los offsets / la matriz de camara.

#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdint.h>

// ---------------- Configuracion ----------------
static const float OUTLINE_R = 1.0f, OUTLINE_G = 0.85f, OUTLINE_B = 0.0f; // amarillo
static const float EDGE_THRESHOLD = 0.12f;  // sensibilidad del borde (menor = mas bordes)
static const float UNIT_HEIGHT    = 2.2f;   // altura en yardas usada para el recuadro
static const float PADDING        = 1.25f;  // margen extra del recuadro

// ---------------- Offsets 3.3.5a 12340 ----------------
#define OFF_TARGET_GUID   0x00BD07B0  // u64
#define OFF_CLIENTCONN    0x00C79CE0
#define OFF_OBJMGR        0x2ED0
#define OFF_FIRSTOBJ      0xAC
#define OFF_NEXTOBJ       0x3C
#define OFF_OBJ_GUID      0x30
#define OFF_UNIT_POS      0x798       // x,y,z float
#define OFF_CAMPTR1       0x00B7436C
#define OFF_CAMPTR2       0x7E20
#define OFF_CAM_POS       0x08        // 3 floats
#define OFF_CAM_MATRIX    0x14        // 9 floats: fwd(0-2), left(3-5), up(6-8)
#define OFF_CAM_FOV       0x40        // float, radianes (vertical)

template <class T> static bool rd(uintptr_t a, T& out) {
    if (!a || IsBadReadPtr((void*)a, sizeof(T))) return false;
    out = *(T*)a; return true;
}

static bool GetTargetPos(float p[3]) {
    uint64_t tg = 0;
    if (!rd(OFF_TARGET_GUID, tg) || !tg) return false;
    uint32_t conn, mgr, obj;
    if (!rd(OFF_CLIENTCONN, conn) || !rd(conn + OFF_OBJMGR, mgr) || !rd(mgr + OFF_FIRSTOBJ, obj)) return false;
    for (int i = 0; i < 4096 && obj && !(obj & 1); i++) {
        uint64_t g = 0;
        if (rd(obj + OFF_OBJ_GUID, g) && g == tg) {
            return rd(obj + OFF_UNIT_POS, p[0]) && rd(obj + OFF_UNIT_POS + 4, p[1]) && rd(obj + OFF_UNIT_POS + 8, p[2]);
        }
        if (!rd(obj + OFF_NEXTOBJ, obj)) return false;
    }
    return false;
}

static bool WorldToScreen(const float w[3], float W, float H, float& sx, float& sy) {
    uint32_t c1, cam;
    if (!rd(OFF_CAMPTR1, c1) || !rd(c1 + OFF_CAMPTR2, cam) || !cam) return false;
    float pos[3], m[9], fov;
    for (int i = 0; i < 3; i++) if (!rd(cam + OFF_CAM_POS + i * 4, pos[i])) return false;
    for (int i = 0; i < 9; i++) if (!rd(cam + OFF_CAM_MATRIX + i * 4, m[i])) return false;
    if (!rd(cam + OFF_CAM_FOV, fov) || fov <= 0.01f) return false;
    float d[3] = { w[0] - pos[0], w[1] - pos[1], w[2] - pos[2] };
    float f = d[0]*m[0] + d[1]*m[1] + d[2]*m[2];
    if (f <= 0.1f) return false;
    float l = d[0]*m[3] + d[1]*m[4] + d[2]*m[5];
    float u = d[0]*m[6] + d[1]*m[7] + d[2]*m[8];
    float th = tanf(fov * 0.5f), asp = W / H;
    float nx = -l / (f * th * asp);   // +Y es oeste en WoW: "left" -> invertir
    float ny =  u / (f * th);
    sx = (nx * 0.5f + 0.5f) * W;
    sy = (0.5f - ny * 0.5f) * H;
    return true;
}

// ---------------- Shader (ps_2_0, Sobel sobre luminancia) ----------------
static const char* PS_SRC =
"sampler2D s0 : register(s0);\n"
"float4 c0 : register(c0);\n" // xy = texel size, z = threshold
"float4 c1 : register(c1);\n" // color
"float L(float2 uv){ return dot(tex2D(s0,uv).rgb, float3(0.299,0.587,0.114)); }\n"
"float4 main(float2 uv : TEXCOORD0, float2 lc : TEXCOORD1) : COLOR {\n"
"  float2 t = c0.xy;\n"
"  float a=L(uv+float2(-t.x,-t.y)), b=L(uv+float2(0,-t.y)), c=L(uv+float2(t.x,-t.y));\n"
"  float d=L(uv+float2(-t.x,0)),                              f=L(uv+float2(t.x,0));\n"
"  float g=L(uv+float2(-t.x,t.y)),  h=L(uv+float2(0,t.y)),  i=L(uv+float2(t.x,t.y));\n"
"  float gx=(c+2*f+i)-(a+2*d+g), gy=(g+2*h+i)-(a+2*b+c);\n"
"  float e=sqrt(gx*gx+gy*gy);\n"
"  float edge=saturate((e-c0.z)/c0.z);\n"
"  float r=length(lc*2-1);\n"            // mascara eliptica
"  float m=saturate((1.0-r)*6.0);\n"
"  return float4(c1.rgb, edge*m);\n"
"}\n";

struct IBuf : IUnknown { virtual void* STDMETHODCALLTYPE GetBufferPointer() = 0; virtual DWORD STDMETHODCALLTYPE GetBufferSize() = 0; };
typedef HRESULT (WINAPI *PFN_Compile)(LPCSTR, UINT, const void*, void*, LPCSTR, LPCSTR, DWORD, IBuf**, IBuf**, void**);

// ---------------- Estado ----------------
typedef HRESULT (STDMETHODCALLTYPE *EndScene_t)(IDirect3DDevice9*);
typedef HRESULT (STDMETHODCALLTYPE *Reset_t)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
typedef HRESULT (STDMETHODCALLTYPE *CreateDevice_t)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
typedef IDirect3D9* (WINAPI *Create9_t)(UINT);

static EndScene_t oEndScene; static Reset_t oReset; static CreateDevice_t oCreateDevice;
static IDirect3DTexture9* g_tex; static IDirect3DPixelShader9* g_ps; static UINT g_w, g_h;
static bool g_psTried;

static void Release() {
    if (g_tex) { g_tex->Release(); g_tex = 0; }
    if (g_ps)  { g_ps->Release();  g_ps = 0; }
    g_psTried = false; g_w = g_h = 0;
}

static void PatchVT(void** vt, int idx, void* fn, void** orig) {
    DWORD old; VirtualProtect(&vt[idx], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
    if (!*orig) *orig = vt[idx];
    vt[idx] = fn;
    VirtualProtect(&vt[idx], sizeof(void*), old, &old);
}

static bool EnsureResources(IDirect3DDevice9* dev, UINT w, UINT h) {
    if (!g_ps && !g_psTried) {
        g_psTried = true;
        HMODULE dx = LoadLibraryA("d3dx9_43.dll");
        PFN_Compile comp = dx ? (PFN_Compile)GetProcAddress(dx, "D3DXCompileShader") : 0;
        if (comp) {
            IBuf *code = 0, *err = 0;
            if (SUCCEEDED(comp(PS_SRC, (UINT)strlen(PS_SRC), 0, 0, "main", "ps_2_0", 0, &code, &err, 0)) && code) {
                dev->CreatePixelShader((DWORD*)code->GetBufferPointer(), &g_ps);
                code->Release();
            }
            if (err) err->Release();
        }
    }
    if (!g_ps) return false;
    if (!g_tex || g_w != w || g_h != h) {
        if (g_tex) { g_tex->Release(); g_tex = 0; }
        if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_tex, 0))) return false;
        g_w = w; g_h = h;
    }
    return true;
}

struct V { float x, y, z, rhw, u, v, lu, lv; };

static void DrawOutline(IDirect3DDevice9* dev) {
    float tp[3];
    if (!GetTargetPos(tp)) return;

    IDirect3DSurface9* bb = 0;
    if (FAILED(dev->GetRenderTarget(0, &bb)) || !bb) return;
    D3DSURFACE_DESC sd; bb->GetDesc(&sd);
    float W = (float)sd.Width, H = (float)sd.Height;

    float fx, fy, hx, hy, head[3] = { tp[0], tp[1], tp[2] + UNIT_HEIGHT };
    if (!WorldToScreen(tp, W, H, fx, fy) || !WorldToScreen(head, W, H, hx, hy)) { bb->Release(); return; }

    float ph = fabsf(fy - hy) * PADDING, pw = ph * 0.7f;
    float cx = fx, cy = (fy + hy) * 0.5f;
    float x0 = cx - pw * 0.5f, x1 = cx + pw * 0.5f, y0 = cy - ph * 0.5f, y1 = cy + ph * 0.5f;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
    if (x1 - x0 < 4 || y1 - y0 < 4) { bb->Release(); return; }

    if (!EnsureResources(dev, sd.Width, sd.Height)) { bb->Release(); return; }

    IDirect3DSurface9* ts = 0;
    g_tex->GetSurfaceLevel(0, &ts);
    RECT r = { (LONG)x0, (LONG)y0, (LONG)x1, (LONG)y1 };
    bool ok = ts && SUCCEEDED(dev->StretchRect(bb, &r, ts, &r, D3DTEXF_NONE));
    if (ts) ts->Release();
    bb->Release();
    if (!ok) return;

    IDirect3DStateBlock9* sb = 0;
    dev->CreateStateBlock(D3DSBT_ALL, &sb);
    if (sb) sb->Capture();

    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetVertexShader(0);
    dev->SetPixelShader(g_ps);
    dev->SetTexture(0, g_tex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX2);

    float c0[4] = { 1.0f / W, 1.0f / H, EDGE_THRESHOLD, 0 };
    float c1[4] = { OUTLINE_R, OUTLINE_G, OUTLINE_B, 1 };
    dev->SetPixelShaderConstantF(0, c0, 1);
    dev->SetPixelShaderConstantF(1, c1, 1);

    float u0 = x0 / W, u1 = x1 / W, v0 = y0 / H, v1 = y1 / H;
    V q[4] = {
        { x0 - 0.5f, y0 - 0.5f, 0, 1, u0, v0, 0, 0 },
        { x1 - 0.5f, y0 - 0.5f, 0, 1, u1, v0, 1, 0 },
        { x0 - 0.5f, y1 - 0.5f, 0, 1, u0, v1, 0, 1 },
        { x1 - 0.5f, y1 - 0.5f, 0, 1, u1, v1, 1, 1 },
    };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));

    dev->SetTexture(0, 0);
    if (sb) { sb->Apply(); sb->Release(); }
}

static HRESULT STDMETHODCALLTYPE hkEndScene(IDirect3DDevice9* d) {
    DrawOutline(d);
    return oEndScene(d);
}
static HRESULT STDMETHODCALLTYPE hkReset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* p) {
    Release();
    return oReset(d, p);
}
static HRESULT STDMETHODCALLTYPE hkCreateDevice(IDirect3D9* d3d, UINT a, D3DDEVTYPE t, HWND w, DWORD f, D3DPRESENT_PARAMETERS* p, IDirect3DDevice9** out) {
    HRESULT hr = oCreateDevice(d3d, a, t, w, f, p, out);
    if (SUCCEEDED(hr) && out && *out) {
        void** vt = *(void***)(*out);
        PatchVT(vt, 42, (void*)hkEndScene, (void**)&oEndScene);
        PatchVT(vt, 16, (void*)hkReset, (void**)&oReset);
    }
    return hr;
}

// ---------------- Proxy ----------------
extern "C" __declspec(dllexport) IDirect3D9* WINAPI Direct3DCreate9(UINT ver) {
    static HMODULE real = 0;
    if (!real) {
        char path[MAX_PATH]; GetSystemDirectoryA(path, MAX_PATH);
        lstrcatA(path, "\\d3d9.dll");
        real = LoadLibraryA(path);
    }
    Create9_t fn = real ? (Create9_t)GetProcAddress(real, "Direct3DCreate9") : 0;
    if (!fn) return 0;
    IDirect3D9* d3d = fn(ver);
    if (d3d) PatchVT(*(void***)d3d, 16, (void*)hkCreateDevice, (void**)&oCreateDevice);
    return d3d;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h);
    return TRUE;
}
