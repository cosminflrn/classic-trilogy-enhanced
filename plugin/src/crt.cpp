// CRT screen (switch "CRT screen"): CRT-Lottes drawn over each finished frame, right before it is shown (our Present
// hook). Replaces ReShade (v0.16.56 and older), whose start-up popup could not be turned off.
//
// The launcher sets CTE_CRT=1 when the switch is on. Each frame: the back buffer is copied into a texture (this also
// resolves MSAA), then one full-screen quad with crt.hlsl (compiled by CI into crt_ps.h) is drawn over the back buffer.
// The game's render state is saved and restored with a state block; the render target and depth buffer by hand.
// Everything in D3DPOOL_DEFAULT (and the state block) is released before Reset, or Reset fails.
//
// Settings as before: scanlines = half the screen height (at least 480), every screen column kept, aperture grille,
// slight curve, brightBoost III 1.25 / VC 1.05 / SA 1.1 (the shader has the rest).

#include <windows.h>
#include <d3d9.h>
#include <cstdlib>
#include <cstring>
#include "crt_ps.h"

void Log(const char* fmt, ...);

static bool g_on, g_failed;
static float g_boost = 1.0f;
static IDirect3DDevice9* g_dev;            // not referenced: only compared, to notice a new device
static IDirect3DTexture9* g_tex;
static IDirect3DSurface9* g_texSurf;
static IDirect3DStateBlock9* g_state;
static IDirect3DPixelShader9* g_shader;
static UINT g_w, g_h;
static D3DFORMAT g_fmt;

template <class T> static void Drop(T*& p) { if (p) { p->Release(); p = nullptr; } }

static void Fail(const char* what, HRESULT hr)
{
    g_failed = true;
    Log("CRT screen: couldn't %s (0x%08lX), the picture stays without it", what, (unsigned long)hr);
}

// From DllMain: on or off, and the game's brightBoost
void CrtStart()
{
    char crt[4] = "", game[16] = "";
    GetEnvironmentVariableA("CTE_CRT", crt, sizeof crt);
    GetEnvironmentVariableA("CTE_GAME", game, sizeof game);
    g_on = strcmp(crt, "1") == 0;
    if (!g_on) return;
    g_boost = strcmp(game, "gta3") == 0 ? 1.25f : strcmp(game, "gtavc") == 0 ? 1.05f : 1.1f;
    Log("CRT screen: on (brightBoost %.2f)", g_boost);
}

// Before Reset (and when the device changes): everything that would block it
void CrtRelease()
{
    Drop(g_texSurf);
    Drop(g_tex);
    Drop(g_state);
    g_w = g_h = 0;
}

struct Vertex { float x, y, z, rhw, u, v; };

// From the Present hook, before the frame is shown
void CrtDraw(IDirect3DDevice9* dev)
{
    if (!g_on || g_failed) return;
    if (dev != g_dev) { CrtRelease(); Drop(g_shader); g_dev = dev; }

    IDirect3DSurface9* back = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back) return;
    D3DSURFACE_DESC bd;
    back->GetDesc(&bd);

    HRESULT hr;
    if (!g_tex || bd.Width != g_w || bd.Height != g_h || bd.Format != g_fmt)
    {
        CrtRelease();
        if (FAILED(hr = dev->CreateTexture(bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_tex, nullptr)))
        { back->Release(); Fail("create its texture", hr); return; }
        g_tex->GetSurfaceLevel(0, &g_texSurf);
        if (FAILED(hr = dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        { back->Release(); CrtRelease(); Fail("create its state block", hr); return; }
        g_w = bd.Width; g_h = bd.Height; g_fmt = bd.Format;
        Log("CRT screen: drawing at %ux%u, %u scanlines", g_w, g_h, g_h / 2 > 480 ? g_h / 2 : 480);
    }
    if (!g_shader && FAILED(hr = dev->CreatePixelShader((const DWORD*)g_crt_ps, &g_shader)))
    { back->Release(); Fail("create its pixel shader", hr); return; }

    // The finished frame into our texture (a multisampled back buffer is resolved here)
    if (FAILED(dev->StretchRect(back, nullptr, g_texSurf, nullptr, D3DTEXF_NONE))) { back->Release(); return; }

    g_state->Capture();
    IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
    dev->GetRenderTarget(0, &rt);
    dev->GetDepthStencilSurface(&ds);
    dev->SetRenderTarget(0, back);
    dev->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 vp = { 0, 0, g_w, g_h, 0.0f, 1.0f };
    dev->SetViewport(&vp);

    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);

    dev->SetTexture(0, g_tex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

    float lines = (float)(g_h / 2 > 480 ? g_h / 2 : 480);
    float grid[4] = { (float)g_w, lines, (float)g_w, (float)g_h };
    float tone[4] = { g_boost, 0, 0, 0 };
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(g_shader);
    dev->SetPixelShaderConstantF(0, grid, 1);
    dev->SetPixelShaderConstantF(1, tone, 1);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

    // Pixel centres: D3D9 maps texels to pixels half a pixel off
    float r = g_w - 0.5f, b = g_h - 0.5f;
    Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
    if (SUCCEEDED(dev->BeginScene()))
    {
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
        dev->EndScene();
    }

    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    if (rt) rt->Release();
    if (ds) ds->Release();
    g_state->Apply();   // also the viewport, textures, shaders, constants and stream 0 the draw changed
    back->Release();
}
