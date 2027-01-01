// Classic Trilogy Enhanced: our own graphics plugin (scripts\cte.asi, loaded by the ASI loader in all three games).
//
// It also makes the launcher's in-game changes from inside the game (tweaks.cpp) and draws the CRT screen (crt.cpp).
//
// Hooks the Direct3D 9 device the games end up on (III/VC: D3D8 -> d3d8to9 -> dxwrapper -> the system's d3d9; SA:
// dxwrapper -> the system's d3d9) and reports what it sees in scripts\cte.log (the base for reverse-Z and LOD fades too).
//
// How: a throw-away NULLREF device from the system's d3d9.dll (full path, not the game folder's dxwrapper d3d9.dll)
// gives the addresses of IDirect3DDevice9::Present and ::Reset in the system's code; every device of the game ends in
// that code, whatever wraps it, so hooking it there (MinHook) sees the game's real device.

#include <windows.h>
#include <d3d9.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdarg>
#include <share.h>
#include "MinHook.h"
#include "frames.h"

static FILE* g_log;
static CRITICAL_SECTION g_logLock;

void Log(const char* fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_logLock);
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(g_log, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(g_log, fmt, a); va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_logLock);
}

static const char* FormatName(D3DFORMAT f)
{
    switch (f)
    {
    case D3DFMT_D16: return "D16";
    case D3DFMT_D24S8: return "D24S8";
    case D3DFMT_D24X8: return "D24X8";
    case D3DFMT_D32: return "D32";
    case D3DFMT_D32F_LOCKABLE: return "D32F";
    case D3DFMT_D24FS8: return "D24FS8";
    case D3DFMT_X8R8G8B8: return "X8R8G8B8";
    case D3DFMT_A8R8G8B8: return "A8R8G8B8";
    case D3DFMT_R5G6B5: return "R5G6B5";
    case D3DFMT_UNKNOWN: return "UNKNOWN";
    default: return "other";
    }
}

typedef HRESULT(WINAPI* PresentFn)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
typedef HRESULT(WINAPI* ResetFn)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
static PresentFn oPresent;
static ResetFn oReset;
static volatile LONG g_presents, g_described;
volatile LONG g_deviceWindowed = -1;   // tweaks.cpp: alt-tab handling only for a windowed device

static void Describe(IDirect3DDevice9* dev, const char* when)
{
    IDirect3DSwapChain9* sc = nullptr;
    D3DPRESENT_PARAMETERS pp = {};
    if (SUCCEEDED(dev->GetSwapChain(0, &sc)) && sc)
    {
        sc->GetPresentParameters(&pp);
        sc->Release();
    }
    D3DCAPS9 caps = {};
    dev->GetDeviceCaps(&caps);
    IDirect3DSurface9* ds = nullptr;
    D3DSURFACE_DESC dd = {};
    if (SUCCEEDED(dev->GetDepthStencilSurface(&ds)) && ds) { ds->GetDesc(&dd); ds->Release(); }
    InterlockedExchange(&g_deviceWindowed, pp.Windowed ? 1 : 0);
    Log("Device (%s): %ux%u %s, %s, MSAA %d, depth buffer %s (%ux%u), %s", when,
        pp.BackBufferWidth, pp.BackBufferHeight, FormatName(pp.BackBufferFormat), pp.Windowed ? "windowed" : "full screen",
        (int)pp.MultiSampleType, FormatName(dd.Format), dd.Width, dd.Height,
        (caps.DevCaps & D3DDEVCAPS_HWTRANSFORMANDLIGHT) ? "hardware T&L" : "software T&L");
}

void CrtDraw(IDirect3DDevice9* dev);   // crt.cpp
void CrtEase(IDirect3DDevice9* dev, void (*show)(void*), void* with);
void CrtRelease();
void CrtUndo(IDirect3DDevice9* dev);
void CrtStart();

void TweaksFrame();   // tweaks.cpp: per-frame work on the game's thread (quick load)

// Input lag (owner, 2026-12-17: the mouse feels late, most in SA): Direct3D lets the game run up to three frames ahead of the
// graphics card, a tenth of a second at 30 fps. v0.19 waited for the frame before the last one (one frame queued); since v0.22
// (owner: "much less, but still there") the game waits right after Present until the card has shown this frame, so nothing is ever
// queued: at 30 fps the card needs a few ms of the 33, so that wait costs nothing but the lag. Event queries must be gone before Reset.
static IDirect3DQuery9* g_fence;
static IDirect3DDevice9* g_fenceDev;
static bool g_fenceOff;
static void DropFences() { if (g_fence) { g_fence->Release(); g_fence = nullptr; } g_fenceDev = nullptr; }
static double g_cardMs;   // waited for the graphics card, this frame
static void KeepUp(IDirect3DDevice9* dev)
{
    g_cardMs = 0;
    if (g_fenceOff) return;
    if (dev != g_fenceDev)
    {
        DropFences();
        if (FAILED(dev->CreateQuery(D3DQUERYTYPE_EVENT, &g_fence)))
        { DropFences(); g_fenceOff = true; Log("Input lag: the graphics driver has no event queries"); return; }
        g_fenceDev = dev;
    }
    g_fence->Issue(D3DISSUE_END);
    LARGE_INTEGER t0, t1, f; QueryPerformanceCounter(&t0);
    DWORD start = GetTickCount();
    BOOL done = FALSE;
    while (g_fence->GetData(&done, sizeof done, D3DGETDATA_FLUSH) == S_FALSE && GetTickCount() - start < 100) Sleep(0);
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&f);
    g_cardMs = (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart;
}

// How evenly the game runs (frames.h), a line for each minute played; the launcher shows the last one, which is about the whole game.
// "Slow" = longer than 40 ms; "uneven" = how far the time between two pictures is from the one before (what the eye sees as choppy
// although the average is right).
bool GamePlaying();   // play.inl
static void CountFrames()
{
    static LARGE_INTEGER freq, last;
    static FrameStats f;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!freq.QuadPart) { QueryPerformanceFrequency(&freq); last = now; return; }
    double ms = (now.QuadPart - last.QuadPart) * 1000.0 / freq.QuadPart;
    last = now;
    if (f.Add(ms, GamePlaying(), g_cardMs))
        Log("Frames: %.1f a second, %d%% slow, uneven by %.1f ms, longest %.0f ms, waited for the graphics card %.1f ms (over 25 ms: %d%%)",
            f.Fps(), f.Percent(f.slow), f.Uneven(), f.worst, f.Card(), f.Percent(f.cardSlow));
}

static HRESULT WINAPI HookPresent(IDirect3DDevice9* dev, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty)
{
    LONG n = InterlockedIncrement(&g_presents);
    if (InterlockedCompareExchange(&g_described, 1, 0) == 0)
    {
        Log("Present hooked: the game's device is drawing (first frame)");
        Describe(dev, "first frame");
    }
    if (n == 600) Log("600 frames presented");
    CrtDraw(dev);
    struct Show { IDirect3DDevice9* dev; const RECT *src, *dst; HWND wnd; const RGNDATA* dirty; } show = { dev, src, dst, wnd, dirty };
    CrtEase(dev, [](void* p) { Show& s = *(Show*)p; oPresent(s.dev, s.src, s.dst, s.wnd, s.dirty); }, &show);
    TweaksFrame();
    HRESULT hr = oPresent(dev, src, dst, wnd, dirty);
    CrtUndo(dev);
    KeepUp(dev);
    CountFrames();
    return hr;
}

static HRESULT WINAPI HookReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
{
    DropFences();
    CrtRelease();   // our D3DPOOL_DEFAULT texture and state block would make Reset fail
    HRESULT hr = oReset(dev, pp);
    Log("Reset to %ux%u: %s", pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0, SUCCEEDED(hr) ? "ok" : "failed");
    if (SUCCEEDED(hr)) InterlockedExchange(&g_described, 0);   // describe again on the next frame
    return hr;
}

void StartTweaks();   // tweaks.cpp: the in-game changes

static DWORD WINAPI Init(LPVOID)
{
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\d3d9.dll");
    HMODULE d3d9 = LoadLibraryW(path);
    if (!d3d9) { Log("Couldn't load the system's d3d9.dll (%lu)", GetLastError()); return 0; }
    typedef IDirect3D9*(WINAPI* CreateFn)(UINT);
    auto create = (CreateFn)GetProcAddress(d3d9, "Direct3DCreate9");
    IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    if (!d3d) { Log("Direct3DCreate9 failed"); return 0; }

    HWND w = CreateWindowExA(0, "STATIC", "cte", WS_OVERLAPPEDWINDOW, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
    D3DPRESENT_PARAMETERS pp = {};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.hDeviceWindow = w;
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, w,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT, &pp, &dev);
    if (FAILED(hr) || !dev)
    {
        Log("Couldn't create the probe device (0x%08lx)", (unsigned long)hr);
        d3d->Release(); DestroyWindow(w);
        return 0;
    }
    void** vt = *(void***)dev;
    void* present = vt[17];
    void* reset = vt[16];
    dev->Release(); d3d->Release(); DestroyWindow(w);

    MH_STATUS mh = MH_Initialize();   // already started when the audio redirect (tweaks.cpp) is on
    if (mh != MH_OK && mh != MH_ERROR_ALREADY_INITIALIZED) { Log("MinHook didn't start"); return 0; }
    bool ok = MH_CreateHook(present, (void*)&HookPresent, (void**)&oPresent) == MH_OK
           && MH_CreateHook(reset, (void*)&HookReset, (void**)&oReset) == MH_OK
           && MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
    Log(ok ? "Hooks set: Present at %p, Reset at %p (system d3d9)" : "Couldn't hook Present %p / Reset %p", present, reset);
    return 0;
}

// A crash leaves its place in the log (the launcher shows it only when the game really ended that way: some of these are caught by whoever
// made them): the address, what it touched, what we were doing, and the calls of the game on the way there
extern const char* volatile g_doing;   // tweaks.cpp
#include <cstdint>
static LONG CALLBACK Crash(EXCEPTION_POINTERS* e)
{
    const EXCEPTION_RECORD* r = e->ExceptionRecord;
    static volatile LONG told;
    if (r->ExceptionCode != EXCEPTION_ACCESS_VIOLATION && r->ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION && r->ExceptionCode != EXCEPTION_INT_DIVIDE_BY_ZERO) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&told) > 20) return EXCEPTION_CONTINUE_SEARCH;
    uint32_t at = (uint32_t)(uintptr_t)r->ExceptionAddress;
    char whose[MAX_PATH] = "?";
    HMODULE m = nullptr; uint32_t base = 0;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char*)(uintptr_t)at, &m) && m)
    { base = (uint32_t)(uintptr_t)m; GetModuleFileNameA(m, whose, MAX_PATH); const char* n = strrchr(whose, '\\'); if (n) memmove(whose, n + 1, strlen(n)); }
    char way[160] = ""; int n = 0;
    for (uint32_t s = e->ContextRecord->Esp, i = 0; i < 400 && n < 8; i++, s += 4)
    {
        uint32_t v = 0; uint8_t before = 0; SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)s, &v, 4, &got) || got != 4) break;
        if (v < 0x401005 || v > 0x900000 || !ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)(v - 5), &before, 1, &got) || before != 0xE8) continue;
        n += 1; sprintf(way + strlen(way), " %X", v);
    }
    Log("Crash at 0x%08X (%s+0x%X), touching 0x%08X, while %s; calls:%s", at, whose, at - base, r->NumberParameters > 1 ? (uint32_t)r->ExceptionInformation[1] : 0, g_doing, way);
    return EXCEPTION_CONTINUE_SEARCH;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_logLock);
        wchar_t me[MAX_PATH];
        GetModuleFileNameW(inst, me, MAX_PATH);
        wchar_t* dot = wcsrchr(me, L'.');
        if (dot) wcscpy_s(dot, MAX_PATH - (dot - me), L".log");
        g_log = _wfsopen(me, L"w", _SH_DENYNO);
        Log("Classic Trilogy Enhanced plugin %s loaded", CTE_VERSION);
        AddVectoredExceptionHandler(0, Crash);
        // Data changes and the audio redirect before the game's own code runs; code changes later, from their own thread
        StartTweaks();
        CrtStart();
        // Devices can't be created under the loader lock: probe from a thread
        HANDLE t = CreateThread(nullptr, 0, Init, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
