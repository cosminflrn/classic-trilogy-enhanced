// Test: the fades into black and out of it (crt.cpp, CrtEase) on a real Direct3D 9 device: a screen is needed (Xvfb and software GL do), so it isn't in
// run.sh. i686-w64-mingw32-g++ -std=c++17 -O2 -D_WIN32_WINNT=0x0601 -I<made-up crt_ps.h, bright_ps.h> tools/test/ease.cpp -ld3d9 -luser32 -lgdi32 -static
#include "../../plugin/src/crt.cpp"
#include <cstdio>
#include <cstdint>
#include <cstdarg>
void Log(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); printf("\n"); va_end(a); }
static bool cover, in; static float dark;
float PictureGamma() { return 1; } bool CoverFrame() { return cover; } float EaseDark() { return dark; } bool EaseIn() { bool b = in; in = false; return b; }
const wchar_t* OverlayText() { return nullptr; } int HoldPicture() { return 0; }
bool UnderHudGone() { return false; } bool GameShown() { return true; }
static IDirect3DDevice9* dev; static IDirect3DSurface9* sys; static int shown, first = -1, last = -1; static bool up = true;
static int Look() { IDirect3DSurface9* b; dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &b); dev->GetRenderTargetData(b, sys); b->Release(); D3DLOCKED_RECT r; sys->LockRect(&r, 0, D3DLOCK_READONLY); int v = ((uint8_t*)r.pBits)[r.Pitch * 100 + 4 * 100 + 2]; sys->UnlockRect(); return v; }
static void Show(void*) { int v = Look(); if (first < 0) first = v; if (v < last) up = false; last = v; shown++; dev->Present(0, 0, 0, 0); }
int main()
{
    HWND w = CreateWindowA("STATIC", "x", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 320, 240, 0, 0, 0, 0); IDirect3D9* d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.BackBufferWidth = 320; pp.BackBufferHeight = 240; pp.hDeviceWindow = w;
    if (FAILED(d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev))) { printf("no device\n"); return 1; }
    dev->CreateOffscreenPlainSurface(320, 240, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, 0);
    auto frame = [&]() { dev->Clear(0, 0, D3DCLEAR_TARGET, 0xFFC86432, 1, 0); CrtDraw(dev); CrtEase(dev, Show, 0); int v = Look(); dev->Present(0, 0, 0, 0); return v; };
    int plain = frame(); dark = 0.5f; int half = frame(); dark = 1; int full = frame(); dark = 0; cover = in = true; int black = frame(); frame(); cover = false; int after = frame(); int n = shown; int next = frame();
    printf("plain %d, half %d, full %d, covered %d; then %d pictures from %d to %d, rising %d, itself %d, next %d (%d more)\n", plain, half, full, black, n, first, last, up, after, next, shown - n);
    bool ok = plain == 200 && abs(half - 100) < 3 && full == 0 && black == 0 && n > 5 && first < 20 && last > 150 && up && after == 200 && next == 200 && shown == n; printf(ok ? "ok\n" : "BAD\n"); return !ok;
}
