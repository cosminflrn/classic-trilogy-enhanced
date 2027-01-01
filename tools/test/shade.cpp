// Test: "Soft shade" (shade.hlsl) and "Wet roads" (wet.hlsl) on the plugin's own drawing code: a street corner drawn by Direct3D with a depth buffer as the games' (a car on its wheels, a person,
// walls, a lamp, a wall far away), before and after; whether state, target and depth buffer come back and Reset works. Wine's Direct3D has AMD's way to read the depth
// buffer (RESZ), with MSAA 0 and 4; NVIDIA's own call can only be tried on such a card: "nv" puts one in its
// place that copies AMD's way and counts what is registered and given back. Shaders and building as in light.cpp; shade.exe before.raw after.raw width height [MSAA] [nv|-] [how wet, 0..1: a night with lamps; -1: day] [shadows: 1 sun, 2 lamps].
#include "../../plugin/src/crt.cpp"
#include <cstdio>
#include <cstdarg>
#include <vector>
#include <cmath>
#include <algorithm>
void Log(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); printf("\n"); va_end(a); }
float PictureGamma() { return 1; } bool CoverFrame() { return false; } float EaseDark() { return 0; } bool EaseIn() { return false; } const wchar_t* OverlayText() { return nullptr; } int HoldPicture() { return 0; }
 bool UnderHudGone() { return false; } bool GameShown() { return true; }

struct P { float x, y, z; D3DCOLOR c; };
static std::vector<P> tri;
static void Face(float ax, float ay, float az, float bx, float by, float bz, float cx, float cy, float cz, float dx, float dy, float dz, D3DCOLOR k) { P a{ ax, ay, az, k }, b{ bx, by, bz, k }, c{ cx, cy, cz, k }, d{ dx, dy, dz, k }; P all[6] = { a, b, c, a, c, d }; tri.insert(tri.end(), all, all + 6); }
static D3DCOLOR Mul(D3DCOLOR c, float m) { return D3DCOLOR_XRGB((int)(((c >> 16) & 255) * m), (int)(((c >> 8) & 255) * m), (int)((c & 255) * m)); }
static void Box(float x0, float y0, float z0, float x1, float y1, float z1, D3DCOLOR c)
{
    Face(x0, y1, z0, x1, y1, z0, x1, y1, z1, x0, y1, z1, c); Face(x0, y0, z0, x1, y0, z0, x1, y0, z1, x0, y0, z1, Mul(c, 0.5f));
    Face(x0, y0, z0, x1, y0, z0, x1, y1, z0, x0, y1, z0, Mul(c, 0.8f)); Face(x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1, Mul(c, 0.8f));
    Face(x0, y0, z0, x0, y0, z1, x0, y1, z1, x0, y1, z0, Mul(c, 0.65f)); Face(x1, y0, z0, x1, y0, z1, x1, y1, z1, x1, y1, z0, Mul(c, 0.9f));
}
static std::vector<void*> known; static int wrong, copies;
static int __cdecl NvAdd(IDirect3DResource9* r) { if (std::find(known.begin(), known.end(), r) != known.end()) wrong++; known.push_back(r); return 0; }
static int __cdecl NvDrop(IDirect3DResource9* r) { auto i = std::find(known.begin(), known.end(), r); if (i == known.end()) wrong++; else known.erase(i); return 0; }
static int __cdecl NvCopy(IDirect3DDevice9* dev, IDirect3DResource9* from, const RECT*, IDirect3DResource9* to, const RECT*, D3DTEXTUREFILTERTYPE)
{
    if (std::find(known.begin(), known.end(), from) == known.end() || std::find(known.begin(), known.end(), to) == known.end()) { wrong++; return -1; }
    copies++; g_depthWay = 1; bool ok = CopyDepth(dev, nullptr, g_deepW, g_deepH); g_depthWay = 2; return ok ? 0 : -1;
}
static int g_testSun;   // up is z: 1: an afternoon sun, 2: the street's lamp and a far one
int ShadowLights(float (*o)[5], int) { if (!g_testSun) return 0; float l[3][5] = { { -0.62f, 0.35f, 0.70f, 0, g_testSun == 1 ? 0.8f : 0.0f }, { 5.05f, 9, 3.9f, 14, 1 }, { -12, 20, 5, 14, 0.8f } }; memcpy(o, l, sizeof l); return g_testSun == 1 ? 1 : 3; }
static int g_told; void ShadowsDrawn() { g_told++; }
int ShadowBoxes(float (*o)[12], int, const float* e) { if (fabsf(e[0]) > 0.01f || fabsf(e[1]) > 0.01f || fabsf(e[2] - 2.2f) > 0.01f) printf("WRONG EYE %f %f %f\n", e[0], e[1], e[2]); float b[4][12] = { { -1, 9.2f, 0.62f, 0.96f, 1, 0, 0, 2.2f, 0, 0, 1, 0.33f }, { -1, 9.4f, 1.2f, 0.85f, 1, 0, 0, 1.2f, 0, 0, 1, 0.25f }, { 2.32f, 6.1f, 0.45f, 0.2f, 1, 0, 0, 0.1f, 0, 0, 1, 0.4f }, { 2.32f, 6.1f, 1.3f, 0.26f, 1, 0, 0, 0.14f, 0, 0, 1, 0.46f } }; memcpy(o, b, sizeof b); return 4; }
const uint8_t* WetGround(const float*) { static uint8_t g[96 * 96]; for (int y = 0; y < 96; y++) for (int x = 0; x < 96; x++) g[y * 96 + x] = x >= 48 && x < 92 ? 0 : 255; return g; }   // the left side beyond 8 m is grass
static float g_testWet; float RoadsWet() { return g_testWet; }
int main(int n, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0); UINT w = atoi(v[3]), h = atoi(v[4]); int msaa = n > 5 ? atoi(v[5]) : 0; g_shade = true;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION); HWND wnd = CreateWindowA("static", "x", WS_POPUP, 0, 0, 64, 64, 0, 0, 0, 0);
    D3DPRESENT_PARAMETERS pp = {}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.BackBufferWidth = w; pp.BackBufferHeight = h; pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8; pp.hDeviceWindow = wnd; pp.MultiSampleType = (D3DMULTISAMPLE_TYPE)msaa;
    IDirect3DDevice9* dev = nullptr; HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev); if (FAILED(hr)) { printf("no device %lx\n", hr); return 1; }
    IDirect3DSurface9 *sys, *plain, *back; dev->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, nullptr); dev->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr); dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back); g_dev = dev; g_preHud = true;
    bool nv = n > 6 && v[6][0] == 'n'; g_testWet = n > 7 ? (float)atof(v[7]) : 0; g_wet = n > 7 && g_testWet >= 0; g_testSun = n > 8 ? atoi(v[8]) : 0; if (nv) { g_depthWay = 2; g_nvAdd = NvAdd; g_nvDrop = NvDrop; g_nvCopy = NvCopy; }
    auto keep = [&](const char* to) { dev->StretchRect(back, nullptr, plain, nullptr, D3DTEXF_NONE); if (FAILED(dev->GetRenderTargetData(plain, sys))) { printf("can't read it back\n"); exit(1); } D3DLOCKED_RECT lr; sys->LockRect(&lr, nullptr, D3DLOCK_READONLY); FILE* f = fopen(to, "wb"); for (UINT y = 0; y < h; y++) fwrite((BYTE*)lr.pBits + y * lr.Pitch, 1, w * 4, f); fclose(f); sys->UnlockRect(); };
    D3DCOLOR road = D3DCOLOR_XRGB(120, 120, 124), walk = D3DCOLOR_XRGB(165, 160, 150), wall = D3DCOLOR_XRGB(170, 140, 115), red = D3DCOLOR_XRGB(170, 40, 35), dark = D3DCOLOR_XRGB(40, 40, 42), blue = D3DCOLOR_XRGB(60, 80, 150), skin = D3DCOLOR_XRGB(200, 160, 130);
    for (int x = -60; x < 60; x += 4) for (int z = -4; z < 300; z += 4) Face((float)x, 0, (float)z, x + 4.f, 0, (float)z, x + 4.f, 0, z + 4.f, (float)x, 0, z + 4.f, ((x + z) / 4) & 1 ? road : Mul(road, 0.97f));
    Box(4, 0, -4, 12, 0.15f, 60, walk); Box(8, 0.15f, 2, 14, 6, 60, wall); Box(-30, 0, 24, 3, 9, 30, Mul(wall, 1.1f)); Box(-60, 0, 120, 40, 30, 130, blue);
    Box(-2, 0.3f, 7, 0, 0.95f, 11.4f, red); Box(-1.85f, 0.95f, 8.2f, -0.15f, 1.45f, 10.6f, Mul(red, 0.8f)); for (float x : { -2.0f, -0.25f }) for (float z : { 7.5f, 10.2f }) Box(x, 0, z, x + 0.25f, 0.62f, z + 0.65f, dark);
    Box(2.1f, 0, 6, 2.28f, 0.85f, 6.18f, blue); Box(2.36f, 0, 6, 2.54f, 0.85f, 6.18f, blue); Box(2.05f, 0.85f, 5.95f, 2.6f, 1.5f, 6.25f, D3DCOLOR_XRGB(90, 110, 80)); Box(2.22f, 1.5f, 6, 2.43f, 1.78f, 6.22f, skin);
    Box(5, 0.15f, 9, 5.12f, 4, 9.12f, dark); Box(4.6f, 4, 8.9f, 5.5f, 4.15f, 9.2f, D3DCOLOR_XRGB(255, 250, 230));
    if (g_wet)
    {
        for (P& p : tri) p.c = Mul(p.c, 0.3f);
        auto lamp = [&](float x0, float y0, float x1, float y1, float z, D3DCOLOR c) { Face(x0, y0, z, x1, y0, z, x1, y1, z, x0, y1, z, c); };
        lamp(4.5f, 3.8f, 5.6f, 4.1f, 8.85f, D3DCOLOR_XRGB(255, 250, 220)); lamp(-9, 3, -5, 4.2f, 23.9f, D3DCOLOR_XRGB(255, 60, 40)); lamp(-1, 2.5f, 2, 3.4f, 23.9f, D3DCOLOR_XRGB(60, 255, 120));
        lamp(-16, 1.5f, -12, 3, 23.9f, D3DCOLOR_XRGB(255, 190, 70)); lamp(-1.8f, 0.55f, -1.4f, 0.75f, 6.95f, D3DCOLOR_XRGB(255, 40, 30)); lamp(-0.6f, 0.55f, -0.2f, 0.75f, 6.95f, D3DCOLOR_XRGB(255, 40, 30));
        Box(-7, 0.3f, 15, -5.2f, 1.3f, 18, Mul(blue, 0.3f)); lamp(-6.9f, 0.6f, -6.5f, 0.85f, 14.95f, D3DCOLOR_XRGB(255, 255, 235)); lamp(-5.7f, 0.6f, -5.3f, 0.85f, 14.95f, D3DCOLOR_XRGB(255, 255, 235));
    }
    for (P& p : tri) std::swap(p.y, p.z);                            // up is z in the games
    float nearz = 0.3f, farz = 1500, view = 0.7f, aspect = (float)w / h; D3DMATRIX m = {}; m._11 = 1 / (view * aspect * 0.75f); m._22 = 1 / (view * 0.75f); m._33 = farz / (farz - nearz); m._34 = 1; m._43 = -nearz * m._33; dev->SetTransform(D3DTS_PROJECTION, &m);
    float down = 0.16f, c = cosf(down), s = sinf(down); D3DMATRIX cam = {}; cam._11 = cam._44 = 1; cam._32 = c; cam._33 = -s; cam._22 = s; cam._23 = c; cam._42 = -2.2f * c; cam._43 = 2.2f * s; dev->SetTransform(D3DTS_VIEW, &cam);
    D3DMATRIX one = {}; one._11 = one._22 = one._33 = one._44 = 1; dev->SetTransform(D3DTS_WORLD, &one);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE); dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    auto scene = [&](const char* to) { dev->BeginScene(); dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, g_wet ? D3DCOLOR_XRGB(22, 28, 38) : D3DCOLOR_XRGB(150, 180, 210), 1, 0); dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE); for (size_t i = 0; i < tri.size(); i += 3000) dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)std::min<size_t>(1000, (tri.size() - i) / 3), &tri[i], sizeof(P)); if (to) { dev->EndScene(); keep(to); dev->BeginScene(); } CrtBeforeHud(); dev->EndScene(); };
    DWORD s0[4], s1[4]; D3DVIEWPORT9 v0, v1; auto states = [&](DWORD* s) { dev->GetRenderState(D3DRS_ZENABLE, s); dev->GetRenderState(D3DRS_SRCBLEND, s + 1); dev->GetRenderState(D3DRS_ZWRITEENABLE, s + 2); dev->GetRenderState(D3DRS_POINTSIZE, s + 3); };
    states(s0); dev->GetViewport(&v0); for (int i = 0; i < 31; i++) scene(i ? nullptr : v[1]);
    states(s1); dev->GetViewport(&v1); IDirect3DSurface9 *rt, *ds; dev->GetRenderTarget(0, &rt); dev->GetDepthStencilSurface(&ds); keep(v[2]);
    printf("%s, state back: %d, view back: %d, target back: %d, depth back: %d\n", g_shade ? "shade on" : "SHADE OFF", !memcmp(s0, s1, sizeof s0), !memcmp(&v0, &v1, sizeof v0), rt == back, ds != nullptr);
    rt->Release(); ds->Release(); back->Release(); plain->Release(); sys->Release(); CrtRelease(); hr = dev->Reset(&pp); printf("reset after it: %lx\n", hr);
    if (nv) { printf("NVIDIA's way: %d copies, %d wrong, %d not given back\n", copies, wrong, (int)known.size()); dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back); dev->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, nullptr); dev->SetTransform(D3DTS_PROJECTION, &m); dev->SetTransform(D3DTS_VIEW, &cam); scene(nullptr); printf("after the reset: %s, %d copies, %d wrong\n", g_shade ? "on" : "OFF", copies, wrong); }
}
