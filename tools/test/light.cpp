// Test: "Realistic light" (light.hlsl) on the plugin's own drawing code (CrtBeforeHud, CrtDraw) and a real picture: before and after, and whether the game's drawing
// state, target and depth buffer come back. Needs the compiled shaders (down, up, small, mean, light, bright, crt: *_ps.h) in a folder: without Windows,
// Microsoft's d3dcompiler_47_32.dll from github.com/mozilla/fxc2 under Wine does it (D3DCompile, "ps_3_0", level 3). Then
// i686-w64-mingw32-g++ -std=c++17 -I<that folder> tools/test/light.cpp -o light.exe -static -ld3d9 -lgdi32 -luser32, and under Wine with Xvfb (libgl1-mesa-dri:i386):
// light.exe in.raw width height out.raw [pictures] [CRT 0/1] [MSAA] (raw: 4 bytes a pixel, blue green red 0). Not in run.sh: somebody has to look at the picture.
#include "../../plugin/src/crt.cpp"
#include <cstdio>
#include <cstdarg>
#include <vector>
void Log(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); printf("\n"); va_end(a); }
float PictureGamma() { return 1; } bool CoverFrame() { return false; } float EaseDark() { return 0; } bool EaseIn() { return false; } const wchar_t* OverlayText() { return nullptr; } int HoldPicture() { return 0; }
 bool UnderHudGone() { return false; } bool GameShown() { return true; }
int ShadowBoxes(float (*)[12], int, const float*) { return 0; } void ShadowsDrawn() {} const uint8_t* WetGround(const float*) { return nullptr; } float RoadsWet() { return 0; } int ShadowLights(float (*)[5], int) { return 0; }
int main(int n, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0); UINT w = atoi(v[2]), h = atoi(v[3]); int frames = n > 5 ? atoi(v[5]) : 2, msaa = n > 7 ? atoi(v[7]) : 0; g_on = n > 6 && atoi(v[6]); g_light = true;
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION); HWND wnd = CreateWindowA("static", "x", WS_POPUP, 0, 0, 64, 64, 0, 0, 0, 0);
    D3DPRESENT_PARAMETERS pp = {}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.BackBufferWidth = w; pp.BackBufferHeight = h; pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8; pp.hDeviceWindow = wnd; pp.MultiSampleType = (D3DMULTISAMPLE_TYPE)msaa;
    IDirect3DDevice9* dev = nullptr; HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev); if (FAILED(hr)) { printf("no device %lx\n", hr); return 1; }
    std::vector<BYTE> px(w * h * 4); FILE* f = fopen(v[1], "rb"); fread(px.data(), 1, px.size(), f); fclose(f);
    IDirect3DSurface9 *sys, *plain, *back; dev->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &plain, nullptr); dev->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr); D3DLOCKED_RECT lr; sys->LockRect(&lr, nullptr, 0); for (UINT y = 0; y < h; y++) memcpy((BYTE*)lr.pBits + y * lr.Pitch, &px[y * w * 4], w * 4); sys->UnlockRect();
    dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back); g_dev = dev; g_preHud = true;
    DWORD state0[3], state1[3]; D3DVIEWPORT9 v0, v1; dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE); dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    auto states = [&](DWORD* s) { dev->GetRenderState(D3DRS_ALPHABLENDENABLE, s); dev->GetRenderState(D3DRS_SRCBLEND, s + 1); dev->GetRenderState(D3DRS_ZENABLE, s + 2); }; states(state0); dev->GetViewport(&v0);
    for (int i = 0; i < frames; i++) { dev->UpdateSurface(sys, nullptr, plain, nullptr); dev->StretchRect(plain, nullptr, back, nullptr, D3DTEXF_NONE); dev->BeginScene(); CrtBeforeHud(); dev->EndScene(); if (g_on) CrtDraw(dev); }
    states(state1); dev->GetViewport(&v1); IDirect3DSurface9 *rt, *ds; dev->GetRenderTarget(0, &rt); dev->GetDepthStencilSurface(&ds);
    printf("%s, state back: %d, view back: %d, target back: %d, depth back: %d\n", g_light ? "light on" : "LIGHT OFF", !memcmp(state0, state1, 12), !memcmp(&v0, &v1, sizeof v0), rt == back, ds != nullptr);
    dev->StretchRect(back, nullptr, plain, nullptr, D3DTEXF_NONE); hr = dev->GetRenderTargetData(plain, sys); if (FAILED(hr)) { printf("read back %lx\n", hr); return 1; } sys->LockRect(&lr, nullptr, D3DLOCK_READONLY); for (UINT y = 0; y < h; y++) memcpy(&px[y * w * 4], (BYTE*)lr.pBits + y * lr.Pitch, w * 4); sys->UnlockRect(); f = fopen(v[4], "wb"); fwrite(px.data(), 1, px.size(), f); fclose(f);
    rt->Release(); ds->Release(); back->Release(); plain->Release(); sys->Release(); CrtRelease(); hr = dev->Reset(&pp); printf("reset after it: %lx\n", hr);
}
