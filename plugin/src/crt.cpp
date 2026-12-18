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
// all three; III's boost 1.25 made them 43% brighter). The game's picture keeps the old per-game boost (III 1.25, VC 1.05, SA 1.1),
// given under the HUD instead (CrtBeforeHud: x boost / 1.055).

#include <windows.h>
#include <d3d9.h>
#include <cstdlib>
#include <cstring>
#include "crt_ps.h"
#include "bright_ps.h"

void Log(const char* fmt, ...);
float PictureGamma();              // play.inl: 1 = nothing to do
bool CoverFrame();
const wchar_t* OverlayText();
int HoldPicture();    // 1: the menu just opened, the last picture of the game stays up; 2: the game is back, the picture from before the pause
void PictureGrade(float& contrast, float& vibrance, float& black);
bool g_preHud;        // play.inl: the game calls CrtBeforeHud every frame it draws itself
bool GameShown();     // no menu: the next frame may be the one the pause menu blurs

static bool g_on, g_failed;
static float g_boost = 1.0f;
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
    bool cover = CoverFrame();
    float gamma = PictureGamma();
    const wchar_t* text = OverlayText();
    int held = HoldPicture();
    float contrast, vibrance, black;
    PictureGrade(contrast, vibrance, black);
    bool tone = gamma < 0.995f || gamma > 1.005f || contrast > 0.005f || vibrance > 0.005f || black > 0.001f;
    if (g_preHud) { gamma = 1; contrast = vibrance = black = 0; }   // done under the HUD already; this pass only keeps the picture for the pause
    if (g_failed || (!g_on && !cover && !tone && !text)) return;
    if (dev != g_dev) { CrtRelease(); Drop(g_shader); Drop(g_brightShader); g_dev = dev; }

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
        float tones[4] = { g_on && g_preHud ? Neutral : g_boost, gamma, contrast, vibrance };
        float more[4] = { black, 0, 0, 0 };
        dev->SetTexture(0, g_tex);
        dev->SetPixelShader(g_on ? g_shader : g_brightShader);
        dev->SetPixelShaderConstantF(0, grid, 1);
        dev->SetPixelShaderConstantF(1, tones, 1);
        dev->SetPixelShaderConstantF(2, more, 1);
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

// From the game, right before it draws the HUD over its picture (inside its own BeginScene/EndScene): the picture gets its colours here
void CrtBeforeHud()
{
    IDirect3DDevice9* dev = g_dev;
    if (g_failed || !dev || !g_preHud) return;
    float gamma = PictureGamma(), contrast, vibrance, black;
    PictureGrade(contrast, vibrance, black);
    float gain = g_on ? g_boost / Neutral : 1.0f;
    if (gamma > 0.995f && gamma < 1.005f && contrast < 0.005f && vibrance < 0.005f && black < 0.001f && gain > 0.995f && gain < 1.005f) return;
    IDirect3DSurface9* rt = nullptr;
    if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
    D3DSURFACE_DESC d;
    rt->GetDesc(&d);
    HRESULT hr = S_OK;
    if (!g_scene || d.Width != g_sw || d.Height != g_sh || d.Format != g_sfmt)
    {
        Drop(g_sceneSurf); Drop(g_scene);
        if (FAILED(hr = dev->CreateTexture(d.Width, d.Height, 1, D3DUSAGE_RENDERTARGET, d.Format, D3DPOOL_DEFAULT, &g_scene, nullptr)))
        { rt->Release(); g_preHud = false; Log("Picture: couldn't make the texture under the HUD (0x%08lX), colours at the end instead", (unsigned long)hr); return; }
        g_scene->GetSurfaceLevel(0, &g_sceneSurf);
        g_sw = d.Width; g_sh = d.Height; g_sfmt = d.Format;
    }
    if (!g_sceneState && FAILED(hr = dev->CreateStateBlock(D3DSBT_ALL, &g_sceneState))) { rt->Release(); g_preHud = false; return; }
    if (!g_brightShader && FAILED(hr = dev->CreatePixelShader((const DWORD*)g_bright_ps, &g_brightShader))) { rt->Release(); g_preHud = false; return; }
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
    float tones[4] = { gain, gamma, contrast, vibrance };
    float more[4] = { black, 0, 0, 0 };
    dev->SetPixelShaderConstantF(1, tones, 1);
    dev->SetPixelShaderConstantF(2, more, 1);
    dev->SetTexture(0, g_scene);
    dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    float r = d.Width - 0.5f, b = d.Height - 0.5f;
    Vertex quad[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { r, -0.5f, 0, 1, 1, 0 }, { -0.5f, b, 0, 1, 0, 1 }, { r, b, 0, 1, 1, 1 } };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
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
