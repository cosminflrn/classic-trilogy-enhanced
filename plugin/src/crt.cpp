// CRT screen (switch "CRT screen"): CRT-Lottes drawn over each finished frame, right before it is shown (our Present
// hook). Replaces ReShade (v0.16.56 and older), whose start-up popup could not be turned off.
//
// The launcher sets CTE_CRT=1 when the switch is on. Each frame: the back buffer is copied into a texture (this also
// resolves MSAA), then one full-screen quad with crt.hlsl (compiled by CI into crt_ps.h) is drawn over the back buffer.
// The game's render state is saved and restored with a state block; the render target and depth buffer by hand.
// Everything in D3DPOOL_DEFAULT (and the state block) is released before Reset, or Reset fails.
//
// The game's picture gets its colours right before the HUD is drawn (CrtBeforeHud, called by the game itself: play.inl hooks its
// call to Render2dStuff): black level, the brightness curve (the menu's Brightness row), contrast and colour. So the
// HUD, the radar, the map and the menus stay exactly as the game draws them (owner, 2026-12-18: III's menus and icons and SA's map
// icons too bright). Only if that hook isn't there, the pass at Present does it, over everything. Also here: the black cover of a
// quick load, and the line of text over the map and controls pages.
//
// Settings as before: scanlines = half the screen height (at least 480), every screen column kept, aperture grille,
// no curve (the shader has the rest). The CRT itself keeps the light as it was (brightBoost 1.055: a flat colour comes out as bright as it
// went in, on average): the HUD, map, icons and menus look as the game drew them (owner, 2026-12-18: still too bright and whitish in
// all three; III's boost 1.25 made them 43% brighter). The game's picture keeps the old per-game boost (III 1.25, VC 1.05; SA none since v0.39.0),
// given under the HUD instead (CrtBeforeHud: x boost / 1.055).

#include <windows.h>
#include <d3d9.h>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <utility>
#include "crt_ps.h"
#include "bright_ps.h"
#include "down_ps.h"
#include "up_ps.h"
#include "small_ps.h"
#include "mean_ps.h"
#include "light_ps.h"
#include "shade_ps.h"
#include "soften_ps.h"
#include "dim_ps.h"
#include "wet_ps.h"
#include "spread_ps.h"
#include "gleam_ps.h"
#include "cast_ps.h"

void Log(const char* fmt, ...);
float PictureGamma();              // play.inl: 1 = nothing to do
bool CoverFrame();
float EaseDark();                  // reload.inl
bool EaseIn();                     // play.inl
int ShadowLights(float (*out)[5], int most);   // play.inl: the sun and the lamps
int ShadowBoxes(float (*out)[12], int most, const float* eye); void ShadowsDrawn();   // play.inl: cars and people; ours are there, the game's own can go
const uint8_t* WetGround(const float* eye);   // play.inl: what the ground is made of, 96 x 96 (null: not known)
float RoadsWet();                  // play.inl: 0..1, the game's own; 0 indoors and in tunnels
static bool g_black;               // this frame is all black
const wchar_t* OverlayText();
int HoldPicture();    // 1: the menu just opened, the last picture of the game stays up; 2: the game is back, the picture from before the pause
static bool g_preHudBroke;   // it couldn't make what it needs for that
bool UnderHudGone();         // play.inl
bool g_preHud;        // play.inl: the game calls CrtBeforeHud every frame it draws itself
bool GameShown();     // no menu: the next frame may be the one the pause menu blurs

static bool g_on, g_failed;

// Realistic light (light.hlsl; option "real", CTE_REAL): under the HUD, after the colours. Its textures: the glow's steps, half the size each time
// (down and up), the small picture, and the average colour, one pixel that follows the last ones.
static const int GlowSteps = 6;
struct Pane { IDirect3DTexture9* tex = nullptr; IDirect3DSurface9* surf = nullptr; UINT w = 0, h = 0; };
static bool g_light, g_shade, g_wet;   // soft shade, wet roads: further down
static Pane g_down[GlowSteps], g_up[GlowSteps], g_small, g_wide, g_mean;
static IDirect3DPixelShader9 *g_lightShaders[5];    // down, up, small, mean, light
static bool g_meanNew;
static float g_glow = 0.30f, g_depth = 0.12f;
static const float Neutral = 1.055f;       // the CRT's brightBoost that keeps a flat colour's light (aperture grille, scanlines, bloom)
static IDirect3DDevice9* g_dev;            // not referenced: only compared, to notice a new device
static IDirect3DTexture9* g_tex;
static IDirect3DSurface9* g_texSurf;
static IDirect3DTexture9* g_pause;         // the game's picture from right before the pause menu
static IDirect3DSurface9* g_pauseSurf;
static bool g_paused;                      // g_pause holds it
static IDirect3DStateBlock9* g_state;
static IDirect3DPixelShader9 *g_shader, *g_brightShader;
static IDirect3DTexture9* g_scene;          // the game's picture before the HUD (CrtBeforeHud)
static IDirect3DSurface9* g_sceneSurf;
static IDirect3DStateBlock9* g_sceneState;
static UINT g_sw, g_sh;
static D3DFORMAT g_sfmt;
static IDirect3DTexture9* g_text;   // the overlay line, as white letters with alpha
static UINT g_textW, g_textH, g_textFor;
static const wchar_t* g_textOf;
static bool g_have;    // g_tex holds the game's last picture, as the game drew it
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
    char crt[4] = "";
    GetEnvironmentVariableA("CTE_CRT", crt, sizeof crt);
    g_on = strcmp(crt, "1") == 0;
    char real[4] = "";   // the launcher's choice (owner, 2027-01-01: "PC, PS2 or SHADER"): 1 = Shader, all of it; 2 = PS2 and 0 = PC, nothing of ours
    GetEnvironmentVariableA("CTE_REAL", real, sizeof real);
    g_light = g_shade = g_wet = strcmp(real, "1") == 0;
    Log("Graphics: %s", g_light ? "Shader" : strcmp(real, "2") == 0 ? "PS2" : "PC");
    if (g_on) Log("CRT screen: on");
}

static void Drop(Pane& p) { Drop(p.surf); Drop(p.tex); p.w = p.h = 0; }
static void LightRelease() { for (Pane& p : g_down) Drop(p); for (Pane& p : g_up) Drop(p); Drop(g_small); Drop(g_wide); Drop(g_mean); }
static void ShadeRelease();
static void DropShade();
// Before Reset (and when the device changes): everything that would block it
void CrtRelease()
{
    LightRelease();
    ShadeRelease();
    Drop(g_texSurf);
    Drop(g_tex);
    Drop(g_pauseSurf);
    Drop(g_pause);
    g_paused = false;
    Drop(g_state);
    Drop(g_text);
    Drop(g_sceneSurf);
    Drop(g_scene);
    Drop(g_sceneState);
    g_sw = g_sh = 0;
    g_textOf = nullptr;
    g_w = g_h = 0;
    g_have = false;
}

struct Vertex { float x, y, z, rhw, u, v; };

// The line of text, drawn by Windows into a texture (Arial bold, 1/40 of the screen's height)
static bool MakeText(IDirect3DDevice9* dev, const wchar_t* text, UINT screenW, UINT screenH)
{
    if (g_text && g_textOf == text && g_textFor == screenH) return true;
    Drop(g_text);
    g_textOf = text; g_textFor = screenH;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HFONT font = CreateFontW(-(int)(screenH / 40), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, VARIABLE_PITCH, L"Arial");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SIZE sz = {};
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    UINT w = (UINT)sz.cx + 8, h = (UINT)sz.cy + 8;
    if (w > screenW) w = screenW;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = (LONG)w; bi.bmiHeader.biHeight = -(LONG)h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bmp && bits)
    {
        HGDIOBJ oldBmp = SelectObject(dc, bmp);
        memset(bits, 0, w * h * 4);
        SetTextColor(dc, RGB(255, 255, 255)); SetBkMode(dc, TRANSPARENT);
        TextOutW(dc, 4, 4, text, (int)wcslen(text));
        GdiFlush();
        IDirect3DTexture9* sys = nullptr;
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) && SUCCEEDED(sys->LockRect(0, &lr, nullptr, 0)))
        {
            for (UINT y = 0; y < h; y++)
            {
                const DWORD* from = (const DWORD*)bits + y * w;
                DWORD* to = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
                for (UINT x = 0; x < w; x++) to[x] = ((from[x] & 0xFF) << 24) | 0xFFFFFF;
            }
            sys->UnlockRect(0);
            ok = SUCCEEDED(dev->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_text, nullptr)) && SUCCEEDED(dev->UpdateTexture(sys, g_text));
        }
        if (sys) sys->Release();
        SelectObject(dc, oldBmp);
    }
    if (bmp) DeleteObject(bmp);
    SelectObject(dc, oldFont);
    DeleteObject(font);
    DeleteDC(dc);
    g_textW = w; g_textH = h;
    if (!ok) Drop(g_text);
    return ok;
}

struct TextVertex { float x, y, z, rhw; D3DCOLOR c; float u, v; };
static void DrawLine(IDirect3DDevice9* dev, UINT screenW, UINT screenH)
{
    dev->SetPixelShader(nullptr);
    dev->SetTexture(0, g_text);
    dev->SetTexture(1, nullptr);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    float x = (float)screenW - g_textW - screenH / 40.0f - 0.5f, y = (float)(screenH - g_textH - screenH / 120) - 0.5f;
    float shadow = screenH > 1200 ? 3.0f : 2.0f;
    for (int i = 0; i < 2; i++)
    {
        float ox = i ? x : x + shadow, oy = i ? y : y + shadow;
        D3DCOLOR c = i ? D3DCOLOR_ARGB(255, 225, 225, 225) : D3DCOLOR_ARGB(255, 0, 0, 0);
        TextVertex q[4] = { { ox, oy, 0, 1, c, 0, 0 }, { ox + g_textW, oy, 0, 1, c, 1, 0 }, { ox, oy + g_textH, 0, 1, c, 0, 1 }, { ox + g_textW, oy + g_textH, 0, 1, c, 1, 1 } };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(TextVertex));
    }
}

// From the Present hook, before the frame is shown
void CrtDraw(IDirect3DDevice9* dev)
{
    bool cover = CoverFrame(); g_black = cover && !g_failed;
    float gamma = PictureGamma();
    const wchar_t* text = OverlayText();
    int held = HoldPicture();
    bool tone = gamma < 0.995f || gamma > 1.005f || g_preHud;   // the last: the picture is kept for the pause menu even when nothing changes it
    // The colours go under the HUD, so the menus and loading pictures never get them. Not in the first seconds either, before the game is hooked
    // for it: the loading picture started brighter and dimmed on the way (owner, 2026-12-30). At the end of the frame only when it can't be done.
    bool under = g_preHud || !(g_preHudBroke || UnderHudGone());
    if (under) gamma = 1;   // this pass only keeps the picture for the pause then
    if (g_failed || (!g_on && !cover && !tone && !text && !(g_dev != dev && (g_light || g_shade || g_wet)))) return;   // the light and the shade need the device too
    if (dev != g_dev) { CrtRelease(); Drop(g_shader); Drop(g_brightShader); for (auto& s : g_lightShaders) Drop(s); DropShade(); g_dev = dev; }

    IDirect3DSurface9* back = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back) return;
    if (cover) { dev->ColorFill(back, nullptr, D3DCOLOR_XRGB(0, 0, 0)); back->Release(); return; }
    D3DSURFACE_DESC bd;
    back->GetDesc(&bd);

    HRESULT hr;
    if (!g_tex || bd.Width != g_w || bd.Height != g_h || bd.Format != g_fmt)
    {
        CrtRelease();
        if (FAILED(hr = dev->CreateTexture(bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_tex, nullptr)))
        { back->Release(); Fail("create its texture", hr); return; }
        g_tex->GetSurfaceLevel(0, &g_texSurf);
        if (SUCCEEDED(dev->CreateTexture(bd.Width, bd.Height, 1, D3DUSAGE_RENDERTARGET, bd.Format, D3DPOOL_DEFAULT, &g_pause, nullptr))) g_pause->GetSurfaceLevel(0, &g_pauseSurf);
        if (FAILED(hr = dev->CreateStateBlock(D3DSBT_ALL, &g_state)))
        { back->Release(); CrtRelease(); Fail("create its state block", hr); return; }
        g_w = bd.Width; g_h = bd.Height; g_fmt = bd.Format;
        if (g_on) Log("CRT screen: drawing at %ux%u, %u scanlines", g_w, g_h, g_h / 2 > 480 ? g_h / 2 : 480);
    }
    if (g_on && !g_shader && FAILED(hr = dev->CreatePixelShader((const DWORD*)g_crt_ps, &g_shader)))
    { back->Release(); Fail("create its pixel shader", hr); return; }
    if (!g_on && !g_brightShader && FAILED(hr = dev->CreatePixelShader((const DWORD*)g_bright_ps, &g_brightShader)))
    { back->Release(); Fail("create the brightness shader", hr); return; }
    if (text && !MakeText(dev, text, g_w, g_h)) text = nullptr;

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

    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexShader(nullptr);

    if (text && SUCCEEDED(dev->BeginScene())) { DrawLine(dev, g_w, g_h); dev->EndScene(); dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); }

    // The game's last picture is kept when the menu opens, and shown again for the first frames after it
    if (held == 1 && g_have && !g_paused && g_pauseSurf) g_paused = SUCCEEDED(dev->StretchRect(g_texSurf, nullptr, g_pauseSurf, nullptr, D3DTEXF_NONE));
    if (held == 2 && !(g_paused && SUCCEEDED(dev->StretchRect(g_pauseSurf, nullptr, g_texSurf, nullptr, D3DTEXF_NONE)))) held = 0;
    if (held == 0 && GameShown()) g_paused = false;
    bool hold = held != 0;

    // The finished frame into our texture (a multisampled back buffer is resolved here)
    if ((g_on || tone) && ((hold && g_have) || SUCCEEDED(dev->StretchRect(back, nullptr, g_texSurf, nullptr, D3DTEXF_NONE))))
    {
        g_have = true;
        float lines = (float)(g_h / 2 > 480 ? g_h / 2 : 480);
        float grid[4] = { (float)g_w, lines, (float)g_w, (float)g_h };
        float tones[4] = { Neutral, gamma, 0, 0 };
        dev->SetTexture(0, g_tex);
        dev->SetPixelShader(g_on ? g_shader : g_brightShader);
        dev->SetPixelShaderConstantF(0, grid, 1);
        dev->SetPixelShaderConstantF(1, tones, 1);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);

        // Pixel centres: D3D9 maps texels to pixels half a pixel off
        float r = g_w - 0.5f, b = g_h - 0.5f;
        Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
        if (SUCCEEDED(dev->BeginScene()))
        {
            dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
            dev->EndScene();
        }
    }

    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    if (rt) rt->Release();
    if (ds) ds->Release();
    g_state->Apply();   // also the viewport, textures, shaders, constants and stream 0 the draw changed
    back->Release();
}

static bool MakePane(IDirect3DDevice9* dev, Pane& p, UINT w, UINT h)
{
    w = w ? w : 1; h = h ? h : 1;
    if (p.tex && p.w == w && p.h == h) return true;
    Drop(p);
    if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &p.tex, nullptr))) return false;
    p.tex->GetSurfaceLevel(0, &p.surf); p.w = w; p.h = h;
    return p.surf != nullptr;
}
static void Fill(IDirect3DDevice9* dev, IDirect3DSurface9* to, UINT w, UINT h, int shader, const float (&size)[4], const float (&set)[4])
{
    dev->SetRenderTarget(0, to);
    D3DVIEWPORT9 vp = { 0, 0, w, h, 0.0f, 1.0f };
    dev->SetViewport(&vp);
    dev->SetPixelShader(g_lightShaders[shader]);
    dev->SetPixelShaderConstantF(0, size, 1);
    dev->SetPixelShaderConstantF(1, set, 1);
    float r = w - 0.5f, b = h - 0.5f;
    Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
}
// The picture (rt, w x h) with its light; g_scene gets a copy of it. The caller has saved the state and set it for a plain full-screen draw.
static bool LightUp(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT w, UINT h)
{
    static const BYTE* const code[5] = { g_down_ps, g_up_ps, g_small_ps, g_mean_ps, g_light_ps };
    for (int i = 0; i < 5; i++) if (!g_lightShaders[i] && FAILED(dev->CreatePixelShader((const DWORD*)code[i], &g_lightShaders[i]))) return false;
    for (int i = 0; i < GlowSteps; i++) if (!MakePane(dev, g_down[i], w >> (i + 1), h >> (i + 1)) || (i < GlowSteps - 1 && !MakePane(dev, g_up[i], w >> (i + 1), h >> (i + 1)))) return false;
    g_meanNew = g_meanNew || !g_mean.tex;
    if (!MakePane(dev, g_small, w / 8, h / 8) || !MakePane(dev, g_wide, w / 16, h / 16) || !MakePane(dev, g_mean, 1, 1)) return false;
    if (FAILED(dev->StretchRect(rt, nullptr, g_sceneSurf, nullptr, D3DTEXF_NONE))) return false;
    IDirect3DSurface9* ds = nullptr;
    dev->GetDepthStencilSurface(&ds);
    dev->SetDepthStencilSurface(nullptr);
    for (DWORD s = 0; s < 4; s++)
    {
        dev->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
        dev->SetTexture(s, nullptr);
    }
    const Pane* from = nullptr;
    for (int i = 0; i < GlowSteps; i++)
    {
        float size[4] = { 1.0f / (from ? from->w : w), 1.0f / (from ? from->h : h), 0, 0 }, set[4] = { from ? 0.0f : 1.0f, 0, 0, 0 };
        dev->SetTexture(0, from ? from->tex : g_scene);
        Fill(dev, g_down[i].surf, g_down[i].w, g_down[i].h, 0, size, set);
        from = &g_down[i];
    }
    for (int i = GlowSteps - 2; i >= 0; i--)                                         // wide ones count more: a lens, not a halo
    {
        const Pane& low = i == GlowSteps - 2 ? g_down[i + 1] : g_up[i + 1];
        float size[4] = { 0, 0, 1.0f / low.w, 1.0f / low.h }, set[4] = { 0.62f, 0, 0, 0 };
        dev->SetTexture(0, g_down[i].tex); dev->SetTexture(1, low.tex);
        Fill(dev, g_up[i].surf, g_up[i].w, g_up[i].h, 1, size, set);
    }
    dev->SetTexture(1, nullptr);
    { float size[4] = { 1.0f / w, 1.0f / h, 0, 0 }, set[4] = {}; dev->SetTexture(0, g_scene); Fill(dev, g_small.surf, g_small.w, g_small.h, 2, size, set); }
    { float size[4] = { 1.0f / g_small.w, 1.0f / g_small.h, 0, 0 }, set[4] = {}; dev->SetTexture(0, g_small.tex); Fill(dev, g_wide.surf, g_wide.w, g_wide.h, 0, size, set); }
    {
        float size[4] = {}, set[4] = { g_meanNew ? 1.0f : 0.05f, 0, 0, 0 };          // about a second to follow
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE); dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA); dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetTexture(0, g_wide.tex); Fill(dev, g_mean.surf, 1, 1, 3, size, set);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        g_meanNew = false;
    }
    static unsigned picture; picture++;
    float size[4] = { 1.0f / w, 1.0f / h, 1.0f / g_wide.w, 1.0f / g_wide.h }, set[4] = { g_glow, g_depth, 0, (picture % 64) / 64.0f };
    dev->SetTexture(0, g_scene); dev->SetTexture(1, g_up[0].tex); dev->SetTexture(2, g_wide.tex); dev->SetTexture(3, g_mean.tex);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT); dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    Fill(dev, rt, w, h, 4, size, set);
    for (DWORD s = 0; s < 4; s++) dev->SetTexture(s, nullptr);                         // or the next picture draws into a texture that's still set
    dev->SetDepthStencilSurface(ds);
    if (ds) ds->Release();
    return true;
}

// ---- soft shade (shade.hlsl; option "real", CTE_REAL): under the HUD, before the light, from the game's depth buffer ----
// The depth buffer is multisampled, and Direct3D 9 itself can't read one. Every card's maker has a way to copy it into a texture ("INTZ"):
// AMD's and Intel's is a magic value for a render state ("RESZ"), NVIDIA's a call of its own (nvapi.dll: NvAPI_D3D9_StretchRectEx). g_dev is the
// system's own device (the hook on Present sits there, under dxwrapper), which NVIDIA's call needs. A driver that crashes on it must not do so at every start:
// a file next to cte.log is written before the first try and removed after thirty pictures; if it's there at the start, no more tries with this version.
static int g_depthWay;                       // 0: not known yet, 1: RESZ, 2: NVIDIA
static IDirect3DTexture9* g_deep;            // INTZ
static UINT g_deepW, g_deepH;
static Pane g_shadeA, g_shadeB;
static IDirect3DPixelShader9* g_shadeShaders[7];   // shade, soften, dim; wet, spread, gleam; cast
static IDirect3DTexture9 *g_boxes, *g_groundTex;   // what play.inl knows, for the shaders
static IDirect3DSurface9* g_deepFrom;        // NVIDIA: the depth buffer it knows
static int(__cdecl *g_nvAdd)(IDirect3DResource9*), (__cdecl *g_nvDrop)(IDirect3DResource9*), (__cdecl *g_nvCopy)(IDirect3DDevice9*, IDirect3DResource9*, const RECT*, IDirect3DResource9*, const RECT*, D3DTEXTUREFILTERTYPE);
static float g_sunDark = 0.75f, g_sunReach = 7, g_lampDark = 0.6f;   // shadows: how dark, how long (m)
static float g_wetStrength = 1.0f, g_wetEnd = 90;
static float g_shadeReach = 1.1f, g_shadeStrength = 0.9f, g_shadeEnd = 70;
static int g_shadeTry;                       // pictures since the first try
#ifndef CTE_VERSION
#define CTE_VERSION "test"
#endif
static void TryFile(wchar_t* path)
{
    HMODULE me = nullptr; path[0] = 0;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)(void*)&g_shade, &me);
    DWORD n = GetModuleFileNameW(me, path, MAX_PATH - 12); wchar_t* dot = n ? wcsrchr(path, L'.') : nullptr;
    if (dot) wcscpy(dot, L".shade"); else path[0] = 0;
}
static bool TryBroke()   // it stopped the game the last time, with this version
{
    wchar_t path[MAX_PATH]; TryFile(path); char was[32] = ""; DWORD got = 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    ReadFile(h, was, sizeof was - 1, &got, nullptr); CloseHandle(h);
    return strcmp(was, CTE_VERSION) == 0;
}
static void TryMark(bool on)
{
    wchar_t path[MAX_PATH]; TryFile(path);
    if (!on) { DeleteFileW(path); return; }
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD put;
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, CTE_VERSION, (DWORD)strlen(CTE_VERSION), &put, nullptr); CloseHandle(h); }
}
static void ShadeRelease()
{
    if (g_depthWay == 2 && g_nvDrop) { if (g_deepFrom) g_nvDrop(g_deepFrom); if (g_deep) g_nvDrop(g_deep); }
    Drop(g_deepFrom); Drop(g_deep); Drop(g_shadeA); Drop(g_shadeB); Drop(g_boxes); Drop(g_groundTex); g_deepW = g_deepH = 0;
}
static void DropShade() { for (auto& s : g_shadeShaders) Drop(s); }
static int DepthWay(IDirect3DDevice9* dev)   // -1: none
{
    IDirect3D9* d3d = nullptr; D3DDEVICE_CREATION_PARAMETERS cp; D3DDISPLAYMODE mode; D3DADAPTER_IDENTIFIER9 id = {};
    if (FAILED(dev->GetDirect3D(&d3d)) || !d3d) return -1;
    int way = -1;
    if (SUCCEEDED(dev->GetCreationParameters(&cp)) && SUCCEEDED(d3d->GetAdapterDisplayMode(cp.AdapterOrdinal, &mode))
        && SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, D3DUSAGE_DEPTHSTENCIL, D3DRTYPE_TEXTURE, (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z'))))
    {
        d3d->GetAdapterIdentifier(cp.AdapterOrdinal, 0, &id);
        if (SUCCEEDED(d3d->CheckDeviceFormat(cp.AdapterOrdinal, cp.DeviceType, mode.Format, D3DUSAGE_RENDERTARGET, D3DRTYPE_SURFACE, (D3DFORMAT)MAKEFOURCC('R', 'E', 'S', 'Z')))) way = 1;
        else if (id.VendorId == 0x10DE)
        {
            typedef void*(__cdecl* Ask)(unsigned); HMODULE nv = LoadLibraryW(L"nvapi.dll"); Ask ask = nv ? (Ask)(void*)GetProcAddress(nv, "nvapi_QueryInterface") : nullptr;
            int(__cdecl* start)() = ask ? (int(__cdecl*)())ask(0x0150E828) : nullptr;
            if (start && start() == 0)
            {
                *(void**)&g_nvAdd = ask(0xA064BDFC); *(void**)&g_nvDrop = ask(0xBB2B17AA); *(void**)&g_nvCopy = ask(0x22DE03AA);
                if (g_nvAdd && g_nvDrop && g_nvCopy) way = 2;
            }
        }
    }
    d3d->Release();
    return way;
}
static bool CopyDepth(IDirect3DDevice9* dev, IDirect3DSurface9* ds, UINT w, UINT h)
{
    if (!g_deep || g_deepW != w || g_deepH != h)
    {
        ShadeRelease();
        if (FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z'), D3DPOOL_DEFAULT, &g_deep, nullptr))) return false;
        g_deepW = w; g_deepH = h;
        if (g_depthWay == 2 && g_nvAdd(g_deep) != 0) return false;
    }
    if (g_depthWay == 2)
    {
        if (g_deepFrom != ds)
        {
            if (g_deepFrom) { g_nvDrop(g_deepFrom); Drop(g_deepFrom); }
            if (g_nvAdd(ds) != 0) return false;
            ds->AddRef(); g_deepFrom = ds;
        }
        return g_nvCopy(dev, ds, nullptr, g_deep, nullptr, D3DTEXF_POINT) == 0;
    }
    float nothing[3] = {};
    dev->SetPixelShader(nullptr); dev->SetFVF(D3DFVF_XYZ); dev->SetTexture(0, g_deep);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE); dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE); dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    dev->DrawPrimitiveUP(D3DPT_POINTLIST, 1, nothing, sizeof nothing);          // the driver looks at the texture only when something is drawn
    dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE); dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE); dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_POINTSIZE, 0x7FA05000);
    dev->SetRenderState(D3DRS_POINTSIZE, 0); dev->SetTexture(0, nullptr);
    dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE); dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE); dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    return true;
}
static void ShadeQuad(IDirect3DDevice9* dev, IDirect3DSurface9* to, UINT w, UINT h, int shader, const float (&size)[4], const float (&set)[4])
{
    dev->SetRenderTarget(0, to);
    D3DVIEWPORT9 vp = { 0, 0, w, h, 0.0f, 1.0f };
    dev->SetViewport(&vp);
    dev->SetPixelShader(g_shadeShaders[shader]);
    dev->SetPixelShaderConstantF(0, size, 1);
    dev->SetPixelShaderConstantF(2, set, 1);
    float r = w - 0.5f, b = h - 0.5f;
    Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
}
// The game's camera: how wide it looks and how its depths are counted. What's set when the scene is done; anything that isn't this screen's camera is left out.
static bool EyeOf(IDirect3DDevice9* dev, UINT w, UINT h, float (&eye)[4])
{
    D3DMATRIX p;
    if (FAILED(dev->GetTransform(D3DTS_PROJECTION, &p)) || p._34 < 0.99f || p._34 > 1.01f || p._11 == 0 || p._22 == 0 || p._43 >= 0) return false;
    eye[0] = 1 / p._11; eye[1] = 1 / (p._22 < 0 ? -p._22 : p._22); eye[2] = p._33; eye[3] = p._43;
    float off = (eye[0] < 0 ? -eye[0] : eye[0]) / eye[1] * h / w;
    return p._33 > 0.99f && p._33 < 1.2f && off > 0.8f && off < 1.25f && eye[1] > 0.02f && eye[1] < 4;
}
static bool Feed(IDirect3DDevice9* dev, IDirect3DTexture9*& tex, UINT w, UINT h, D3DFORMAT f, const void* data, UINT row)
{
    D3DLOCKED_RECT lr;
    if (!tex && FAILED(dev->CreateTexture(w, h, 1, D3DUSAGE_DYNAMIC, f, D3DPOOL_DEFAULT, &tex, nullptr))) return false;
    if (FAILED(tex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) return false;
    for (UINT y = 0; y < h; y++) memcpy((BYTE*)lr.pBits + y * lr.Pitch, (const BYTE*)data + y * row, row);
    return SUCCEEDED(tex->UnlockRect(0));
}
static void EyeAt(const D3DMATRIX& v, float* e) { e[0] = -(v._41 * v._11 + v._42 * v._12 + v._43 * v._13); e[1] = -(v._41 * v._21 + v._42 * v._22 + v._43 * v._23); e[2] = -(v._41 * v._31 + v._42 * v._32 + v._43 * v._33); }   // where the camera is in the world
// The shadows' lights as the camera sees them (cast.hlsl, c4..c8): the sun and the three lamps that matter most near the camera. What a lamp counts is less the
// fourth's share, so none appears or goes at once. false: no light throws any.
static bool CastLights(IDirect3DDevice9* dev)
{
    D3DMATRIX v; static float all[129][5]; int n = ShadowLights(all, 129);
    if (n < 1 || FAILED(dev->GetTransform(D3DTS_VIEW, &v))) return false;
    auto seen = [&](const float* p, float w, float* o) { o[0] = p[0] * v._11 + p[1] * v._21 + p[2] * v._31 + w * v._41; o[1] = p[0] * v._12 + p[1] * v._22 + p[2] * v._32 + w * v._42; o[2] = p[0] * v._13 + p[1] * v._23 + p[2] * v._33 + w * v._43; };
    float c[5][4] = {}, best[4] = {}; int who[4] = { -1, -1, -1, -1 };
    seen(all[0], 0, c[0]); c[0][3] = all[0][4] * g_sunDark; c[4][0] = g_sunReach;
    for (int i = 1; i < n; i++)
    {
        float p[3]; seen(all[i], 1, p); float dx = p[0], dy = p[1], dz = p[2] - 8, far2 = 1 - (dx * dx + dy * dy + dz * dz) / (40 * 40.0f);
        float w = far2 > 0 ? far2 * (all[i][4] > 1 ? 1 : all[i][4]) : 0;
        for (int k = 0; k < 4; k++) if (w > best[k]) { for (int j = 3; j > k; j--) { best[j] = best[j - 1]; who[j] = who[j - 1]; } best[k] = w; who[k] = i; break; }
    }
    // neither sun nor much lamp light (indoors, the night): a little from above, so nobody floats
    if (c[0][3] < 0.25f && c[0][3] < (0.3f - c[0][3])) { float above[3] = { 0.1f, 0.15f, 0.98f }; c[0][3] = 0.3f - c[0][3]; seen(above, 0, c[0]); c[4][0] = 1.5f; }
    bool any = c[0][3] > 0.01f;
    for (int k = 0; k < 3; k++) if (who[k] > 0) { float w = (best[k] - best[3]) * 1.5f; seen(all[who[k]], 1, c[1 + k]); c[1 + k][3] = (w > 1 ? 1 : w) * g_lampDark; c[4][1 + k] = all[who[k]][3] * 1.3f; any = any || c[1 + k][3] > 0.01f; }
    if (!any) return false;
    static float box[48][12]; float eyeAt[3]; EyeAt(v, eyeAt); int many = ShadowBoxes(box, 48, eyeAt);
    for (int i = 0; i < many; i++) { float o[3]; seen(box[i], 1, o); memcpy(box[i], o, 12); seen(box[i] + 4, 0, o); memcpy(box[i] + 4, o, 12); seen(box[i] + 8, 0, o); memcpy(box[i] + 8, o, 12); }
    if (many && !Feed(dev, g_boxes, 3, 48, D3DFMT_A32B32G32R32F, box, 48)) many = 0;
    float count[4] = { (float)many, 1 / 48.0f, c[4][0] * 1.6f, 0 }; dev->SetPixelShaderConstantF(3, count, 1); dev->SetTexture(2, many ? g_boxes : nullptr);
    dev->SetPixelShaderConstantF(4, c[0], 5);
    static bool told; if (many && !told) { told = true; Log("Shadows: drawn (%d lamps, %d boxes)", n - 1, many); }
    return true;
}
// The ground mirrors, in the rain (wet.hlsl). The depth texture is there; g_scene gets the picture again, with its shade.
static bool Wet(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT w, UINT h, UINT hw, UINT hh, float wet)
{
    D3DMATRIX v;
    if (FAILED(dev->GetTransform(D3DTS_VIEW, &v))) return true;
    float up[4] = { v._31, v._32, v._33, 0 }, len = up[0] * up[0] + up[1] * up[1] + up[2] * up[2];   // all three games: z is up
    if (len < 0.9f || len > 1.1f) return true;
    if (FAILED(dev->StretchRect(rt, nullptr, g_sceneSurf, nullptr, D3DTEXF_NONE))) return false;
    dev->SetPixelShaderConstantF(3, up, 1);
    float at[3]; EyeAt(v, at); float world[2][4] = { { v._11, v._12, v._13, at[0] }, { v._21, v._22, v._23, at[1] } }; dev->SetPixelShaderConstantF(4, world[0], 2);
    const uint8_t* ground = WetGround(at); static DWORD fields[96 * 96];
    for (int i = 0; i < 96 * 96; i++) fields[i] = ground ? ground[i] * 0x10101u : 0xFFFFFF;
    if (!Feed(dev, g_groundTex, 96, 96, D3DFMT_A8R8G8B8, fields, 96 * 4)) return false;
    dev->SetTexture(3, g_groundTex); dev->SetSamplerState(3, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(3, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(3, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(3, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP); dev->SetSamplerState(3, D3DSAMP_ADDRESSV, D3DTADDRESS_WRAP); dev->SetSamplerState(3, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR); dev->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    float set[4] = { wet, g_wetStrength, g_wetEnd, 0 };
    { float size[4] = { 1.0f / w, 1.0f / h, (float)w, (float)h }; dev->SetTexture(0, g_deep); dev->SetTexture(1, g_scene); ShadeQuad(dev, g_shadeA.surf, hw, hh, 3, size, set); dev->SetTexture(3, nullptr); }
    { float size[4] = { 0, 0, 1.0f / hw, 0 }; dev->SetTexture(0, g_shadeA.tex); dev->SetTexture(1, nullptr); ShadeQuad(dev, g_shadeB.surf, hw, hh, 4, size, set); }
    { float size[4] = { 0, 0, 0, 1.0f / hh }; dev->SetTexture(0, g_shadeB.tex); ShadeQuad(dev, g_shadeA.surf, hw, hh, 4, size, set); }
    { float size[4] = { 0, 0, 0, 4.0f / hh }; dev->SetTexture(0, g_shadeA.tex); ShadeQuad(dev, g_shadeB.surf, hw, hh, 4, size, set); }
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE); dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE); dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCCOLOR); dev->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    { float size[4] = { 1.0f / hw, 1.0f / hh, 0, 0 }; dev->SetTexture(0, g_deep); dev->SetTexture(1, g_scene); dev->SetTexture(2, g_shadeB.tex); ShadeQuad(dev, rt, w, h, 5, size, set); }
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE); dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    static bool told; if (!told) { told = true; Log("Wet roads: drawn"); }
    return true;
}
// false: it can't be done here. The caller has saved the state, set it for a plain full-screen draw and has the game's target and depth buffer bound.
static bool Shade(IDirect3DDevice9* dev, IDirect3DSurface9* rt, UINT w, UINT h)
{
    static const BYTE* const code[7] = { g_shade_ps, g_soften_ps, g_dim_ps, g_wet_ps, g_spread_ps, g_gleam_ps, g_cast_ps };
    float wet = g_wet ? RoadsWet() : 0;
    if (!g_shade && wet < 0.01f) return true;
    float eye[4];
    IDirect3DSurface9* ds = nullptr; dev->GetDepthStencilSurface(&ds);
    D3DSURFACE_DESC dd = {}; if (ds) ds->GetDesc(&dd);
    static int blind;
    if (!ds || dd.Width != w || dd.Height != h || !EyeOf(dev, w, h, eye))
    {
        if (ds) ds->Release();
        if (++blind == 300 && g_shadeTry == 0) Log("Soft shade: couldn't find the game's camera or its depth buffer (%ux%u), nothing drawn", dd.Width, dd.Height);
        return true;   // this picture goes without
    }
    if (!g_depthWay)
    {
        if (TryBroke()) { Log("Soft shade: couldn't stay on, the graphics driver stopped the game with it the last time"); ds->Release(); return false; }
        TryMark(true); g_shadeTry = 0;
        g_depthWay = DepthWay(dev);
        if (g_depthWay < 0) { TryMark(false); Log("Soft shade: couldn't read the depth buffer with this graphics driver, off"); ds->Release(); return false; }
    }
    bool ok = true; UINT hw = (w + 1) / 2, hh = (h + 1) / 2;
    for (int i = 0; i < 7; i++) if (!g_shadeShaders[i] && FAILED(dev->CreatePixelShader((const DWORD*)code[i], &g_shadeShaders[i]))) ok = false;
    for (DWORD s = 0; s < 3; s++)
    {
        dev->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_POINT); dev->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT); dev->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP); dev->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP); dev->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
        dev->SetTexture(s, nullptr);
    }
    ok = ok && CopyDepth(dev, ds, w, h) && MakePane(dev, g_shadeA, hw, hh) && MakePane(dev, g_shadeB, hw, hh) && SUCCEEDED(dev->StretchRect(rt, nullptr, g_sceneSurf, nullptr, D3DTEXF_NONE));
    if (ok)
    {
        dev->SetDepthStencilSurface(nullptr);
        dev->SetPixelShaderConstantF(1, eye, 1);
        float set[4] = { g_shadeReach, g_shadeStrength, g_shadeEnd, (float)h };
        if (g_shade)
        {
        { float size[4] = { 1.0f / w, 1.0f / h, (float)w, (float)h }; dev->SetTexture(0, g_deep); ShadeQuad(dev, g_shadeA.surf, hw, hh, 0, size, set); }
        Pane *from = &g_shadeA, *to = &g_shadeB;
        if (CastLights(dev)) { float size[4] = { 1.0f / w, 1.0f / h, (float)w, (float)h }; dev->SetTexture(1, from->tex); ShadeQuad(dev, to->surf, hw, hh, 6, size, set); dev->SetTexture(1, nullptr); dev->SetTexture(2, nullptr); std::swap(from, to); }
        ShadowsDrawn();
        { float size[4] = { 0, 0, 1.0f / hw, 0 }; dev->SetTexture(0, from->tex); ShadeQuad(dev, to->surf, hw, hh, 1, size, set); }
        { float size[4] = { 0, 0, 0, 1.0f / hh }; dev->SetTexture(0, to->tex); ShadeQuad(dev, from->surf, hw, hh, 1, size, set); }
        { float size[4] = { 1.0f / hw, 1.0f / hh, 0, 0 }; dev->SetTexture(0, g_scene); dev->SetTexture(1, from->tex); dev->SetTexture(2, g_deep); ShadeQuad(dev, rt, w, h, 2, size, set); }
        }
        for (DWORD s = 0; s < 3; s++) dev->SetTexture(s, nullptr);
        if (wet >= 0.01f) ok = Wet(dev, rt, w, h, hw, hh, wet);
        for (DWORD s = 0; s < 3; s++) dev->SetTexture(s, nullptr);
        dev->SetDepthStencilSurface(ds);
        if (++g_shadeTry == 30) { TryMark(false); Log("%s: drawn (%s, %ux%u, MSAA %d)", g_shade ? "Soft shade" : "Depth", g_depthWay == 1 ? "RESZ" : "NVIDIA", w, h, (int)dd.MultiSampleType); }
    }
    else { TryMark(false); Log("Soft shade: couldn't be drawn on this graphics card (way %d), off", g_depthWay); }
    ds->Release();
    return ok;
}

// From the game, right before it draws the HUD over its picture (inside its own BeginScene/EndScene): the picture gets its colours here
void CrtBeforeHud()
{
    IDirect3DDevice9* dev = g_dev;
    if (g_failed || !dev || !g_preHud) return;
    float gamma = PictureGamma();
    if (!g_light && !g_shade && !g_wet && gamma > 0.995f && gamma < 1.005f) return;
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC d;
    rt->GetDesc(&d);
    HRESULT hr = S_OK;
    if (!g_scene || d.Width != g_sw || d.Height != g_sh || d.Format != g_sfmt)
    {
        Drop(g_sceneSurf); Drop(g_scene);
        if (FAILED(hr = dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &g_scene, nullptr)))
        { rt->Release(); g_preHud = false; g_preHudBroke = true; Log("Picture: couldn't make the texture under the HUD (0x%08lX), colours at the end instead", (unsigned long)hr); return; }
        g_scene->GetSurfaceLevel(0, &g_sceneSurf);
        g_sw = d.Width; g_sh = d.Height; g_sfmt = d.Format;
    }
    if (!g_sceneState && FAILED(hr = dev->CreateStateBlock(D3DSBT_ALL, &g_sceneState))) { rt->Release(); g_preHud = false; g_preHudBroke = true; return; }
    if (!g_brightShader && FAILED(hr = dev->CreatePixelShader((const DWORD*)g_bright_ps, &g_brightShader))) { rt->Release(); g_preHud = false; g_preHudBroke = true; return; }
    if (FAILED(dev->StretchRect(rt, nullptr, g_sceneSurf, nullptr, D3DTEXF_NONE))) { rt->Release(); return; }

    g_sceneState->Capture();
    D3DVIEWPORT9 vp = { 0, 0, d.Width, d.Height, 0.0f, 1.0f };
    dev->SetViewport(&vp);
    static const DWORD off[] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE,
        D3DRS_SCISSORTESTENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_LIGHTING };
    for (DWORD r : off) dev->SetRenderState((D3DRENDERSTATETYPE)r, 0);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(g_brightShader);
    float tones[4] = { 1, gamma, 0, 0 };
    dev->SetPixelShaderConstantF(1, tones, 1);
    dev->SetTexture(0, g_scene);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    float r = d.Width - 0.5f, b = d.Height - 0.5f;
    Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
    if ((g_shade || g_wet) && !Shade(dev, rt, d.Width, d.Height)) { g_shade = g_wet = false; ShadeRelease(); }
    bool lit = g_light && LightUp(dev, rt, d.Width, d.Height);
    static bool told; if (lit && !told) { told = true; Log("Realistic light: drawn"); }
    if (g_light && !lit)
    {
        g_light = false; LightRelease(); Log("Realistic light: couldn't be drawn on this graphics card, off");
        dev->SetRenderTarget(0, rt);
    }
    g_sceneState->Apply();
    rt->Release();
}

// After the frame is shown. What was drawn over it (brightness, CRT) is still in the back buffer, and the Widescreen Fix takes its blurred
// background for the pause menu from there: everything went through the brightness curve twice (Vice City's pale pause menu and
// its white flash; owner, 2026-12-17). So the frame goes back to how the game drew it.
void CrtUndo(IDirect3DDevice9* dev)
{
    if (g_failed || !g_have || dev != g_dev || !g_state || !GameShown()) return;
    IDirect3DSurface9 *back = nullptr, *rt = nullptr, *ds = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back) return;
    g_state->Capture();
    dev->GetRenderTarget(0, &rt);
    dev->GetDepthStencilSurface(&ds);
    dev->SetRenderTarget(0, back);
    dev->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 vp = { 0, 0, g_w, g_h, 0.0f, 1.0f };
    dev->SetViewport(&vp);
    static const DWORD off[] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE,
        D3DRS_SCISSORTESTENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_LIGHTING };
    for (DWORD r : off) dev->SetRenderState((D3DRENDERSTATETYPE)r, 0);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetTexture(0, g_tex);
    dev->SetTexture(1, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    float r = g_w - 0.5f, b = g_h - 0.5f;
    Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
    if (SUCCEEDED(dev->BeginScene())) { dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)); dev->EndScene(); }
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    if (rt) rt->Release();
    if (ds) ds->Release();
    g_state->Apply();
    back->Release();
}

// ---- into black and out of it (owner, 2027-01-01: the way from "WASTED" to the loading picture and back was hard cuts) ----
// One rectangle over the whole back buffer: a colour over what's there (tex = null, c with its alpha), or a picture times a colour
static void Sheet(IDirect3DDevice9* dev, IDirect3DSurface9* back, UINT w, UINT h, IDirect3DTexture9* tex, D3DCOLOR c)
{
    IDirect3DStateBlock9* state = nullptr;
    if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &state))) return;
    state->Capture();
    IDirect3DSurface9 *rt = nullptr, *ds = nullptr;
    dev->GetRenderTarget(0, &rt);
    dev->GetDepthStencilSurface(&ds);
    dev->SetRenderTarget(0, back);
    dev->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 vp = { 0, 0, w, h, 0.0f, 1.0f };
    dev->SetViewport(&vp);
    static const DWORD off[] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE, D3DRS_SCISSORTESTENABLE,
        D3DRS_CLIPPLANEENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_LIGHTING, D3DRS_SEPARATEALPHABLENDENABLE };
    for (DWORD r : off) dev->SetRenderState((D3DRENDERSTATETYPE)r, 0);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, tex ? FALSE : TRUE);
    dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    dev->SetVertexShader(nullptr);
    dev->SetPixelShader(nullptr);
    dev->SetTexture(0, tex);
    dev->SetTexture(1, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    float r = w - 0.5f, b = h - 0.5f;
    TextVertex quad[4] = { { -0.5f, -0.5f, 0, 1, c, 0, 0 }, { r, -0.5f, 0, 1, c, 1, 0 }, { -0.5f, b, 0, 1, c, 0, 1 }, { r, b, 0, 1, c, 1, 1 } };
    if (SUCCEEDED(dev->BeginScene())) { dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(TextVertex)); dev->EndScene(); }
    dev->SetRenderTarget(0, rt);
    dev->SetDepthStencilSurface(ds);
    if (rt) rt->Release();
    if (ds) ds->Release();
    state->Apply();
    state->Release();
}
// From the Present hook, right before the frame is shown. The first picture after the black is shown a few times here, from dark to itself, in a third of a
// second: the games show a loading picture only now and then, so a fade over their own pictures would stand still half way.
void CrtEase(IDirect3DDevice9* dev, void (*show)(void*), void* with)
{
    static bool was;
    bool in = was && !g_black && EaseIn(); float dark = g_black ? 0 : EaseDark();
    was = g_black;
    if (!in && dark < 0.01f) return;
    IDirect3DSurface9 *back = nullptr, *surf = nullptr; IDirect3DTexture9* tex = nullptr;
    if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) || !back) return;
    D3DSURFACE_DESC d; back->GetDesc(&d);
    if (!in) Sheet(dev, back, d.Width, d.Height, nullptr, D3DCOLOR_ARGB((int)(dark * 255), 0, 0, 0));
    else if (SUCCEEDED(dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &tex, nullptr)))
    {
        tex->GetSurfaceLevel(0, &surf);
        if (surf && SUCCEEDED(dev->StretchRect(back, nullptr, surf, nullptr, D3DTEXF_NONE)))
        {
            DWORD from = GetTickCount();
            for (DWORD t = 0; t < 350; t = GetTickCount() - from)
            {
                int l = (int)(t * 255 / 350); Sheet(dev, back, d.Width, d.Height, tex, D3DCOLOR_ARGB(255, l, l, l));
                show(with); Sleep(8);
            }
            Sheet(dev, back, d.Width, d.Height, tex, D3DCOLOR_ARGB(255, 255, 255, 255));
        }
    }
    if (surf) surf->Release();
    if (tex) tex->Release();
    back->Release();
}
