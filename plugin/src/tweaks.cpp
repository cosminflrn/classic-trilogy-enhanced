// Classic Trilogy Enhanced: in-game changes, made from inside the game by our plugin (scripts\cte.asi).
//
// The launcher only starts the game (with CTE_GAME and CTE_CITYLIFE in its environment); everything below runs in the
// game's own process, like any other mod. Nothing on disk changes, and no other program writes into the game.
//
// Every change finds its place by the game's own code pattern ("??" = any byte, must match exactly once) and reads data
// addresses out of the instructions that use them, so any .exe with the same code works (any v1.0 build, other regions,
// no-disk builds); otherwise it is skipped and logged.
// - Early (when the plugin loads, before the game's own code runs): data only.
// - Late (code changes): 2.4 s after the game window appears, tried again every 2.4 s for a minute. Patching code before
//   the other mods have started crashed SA (v0.15.0): they check the original code when they load.
// - While the game runs: the frame limiter flag is held at 1, City life density put back when a mission resets it, and the
//   menu's Resolution row kept on the mode in use (about every millisecond).
// - Better audio: the game's NTDLL!LdrLoadDll is hooked so any "...\dsound.dll" loads DSOAL's from the game folder
//   (GTA III's Miles loads System32 DSOUND.DLL by full path and by bare name; .local folders are ignored on Windows 11).
//
// Log lines the launcher reads after the game closes (scripts\cte.log): "Tweak list: a | b", "Tweak applied: name ...",
// "Tweak skipped: name ...".

#include <windows.h>
#include <winternl.h>
#include <mmsystem.h>
#include <vector>
#include <string>
#include <functional>
#include <memory>
#include <algorithm>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include "MinHook.h"

void Log(const char* fmt, ...);

// ------------------------------------------------------------------
// Guarded memory access (a packed .exe may have pages that can't be read)
// ------------------------------------------------------------------

#ifdef _MSC_VER
static bool Peek(uint32_t a, void* out, size_t n)
{
    __try { memcpy(out, (const void*)(uintptr_t)a, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool Poke(uint32_t a, const void* in, size_t n)
{
    __try { memcpy((void*)(uintptr_t)a, in, n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
#else
static bool Peek(uint32_t a, void* out, size_t n) { memcpy(out, (const void*)(uintptr_t)a, n); return true; }
static bool Poke(uint32_t a, const void* in, size_t n) { memcpy((void*)(uintptr_t)a, in, n); return true; }
#endif

// Code or read-only data: made writable for the change, then put back
static bool WriteCode(uint32_t at, const std::vector<uint8_t>& b)
{
    if (b.empty()) return false;
    void* p = (void*)(uintptr_t)at;
    DWORD old;
    if (!VirtualProtect(p, b.size(), PAGE_EXECUTE_READWRITE, &old)) return false;
    bool ok = Poke(at, b.data(), b.size());
    VirtualProtect(p, b.size(), old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, b.size());
    return ok;
}

// New code for a tweak: written while the memory is read-write, then made read-execute
static uint32_t PlaceCave(const std::vector<uint8_t>& code, uint32_t at)
{
    void* p = (void*)(uintptr_t)at;
    memcpy(p, code.data(), code.size());
    DWORD old;
    if (!VirtualProtect(p, 256, PAGE_EXECUTE_READ, &old)) return 0;
    FlushInstructionCache(GetCurrentProcess(), p, code.size());
    return at;
}

// ------------------------------------------------------------------
// A copy of the game's .exe as loaded, searched by code pattern
// ------------------------------------------------------------------

struct Image
{
    uint32_t Base = 0;
    std::vector<uint8_t> Data;

    bool Has(uint32_t a, size_t n) const { return a >= Base && (size_t)(a - Base) + n <= Data.size(); }
    uint8_t B(uint32_t a) const { return Has(a, 1) ? Data[a - Base] : 0; }
    uint32_t U32(uint32_t a) const { uint32_t v = 0; if (Has(a, 4)) memcpy(&v, &Data[a - Base], 4); return v; }
    float F32(uint32_t a) const { float v = 0; if (Has(a, 4)) memcpy(&v, &Data[a - Base], 4); return v; }
    std::vector<uint8_t> At(uint32_t a, size_t n) const
    {
        if (!Has(a, n)) return std::vector<uint8_t>();
        return std::vector<uint8_t>(Data.begin() + (a - Base), Data.begin() + (a - Base) + n);
    }

    // "8A 45 ?? E9" -> every address where it matches
    std::vector<uint32_t> Find(const char* pattern) const
    {
        std::vector<int> want;
        for (const char* p = pattern; *p; )
        {
            while (*p == ' ') p++;
            if (!*p) break;
            if (p[0] == '?') { want.push_back(-1); p += (p[1] == '?') ? 2 : 1; }
            else { want.push_back((int)strtol(std::string(p, 2).c_str(), nullptr, 16)); p += 2; }
        }
        std::vector<uint32_t> hits;
        if (want.empty() || Data.size() < want.size()) return hits;
        size_t last = Data.size() - want.size();
        for (size_t i = 0; i <= last; i++)
        {
            if (want[0] >= 0)
            {
                const void* f = memchr(&Data[i], want[0], last - i + 1);
                if (!f) break;
                i = (const uint8_t*)f - Data.data();
            }
            size_t k = 1;
            while (k < want.size() && (want[k] < 0 || Data[i + k] == want[k])) k++;
            if (k == want.size()) hits.push_back(Base + (uint32_t)i);
        }
        return hits;
    }

    // Exactly one match, or 0
    uint32_t One(const char* pattern) const { auto h = Find(pattern); return h.size() == 1 ? h[0] : 0; }
};

// The game's .exe, page by page; unreadable pages read as zeros
static bool Snapshot(Image& img)
{
    uint8_t* base = (uint8_t*)GetModuleHandleW(nullptr);
    if (!base) return false;
    IMAGE_DOS_HEADER dos;
    if (!Peek((uint32_t)(uintptr_t)base, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew > 0xF00) return false;
    IMAGE_NT_HEADERS32 nt;
    if (!Peek((uint32_t)(uintptr_t)(base + dos.e_lfanew), &nt, sizeof nt)) return false;
    size_t size = nt.OptionalHeader.SizeOfImage;
    if (size == 0 || size > 0x8000000) return false;
    img.Base = (uint32_t)(uintptr_t)base;
    img.Data.assign(size, 0);
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    for (size_t off = 0; off < size; )
    {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(base + off, &mbi, sizeof mbi)) break;
        size_t end = (size_t)((uint8_t*)mbi.BaseAddress + mbi.RegionSize - base);
        if (end > size) end = size;
        if (end <= off) break;
        if (mbi.State == MEM_COMMIT && (mbi.Protect & readable) && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
            Peek((uint32_t)(uintptr_t)(base + off), &img.Data[off], end - off);
        off = end;
    }
    return true;
}

static std::vector<uint8_t> Hex(const char* hex) { std::vector<uint8_t> b; for (const char* p = hex; p[0] && p[1]; ) { if (*p == ' ') { p++; continue; } b.push_back((uint8_t)strtol(std::string(p, 2).c_str(), nullptr, 16)); p += 2; } return b; }
static void Add32(std::vector<uint8_t>& c, uint32_t v) { uint8_t b[4]; memcpy(b, &v, 4); c.insert(c.end(), b, b + 4); }
// rel32 for a 5-byte jmp/call at 'at' that goes to 'to'
static void AddRel(std::vector<uint8_t>& c, uint32_t at, uint32_t to) { Add32(c, to - (at + 5)); }
// The address of the last opcode byte just added to a cave at 'at'
static uint32_t Here(const std::vector<uint8_t>& c, uint32_t at) { return at + (uint32_t)c.size() - 1; }

// ------------------------------------------------------------------
// Tweaks
// ------------------------------------------------------------------

struct Tweak
{
    std::string Name;
    uint32_t Address = 0;
    std::vector<uint8_t> Write;
    std::function<bool(const Image&)> Locate;               // finds the place, sets Address (and the data the rest needs)
    std::function<std::vector<uint8_t>(uint32_t)> Cave;     // optional: code placed in new memory; gets that memory's address
    std::function<std::vector<uint8_t>(uint32_t)> WriteFor; // with Cave: the bytes for Address, given the cave's address
    uint32_t Hold = 0;                                      // optional: a byte kept at 1 while the game runs
    float Density = 0;                                      // optional: put back when a mission resets it to 1.0
    std::function<void()> Keep;                             // optional: run about every millisecond while the game runs
    std::function<bool(const Tweak&)> Apply;                // optional: does the writing itself (more than one place)
    bool Late = false;                                      // code changes: only once the game and its mods have started
    bool Applied = false, GaveUp = false;
};

static std::vector<Tweak> g_tweaks;

// ------------------------------------------------------------------
// III/VC radio: mouse wheel down = previous station (the games only have "next station")
// ------------------------------------------------------------------
// The car's radio code asks the pad "change station just pressed?" (L1, where the "next station" binding lands) and then
// adds 1 to a counter of presses; a moment later the counter is added to the station with wrap-around (III: 9 stations
// + off, 10 places, or 11 when its flag is set; VC: 9 stations, MP3, off: (station + counter) mod 11, MP3 skipped when
// there are no user tracks). So "previous" = the counter grows by one lap minus one. Our plugin: (1) the call to the pad
// check goes to ours: true as before, or true when the mouse wheel just went down (DirectInput, read by our hook on
// GetDeviceState); (2) the counter's "inc" calls ours, which adds 1 or the lap-minus-one. Everything else (which cars
// have a radio, the station name shown, the sounds) stays the game's.

static volatile LONG g_wheelSteps;     // mouse wheel notches still to play: + next (down), - previous (up)
static volatile DWORD g_wheelTick;     // last wheel movement
typedef HRESULT(WINAPI* GetDeviceStateFn)(void* self, DWORD size, void* data);
static GetDeviceStateFn oGetDeviceState;
static volatile LONG g_wheelSeen;

static HRESULT WINAPI HookGetDeviceState(void* self, DWORD size, void* data)
{
    HRESULT hr = oGetDeviceState(self, size, data);
    if (SUCCEEDED(hr) && data && (size == 16 || size == 20))   // DIMOUSESTATE / DIMOUSESTATE2: lX, lY, lZ, buttons
    {
        LONG z = ((LONG*)data)[2];
        if (z)
        {
            LONG notches = (z < 0 ? -z : z) / 120; if (notches < 1) notches = 1;
            LONG v = g_wheelSteps + (z < 0 ? notches : -notches);
            g_wheelSteps = v > 10 ? 10 : v < -10 ? -10 : v;   // a fast spin plays out at most ten stations
            g_wheelTick = GetTickCount();
            if (InterlockedIncrement(&g_wheelSeen) == 1) Log("Radio: mouse wheel seen (DirectInput)");
        }
    }
    return hr;
}

// GetDeviceState is the same code for every DirectInput 8 device: found on a mouse device of our own
static void HookDirectInput()
{
    static const GUID iidDI8A = { 0xBF798030, 0x483A, 0x4DA2, { 0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00 } };
    static const GUID sysMouse = { 0x6F1D2B60, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };
    typedef HRESULT(WINAPI* CreateFn)(HINSTANCE, DWORD, const GUID&, void**, void*);
    HMODULE di = LoadLibraryW(L"dinput8.dll");
    CreateFn create = di ? (CreateFn)GetProcAddress(di, "DirectInput8Create") : nullptr;
    void* dinput = nullptr;
    if (!create || FAILED(create(GetModuleHandleW(nullptr), 0x0800, iidDI8A, &dinput, nullptr)) || !dinput)
    { Log("Radio: couldn't start DirectInput to watch the mouse wheel"); return; }
    void** diVtbl = *(void***)dinput;
    typedef HRESULT(WINAPI* CreateDeviceFn)(void*, const GUID&, void**, void*);
    void* mouse = nullptr;
    if (FAILED(((CreateDeviceFn)diVtbl[3])(dinput, sysMouse, &mouse, nullptr)) || !mouse)
    { ((ULONG(WINAPI*)(void*))diVtbl[2])(dinput); Log("Radio: couldn't open the mouse in DirectInput"); return; }
    void* target = (*(void***)mouse)[9];   // IDirectInputDevice8::GetDeviceState
    MH_STATUS s = MH_Initialize();
    bool ok = (s == MH_OK || s == MH_ERROR_ALREADY_INITIALIZED)
           && MH_CreateHook(target, (void*)&HookGetDeviceState, (void**)&oGetDeviceState) == MH_OK && MH_EnableHook(target) == MH_OK;
    ((ULONG(WINAPI*)(void*))(*(void***)mouse)[2])(mouse);
    ((ULONG(WINAPI*)(void*))diVtbl[2])(dinput);
    if (!ok) Log("Radio: couldn't hook the mouse reading");
}

struct Radio { uint32_t padCheck = 0, counter = 0, flag = 0, mp3Fn = 0, mp3This = 0, stationOff = 0, disabledOff = 0; bool disabledWord = false, vc = false; };
static Radio g_radio;
static uint32_t g_radioInc;         // the counter's "inc dword [counter]" (6 bytes)
static bool g_radioWanted;          // III/VC: the DirectInput hook is set from the tweak thread (not DllMain)
static volatile LONG g_radioBack;   // the press being counted is "previous"

typedef bool(__thiscall* PadCheckFn)(void* pad);
typedef bool(__thiscall* Mp3Fn)(void* self);

// Owner's choice (2026-12-12): wheel down = next station, wheel up = previous. The direction comes from the wheel alone
// (DirectInput notches, one station each, played one per frame so fast spins stay exact); the game's own "next station"
// press counts only when the wheel hasn't moved lately (a key, not our wheel-up binding).
static bool __fastcall RadioPadCheck(void* pad, void*)
{
    bool key = ((PadCheckFn)(uintptr_t)g_radio.padCheck)(pad);
    if (g_wheelSteps && GetTickCount() - g_wheelTick > 1000) g_wheelSteps = 0;   // turned on foot (weapons), not for the radio
    LONG steps = g_wheelSteps;
    if (!steps)
    {
        if (key && GetTickCount() - g_wheelTick > 300) { g_radioBack = 0; return true; }
        return false;
    }
    InterlockedExchangeAdd(&g_wheelSteps, steps > 0 ? -1 : 1);
    uint16_t disabled = 0;
    Peek((uint32_t)(uintptr_t)pad + g_radio.disabledOff, &disabled, g_radio.disabledWord ? 2 : 1);
    if (disabled) { g_wheelSteps = 0; return false; }   // the player's controls are off (cutscenes, scripts)
    g_radioBack = steps < 0 ? 1 : 0;
    return true;
}

// Replaces "inc dword [counter]"; esi = the vehicle in VC
extern "C" void __cdecl RadioCount(uint32_t esi)
{
    int32_t* counter = (int32_t*)(uintptr_t)g_radio.counter;
    int step = 1;
    if (g_radioBack)
    {
        if (!g_radio.vc)
        {
            int32_t flag = 0;
            Peek(g_radio.flag, &flag, 4);
            step = flag ? 10 : 9;
        }
        else
        {
            uint8_t station = 0;
            Peek(esi + g_radio.stationOff, &station, 1);
            int target = (station + *counter + 10) % 11;
            step = (target == 9 && !((Mp3Fn)(uintptr_t)g_radio.mp3Fn)((void*)(uintptr_t)g_radio.mp3This)) ? 9 : 10;
        }
        g_radioBack = 0;
    }
    *counter += step;
}

#ifdef _MSC_VER
__declspec(naked) static void RadioCountStub()
{
    __asm { pushfd
            pushad
            push esi
            call RadioCount
            add esp, 4
            popad
            popfd
            ret }
}
#else
extern "C" void RadioCountStub();
asm(".text\n_RadioCountStub:\n pushfl\n pushal\n pushl %esi\n call _RadioCount\n addl $4, %esp\n popal\n popfl\n ret\n");
#endif

static bool ApplyRadio(const Tweak& t)
{
    // the call: 6A 00 E8 GetPad 59 89 C1 E8 <pad check>
    std::vector<uint8_t> call; AddRel(call, t.Address + 10, (uint32_t)(uintptr_t)&RadioPadCheck);
    std::vector<uint8_t> inc{ 0xE8 }; AddRel(inc, g_radioInc, (uint32_t)(uintptr_t)&RadioCountStub); inc.push_back(0x90);
    return WriteCode(g_radioInc, inc) && WriteCode(t.Address + 11, call);
}

// ------------------------------------------------------------------
// In-game "Restore defaults" = our defaults (assets/defaults, built into the plugin by CI: plugin/src/embed.py)
// ------------------------------------------------------------------
// III and VC: the menu's restore is a switch on the page (III 5 sound / 6 display / 0x23 controls, VC 3 / 4 / 0x1A) whose
// cases set Rockstar's values and then save. The settings file layout comes from the game's own save function (controls
// block, then "push size / push address / push file / call write" per value); our file must have exactly that size.
// - Each case's constants are rewritten with our file's values (so the game's own code also hands them to the audio
//   engine etc.); values a case sets from a zeroed register are copied after it instead.
// - What the launcher sets at every launch (resolution, frame limiter, trails, frame sync, brightness) is left alone:
//   those writes become NOPs, so the values stay as they were.
// - The controls page also gets our key bindings, copied right before the game saves.
// What a page doesn't reset stays as the player left it.

#include "defaults.h"

static bool g_betterAudio;          // DSOAL redirect on (RedirectDsound): EAX 3 is the provider to restore
struct RField { int kind; uint32_t v, off, size; };
struct RAudio { uint32_t field; int kind; uint32_t off, setter, ecx; bool store; };   // a sound value that also goes to the audio engine   // kind 0: absolute address, 1: offset in the menu object
struct RPatch { uint32_t at; std::vector<uint8_t> bytes; };
struct Restore
{
    uint32_t save = 0, ctlBase = 0, ctlDisp = 0, ctlOff = 0, nact = 0, ctlPage = 0;
    uint32_t pairByteFrom = 0, pairByteTo = 0, pairFloatFrom = 0, pairFloatTo = 0;
    std::vector<std::pair<uint32_t, std::vector<RField>>> copies;   // per page: fields copied after the case
    std::vector<RPatch> patches;
    std::vector<RAudio> audio;   // sound page: set and handed to the audio engine after the case
    uint32_t soundPage = 0;
    std::vector<uint8_t> data;   // our file, with what depends on this install (trails) filled in
    const unsigned char* file = nullptr;
    int changed = 0, kept = 0;
};
static Restore g_restore;
static uint32_t g_restoreSwitch, g_restoreJoin;
static bool g_restoreVc;
extern "C" { volatile int32_t g_restorePage = -1; }

typedef void(__thiscall* SaveFn)(void* menu);

static void __fastcall RestoreSave(void* menu, void*)
{
    int32_t page = g_restorePage;
    g_restorePage = -1;
    int n = 0;
    for (auto& p : g_restore.copies)
    {
        if ((int32_t)p.first != page) continue;
        for (auto& f : p.second) { Poke(f.kind ? (uint32_t)(uintptr_t)menu + f.v : f.v, g_restore.file + f.off, f.size); n++; }
    }
    typedef uint8_t(__thiscall* AudioSetFn)(void* self, int v);
    if ((uint32_t)page == g_restore.soundPage)
        for (auto& a : g_restore.audio)
        {
            uint32_t at = a.kind ? (uint32_t)(uintptr_t)menu + a.field : a.field;
            int8_t v = (int8_t)g_restore.file[a.off];
            Poke(at, &v, 1);
            uint8_t got = ((AudioSetFn)(uintptr_t)a.setter)((void*)(uintptr_t)a.ecx, v);
            if (a.store) Poke(at, &got, 1);
            n++;
        }
    if ((uint32_t)page == g_restore.ctlPage && g_restore.nact)
        for (uint32_t t = 0; t < 4; t++)
            for (uint32_t a = 0; a < g_restore.nact; a++, n++)
                Poke(g_restore.ctlBase + g_restore.ctlDisp + a * 0x20 + t * 8, g_restore.file + g_restore.ctlOff + (t * g_restore.nact + a) * 8, 8);
    // what III's settings loader derives right after reading the file
    if (g_restore.pairByteFrom) { uint8_t v; if (Peek(g_restore.pairByteFrom, &v, 1)) Poke(g_restore.pairByteTo, &v, 1); }
    if (g_restore.pairFloatFrom) { float v; if (Peek(g_restore.pairFloatFrom, &v, 4)) Poke(g_restore.pairFloatTo, &v, 4); }
    if (page >= 0) Log("Restore defaults: menu page 0x%X set to ours (%d values copied besides the case's own)", page, n);
    ((SaveFn)(uintptr_t)g_restore.save)(menu);
}

// Replaces "mov eax, page / sub page, first case" at the switch: notes the page; the flags stay those of the sub
#ifdef _MSC_VER
__declspec(naked) static void RestorePageStubIii() { __asm { mov g_restorePage, edi
                                                             mov eax, edi
                                                             sub edi, 5
                                                             ret } }
__declspec(naked) static void RestorePageStubVc() { __asm { mov g_restorePage, esi
                                                            mov eax, esi
                                                            sub esi, 3
                                                            ret } }
#else
extern "C" void RestorePageStubIii();
extern "C" void RestorePageStubVc();
asm(".text\n_RestorePageStubIii:\n movl %edi, _g_restorePage\n movl %edi, %eax\n subl $5, %edi\n ret\n"
    "_RestorePageStubVc:\n movl %esi, _g_restorePage\n movl %esi, %eax\n subl $3, %esi\n ret\n");
#endif

// The game's save function, read as data: every value in file order, and where the controls block sits
static bool ParseSave(const Image& img, uint32_t save, size_t fileSize, std::vector<RField>& fields, uint32_t& ctlOff, uint32_t ctlBase, uint32_t nact)
{
    struct Push { int kind; uint32_t v; };   // 0 constant, 1 menu offset, 2 file
    std::vector<Push> st;
    Push lea{ 1, 0 };
    uint32_t off = 0, ecx = 0, ecxAt = 0;
    bool controls = false;
    for (uint32_t i = save; i < save + 0x600 && img.Has(i, 6); )
    {
        uint8_t o = img.B(i);
        if (o == 0x6A) { st.push_back({ 0, img.B(i + 1) }); i += 2; }
        else if (o == 0x68) { st.push_back({ 0, img.U32(i + 1) }); i += 5; }
        else if (o == 0x8D && img.B(i + 1) == 0x43) { lea = { 1, img.B(i + 2) }; i += 3; }
        else if (o == 0x8D && img.B(i + 1) == 0x83) { lea = { 1, img.U32(i + 2) }; i += 6; }
        else if (o == 0x50) { st.push_back(lea); i += 1; }
        else if (o == 0x53) { st.push_back({ 1, 0 }); i += 1; }
        else if (o == 0x55) { st.push_back({ 2, 0 }); i += 1; }
        else if (o == 0xB9) { ecx = img.U32(i + 1); ecxAt = i; i += 5; }
        else if (o == 0xE8)
        {
            size_t n = st.size();
            if (n >= 3 && st[n - 1].kind == 2 && st[n - 3].kind == 0)
            {
                fields.push_back({ st[n - 2].kind, st[n - 2].v, off, st[n - 3].v });
                off += st[n - 3].v;
            }
            else if (n && st[n - 1].kind == 2 && ecx == ctlBase && ecxAt == i - 6 && !controls)
            { controls = true; ctlOff = off; off += 4 * nact * 8; }
            st.clear(); i += 5;
        }
        else if (o == 0x83 && img.B(i + 1) == 0xC4) i += 3;
        else if (o == 0x59) i += 1;
        else if (o == 0xC3) break;
        else i += 1;
    }
    return controls && off == fileSize;
}

static bool LocateRestore(const Image& img, const std::string& key)
{
    bool vc = key == "gtavc";
    if (key != "gta3" && !vc) return false;
    Restore r;
    size_t fileSize = vc ? sizeof(g_def_gta_vc) : sizeof(g_def_gta3);
    r.data.assign(vc ? g_def_gta_vc : g_def_gta3, (vc ? g_def_gta_vc : g_def_gta3) + fileSize);
    uint32_t sw, join, starts[3], ids[3];
    if (!vc)
    {
        sw = img.One("89 F8 83 EF 05 74 ?? 83 EF 01 0F 84 ?? ?? ?? ?? 83 EF 1C 0F 84 ?? ?? ?? ?? 83 EF 01 0F 84");
        uint32_t j = img.One("C6 05 ?? ?? ?? ?? 00 89 E9 E8 ?? ?? ?? ?? 89 E9 6A 02 E8");
        if (!sw || !j) return false;
        join = j + 7;
        starts[0] = sw + 7 + (int8_t)img.B(sw + 6); starts[1] = sw + 16 + img.U32(sw + 12); starts[2] = sw + 34 + img.U32(sw + 30);
        ids[0] = 5; ids[1] = 6; ids[2] = 0x23;
    }
    else
    {
        sw = img.One("89 F0 83 EE 03 74 ?? 83 EE 01 0F 84 ?? ?? ?? ?? 83 EE 16 0F 84 ?? ?? ?? ?? E9");
        join = img.One("89 E9 E8 ?? ?? ?? ?? C7 85 ?? ?? 00 00 02 00 00 00 C7 85");
        if (!sw || !join) return false;
        starts[0] = sw + 7 + (int8_t)img.B(sw + 6); starts[1] = sw + 16 + img.U32(sw + 12); starts[2] = sw + 25 + img.U32(sw + 21);
        ids[0] = 3; ids[1] = 4; ids[2] = 0x1A;
    }
    if (join < sw || join - sw > 0x400 || !(starts[0] < starts[1] && starts[1] < starts[2] && starts[2] < join)) return false;
    r.ctlPage = ids[2];
    r.save = join + 7 + img.U32(join + 3);
    uint32_t c = img.One("BE ?? ?? ?? ?? 8B 7C 24 04 89 C0 8D 84 37 ?? ?? ?? ?? 6A 08 50 53 E8 ?? ?? ?? ?? 45 83 C4 0C 83 C6 20 83 FD ??");
    if (!c) return false;
    r.ctlBase = img.U32(c + 1); r.ctlDisp = img.U32(c + 14); r.nact = img.B(c + 36);
    std::vector<RField> fields;
    if (!ParseSave(img, r.save, fileSize, fields, r.ctlOff, r.ctlBase, r.nact)) { Log("Restore defaults: the game's settings layout doesn't match our file"); return false; }
    if (!vc)
    {
        uint32_t p = img.One("A0 ?? ?? ?? ?? 59 D9 05 ?? ?? ?? ?? A2 ?? ?? ?? ?? D9 1D");
        if (p) { r.pairByteFrom = img.U32(p + 1); r.pairByteTo = img.U32(p + 13); r.pairFloatFrom = img.U32(p + 8); r.pairFloatTo = img.U32(p + 19); }
    }
    // Offsets after the controls block, as in the launcher's ClassicSettings. Resolution is never touched (the launcher
    // keeps the desktop's); everything else gets ours, the launcher's values included (owner, 2026-12-12).
    uint32_t s = r.ctlOff + 4 * r.nact * 8;
    // the radio station stays the player's too (owner: restore shouldn't change the station): III 64, VC 61
    std::vector<uint32_t> keep = vc ? std::vector<uint32_t>{ 61, 74 } : std::vector<uint32_t>{ 64, 77 };
    if (!vc)
    {
        // III trails: on with Sharptrails (Classic PS2 look), off without it, as the launcher sets them
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring dir = exe; size_t sl = dir.find_last_of(L"\\/"); if (sl != std::wstring::npos) dir.resize(sl);
        bool sharp = GetFileAttributesW((dir + L"\\scripts\\sharptrails.asi").c_str()) != INVALID_FILE_ATTRIBUTES
                  && GetFileAttributesW((dir + L"\\rwd3d9.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
        r.data[s + 78] = sharp ? 1 : 0;
    }
    r.file = r.data.data();
    auto kept = [&](const RField& f) { for (uint32_t k : keep) if (s + k >= f.off && s + k < f.off + f.size) return true; return false; };

    const uint32_t ends[3] = { starts[1], starts[2], join };
    for (int k = 0; k < 3; k++)
    {
        std::vector<RField> copies;
        uint32_t zeroAt = 0, callAt = 0;
        for (uint32_t a = starts[k]; a < ends[k]; )
        {
            uint8_t o = img.B(a), m = img.B(a + 1);
            int kind = -1, len = 0, immAt = 0, immLen = 0; uint32_t v = 0; bool reg = false;
            if ((o == 0x30 || o == 0x31) && m == 0xC0) { zeroAt = a; a += 2; continue; }
            // anything else loaded into al/eax ends the zeroed register
            if (((o == 0x8A || o == 0x8B) && (m & 0x38) == 0) || o == 0xA0 || o == 0xA1 || o == 0xB0 || o == 0xB8) zeroAt = 0;
            if (o == 0xE8) { callAt = a; a += 5; continue; }
            if ((o == 0xC6 || o == 0xC7) && m == 0x05) { kind = 0; v = img.U32(a + 2); immAt = 6; immLen = o == 0xC6 ? 1 : 4; }
            else if ((o == 0xC6 || o == 0xC7) && m == 0x45) { kind = 1; v = img.B(a + 2); immAt = 3; immLen = o == 0xC6 ? 1 : 4; }
            else if ((o == 0xC6 || o == 0xC7) && m == 0x85) { kind = 1; v = img.U32(a + 2); immAt = 6; immLen = o == 0xC6 ? 1 : 4; }
            else if (o == 0xA2 || o == 0xA3) { kind = 0; v = img.U32(a + 1); len = 5; reg = true; }
            else if ((o == 0x88 || o == 0x89) && m == 0x45) { kind = 1; v = img.B(a + 2); len = 3; reg = true; }
            else if ((o == 0x88 || o == 0x89) && m == 0x85) { kind = 1; v = img.U32(a + 2); len = 6; reg = true; }
            else { a++; continue; }
            if (!reg) len = immAt + immLen;
            const RField* f = nullptr;
            for (auto& x : fields) if (x.kind == kind && x.v == v) { f = &x; break; }
            if (f)
            {
                if (kept(*f)) { r.patches.push_back({ a, std::vector<uint8_t>(len, 0x90) }); r.kept++; }
                else if (!reg)
                {
                    std::vector<uint8_t> imm = img.At(a + immAt, immLen);
                    uint8_t old = imm[0];
                    for (uint32_t i = 0; i < f->size && i < (uint32_t)immLen; i++) imm[i] = r.file[f->off + i];
                    r.patches.push_back({ a + immAt, imm }); r.changed++;
                    // III hands the effects volume to the audio engine as "push <the same constant>" right after
                    if (img.B(a + len) == 0x6A && img.B(a + len + 1) == old && imm[0] < 0x80) r.patches.push_back({ a + len + 1, { imm[0] } });
                }
                else if (zeroAt && a - zeroAt <= 0x20 && callAt < zeroAt) copies.push_back(*f);   // a zeroed register
            }
            a += len;
        }
        r.copies.push_back({ ids[k], copies });
    }
    // The sound rows' own code shows which value goes to which audio-engine call
    r.soundPage = ids[0];
    auto fieldOff = [&](int kind, uint32_t v) -> int64_t { for (auto& f : fields) if (f.kind == kind && f.v == v) return f.off; return -1; };
    auto setterAt = [&](uint32_t callAt) { return callAt + 5 + img.U32(callAt + 1); };
    if (!vc)
    {
        // speakers: "dec [field] / cmp [field], 0 / jge / mov [field], 2 / movsx eax, [field] / mov ecx, DMAudio / push eax / call"
        uint32_t sp = img.One("FE 0D ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 00 7D 07 C6 05 ?? ?? ?? ?? 02 0F BE 05 ?? ?? ?? ?? B9 ?? ?? ?? ?? 50 E8");
        // dynamic acoustic modelling: "xor eax, eax / cmp [field], 0 / jnz / inc eax / mov [field], al / mov al, [field] / mov ecx, DMAudio / push eax / call"
        uint32_t dm = img.One("31 C0 80 3D ?? ?? ?? ?? 00 75 01 40 A2 ?? ?? ?? ?? A0 ?? ?? ?? ?? B9 ?? ?? ?? ?? 50 E8");
        // audio hardware: "mov bl, [menu+8] / cmp bl, -1 / je / mov al, bl / mov ecx, DMAudio / push eax / call / mov [menu+8], al"
        uint32_t pv = img.One("8A 5D 08 80 FB FF 0F 84 ?? ?? ?? ?? 88 D8 B9 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 88 45 08");
        int64_t o;
        if (sp && (o = fieldOff(0, img.U32(sp + 2))) >= 0) r.audio.push_back({ img.U32(sp + 2), 0, (uint32_t)o, setterAt(sp + 35), img.U32(sp + 30), false });
        if (dm && (o = fieldOff(0, img.U32(dm + 4))) >= 0) r.audio.push_back({ img.U32(dm + 4), 0, (uint32_t)o, setterAt(dm + 28), img.U32(dm + 23), false });
        if (pv && g_betterAudio && (o = fieldOff(1, 8)) >= 0) r.audio.push_back({ 8, 1, (uint32_t)o, setterAt(pv + 20), img.U32(pv + 15), true });
    }
    else
    {
        // speakers: "dec [menu+27h] / cmp / jge / mov [menu+27h], 2 / movsx eax, [menu+27h] / mov ecx, DMAudio / push eax / call"
        uint32_t sp = img.One("FE 4D ?? 80 7D ?? 00 7D 04 C6 45 ?? 02 0F BE 45 ?? B9 ?? ?? ?? ?? 50 E8");
        // dynamic acoustic modelling: menu+0x28 (saved next to speakers and audio hardware), toggled like III's
        uint32_t dm = img.One("31 C0 80 7B 28 00 75 01 40 88 43 28 8A 43 28 B9 ?? ?? ?? ?? 50 E8");
        int64_t o;
        if (sp && (o = fieldOff(1, img.B(sp + 2))) >= 0) r.audio.push_back({ img.B(sp + 2), 1, (uint32_t)o, setterAt(sp + 23), img.U32(sp + 18), false });
        if (dm && (o = fieldOff(1, 0x28)) >= 0) r.audio.push_back({ 0x28, 1, (uint32_t)o, setterAt(dm + 21), img.U32(dm + 16), false });
    }
    Log("Restore defaults: %d sound values also go to the audio engine", (int)r.audio.size());
    g_restore = r;
    g_restore.file = g_restore.data.data();
    g_restoreSwitch = sw;
    g_restoreJoin = join;
    g_restoreVc = vc;
    return true;
}

static bool ApplyRestore()
{
    for (auto& p : g_restore.patches) if (!WriteCode(p.at, p.bytes)) return false;
    std::vector<uint8_t> stub{ 0xE8 };
    AddRel(stub, g_restoreSwitch, (uint32_t)(uintptr_t)(g_restoreVc ? &RestorePageStubVc : &RestorePageStubIii));
    std::vector<uint8_t> call; AddRel(call, g_restoreJoin + 2, (uint32_t)(uintptr_t)&RestoreSave);
    if (!WriteCode(g_restoreSwitch, stub) || !WriteCode(g_restoreJoin + 3, call)) return false;
    Log("Restore defaults: %d constants set to ours, %d launcher-set values left alone", g_restore.changed, g_restore.kept);
    return true;
}

static bool Set(Tweak& t, uint32_t a) { t.Address = a; return true; }

// San Andreas: the menu's restore action calls CMenuManager::SetDefaultPreferences(page) (3 sound, 4 and 0x1B display,
// 0x24 controller setup), then applies the display page's anti-aliasing and video mode, resets every key binding on
// the controller page, and saves. Our plugin takes both calls: after Rockstar's values are set, each value the page
// resets gets ours (from our gta_sa.set, laid out as the game's save function writes it: version, 4 x 59 bindings
// of 12 bytes, then the menu values), the sound values also go to the audio engine and brightness to the gamma;
// right before the save the controller page gets our key bindings back. Resolution, radio station and language
// aren't reset by the game and stay as they are; brightness and the frame limiter are ours anyway (launcher-locked).
struct SaVal { uint32_t page; int kind; uint32_t v, off, size; };   // kind 0: absolute (slot in g_sa.abs), 1: menu offset
struct SaRestore
{
    uint32_t def = 0, save = 0, ctlBase = 0, nact = 0, menuOff = 0;
    uint32_t abs[4] = {};                    // mouse sensitivity, invert/steer/fly-with-mouse flags (mouse case)
    uint32_t audioField[4] = {}, audioEcx[4] = {}, audioFn[4] = {};
    uint32_t radarEcx = 0, radarSet = 0, distMirror = 0, gammaEcx = 0, gammaFn = 0; float gammaK = 0;
};
static SaRestore g_sa;
static uint32_t g_saAct;
static volatile int32_t g_saPage = -1;
// offsets after the bindings block, in the order of CMenuManager::SaveSettings
static const SaVal g_saVals[] = {
    { 3, 1, 0x4F, 7, 1 }, { 3, 1, 0x50, 8, 1 }, { 3, 1, 0x4D, 10, 1 }, { 3, 1, 0x51, 11, 1 }, { 3, 1, 0xC5, 17, 1 }, { 3, 1, 0xB0, 45, 1 },
    { 4, 1, 0x3C, 12, 4 }, { 4, 1, 0xC4, 16, 1 }, { 4, 1, 0xC8, 18, 4 }, { 4, 1, 0xCC, 18, 4 }, { 4, 1, 0x40, 27, 4 }, { 4, 1, 0x44, 31, 1 },
    { 4, 1, 0x4B, 32, 1 }, { 4, 1, 0x4C, 33, 1 }, { 4, 1, 0x21, 40, 1 }, { 4, 1, 0x24, 41, 4 }, { 4, 1, 0xE8, 46, 1 }, { 4, 1, 0x4A, 54, 1 },
    { 0x24, 0, 0, 0, 4 }, { 0x24, 0, 1, 4, 1 }, { 0x24, 0, 2, 5, 1 }, { 0x24, 0, 3, 6, 1 }, { 0x24, 1, 0xD0, 38, 1 },
    { 0x24, 1, 0xB1, 48, 1 }, { 0x24, 1, 0xB2, 49, 1 }, { 0x24, 1, 0xB3, 50, 1 }, { 0x24, 1, 0xB4, 51, 1 }, { 0x24, 1, 0xB5, 52, 1 }, { 0x24, 1, 0xB6, 53, 1 },
};

static void __fastcall SaRestoreDefaults(void* menu, void*, int page)
{
    typedef void(__thiscall* DefFn)(void*, int);
    ((DefFn)(uintptr_t)g_sa.def)(menu, page);
    uint32_t m = (uint32_t)(uintptr_t)menu, p = (uint32_t)(page == 0x1B ? 4 : page);
    const unsigned char* f = g_def_gta_sa + g_sa.menuOff;
    int n = 0;
    for (auto& v : g_saVals)
        if (v.page == p) { Poke(v.kind ? m + v.v : g_sa.abs[v.v], f + v.off, v.size); n++; }
    typedef void(__thiscall* IntFn)(void*, int);
    if (p == 3)
        for (int i = 0; i < 4; i++) { uint8_t b = 0; Peek(g_sa.audioField[i], &b, 1); ((IntFn)(uintptr_t)g_sa.audioFn[i])((void*)(uintptr_t)g_sa.audioEcx[i], b); }
    if (p == 4)
    {
        int32_t radar, bright; float dist;
        memcpy(&radar, f + 22, 4); memcpy(&bright, f + 12, 4); memcpy(&dist, f + 27, 4);
        ((IntFn)(uintptr_t)g_sa.radarSet)((void*)(uintptr_t)g_sa.radarEcx, radar);
        Poke(g_sa.distMirror, &dist, 4);
        typedef void(__thiscall* GammaFn)(void*, float, int);
        ((GammaFn)(uintptr_t)g_sa.gammaFn)((void*)(uintptr_t)g_sa.gammaEcx, bright * g_sa.gammaK, 0);
    }
    g_saPage = page;
    Log("Restore defaults: menu page 0x%X set to ours (%d values)", page, n);
}

static void __fastcall SaRestoreSave(void* menu, void*)
{
    if (g_saPage == 0x24)   // the game has just reset every binding: ours back, {key, order} per type and action
        for (uint32_t t = 0; t < 4; t++)
            for (uint32_t a = 0; a < g_sa.nact; a++)
                Poke(g_sa.ctlBase + (a * 4 + t) * 8, g_def_gta_sa + 4 + (t * g_sa.nact + a) * 12 + 4, 8);
    g_saPage = -1;
    ((SaveFn)(uintptr_t)g_sa.save)(menu);
}

static uint32_t CallTo(const Image& img, uint32_t at) { return at + 5 + img.U32(at + 1); }

static bool LocateRestoreSa(const Image& img)
{
    SaRestore r;
    uint32_t act = img.One("8A 90 ?? ?? ?? ?? 8B CE 52 E8 ?? ?? ?? ?? 0F BE 86 ?? ?? 00 00 69 C0 E2 00 00 00 8A 80 ?? ?? ?? ?? 3C 1B 74 ?? 3C 24 75 ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? EB ?? 8B 8E C8 00 00 00 51 E8 ?? ?? ?? ?? 8B 96 D4 00 00 00 52 E8 ?? ?? ?? ?? 83 C4 08 8B CE E8");
    uint32_t def = img.One("0F BE 44 24 04 83 C0 FD 83 F8 21 56 8B F1 0F 87");
    uint32_t aud = img.One("B0 40 88 46 4F 88 46 50 BB 01 00 00 00 33 C0 33 C9 88 5E 4E 88 5E 51 88 5E 4D 88 86 C5 00 00 00 88 86 B0 00 00 00 8A 0D ?? ?? ?? ?? 51 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 33 D2 8A 15 ?? ?? ?? ?? B9 ?? ?? ?? ?? 52 E8 ?? ?? ?? ?? 33 C0 A0 ?? ?? ?? ?? B9 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 5B 33 C9 8A 0D ?? ?? ?? ?? 5E 89 4C 24 04 B9 ?? ?? ?? ?? E9");
    uint32_t disp = img.One("6A 02 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? BB 01 00 00 00 53 68 00 00 00 3F B9 ?? ?? ?? ?? C7 46 3C 00 01 00 00 E8 ?? ?? ?? ?? C7 46 40 9A 99 99 3F C7 05 ?? ?? ?? ?? 9A 99 99 3F 8B 96 D4 00 00 00 33 C0 88 5E 4C 88 5E 21 88 9E E8 00 00 00 88 9E C4 00 00 00 89 9E C8 00 00 00 89 9E CC 00 00 00 88 46 4B 88 46 4A 89 46 24 89 96 D8 00 00 00 B9 01 01 01 01 89 4E 45 88 4E 49 5B 88 46 44 5E C2 04 00");
    uint32_t mouse = img.One("33 C0 88 86 D0 00 00 00 A2 ?? ?? ?? ?? A2 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 0A D7 23 3B BB 01 00 00 00 88 1D ?? ?? ?? ?? 88 1D ?? ?? ?? ?? 88 86 B1 00 00 00 88 86 B2 00 00 00 88 86 B3 00 00 00 88 86 B4 00 00 00 88 86 B5 00 00 00 88 86 B6 00 00 00 5B 5E C2 04 00");
    uint32_t gamma = img.One("6A 00 51 B9 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? 89 46 3C D9 1C 24 E8");
    uint32_t ctl = img.One("8D 14 8F 6A 08 8D 04 D5 ?? ?? ?? ?? 50 56 E8 ?? ?? ?? ?? 8B 44 24 24 83 C4 18 40 83 F8");
    uint32_t save = img.One("83 EC 0C 56 57 8B F9 E8 ?? ?? ?? ?? 68 ?? ?? ?? ?? 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B F0 83 C4 08 85 F6 C6 44 24 09 54");
    if (!act || !def || !aud || !disp || !mouse || !gamma || !ctl || !save) return false;
    if (CallTo(img, act + 9) != def || CallTo(img, act + 82) != save) return false;
    r.def = def; r.save = save;
    r.ctlBase = img.U32(ctl + 8); r.nact = img.B(ctl + 29);
    // our file: version, the bindings, then the menu values with SaveSettings' markers where they belong
    r.menuOff = 4 + 4 * r.nact * 12;
    const unsigned char* f = g_def_gta_sa;
    if (r.nact < 40 || r.nact > 80 || sizeof(g_def_gta_sa) != r.menuOff + 64 || f[r.menuOff + 26] != 'T' || f[r.menuOff + 47] != 0x1D || f[r.menuOff + 63] != '_')
    { Log("Restore defaults: the game's settings layout doesn't match our file"); return false; }
    r.abs[0] = img.U32(mouse + 20); r.abs[1] = img.U32(mouse + 9); r.abs[2] = img.U32(mouse + 14); r.abs[3] = img.U32(mouse + 41);
    const uint32_t af[4] = { 40, 59, 77, 97 }, ae[4] = { 46, 64, 82, 107 }, ac[4] = { 50, 69, 87, 111 };
    for (int i = 0; i < 4; i++) { r.audioField[i] = img.U32(aud + af[i]); r.audioEcx[i] = img.U32(aud + ae[i]); r.audioFn[i] = CallTo(img, aud + ac[i]); }
    r.radarEcx = img.U32(disp + 3); r.radarSet = CallTo(img, disp + 7); r.distMirror = img.U32(disp + 49);
    r.gammaEcx = img.U32(gamma + 4); r.gammaFn = CallTo(img, gamma + 20); r.gammaK = img.F32(img.U32(gamma + 10));
    if (CallTo(img, disp + 35) != r.gammaFn || r.gammaEcx != img.U32(disp + 24) || !(r.gammaK > 0.0001f && r.gammaK < 0.01f)) return false;
    g_sa = r;
    g_saAct = act;
    return true;
}

static bool ApplyRestoreSa()
{
    std::vector<uint8_t> a{ 0xE8 }; AddRel(a, g_saAct + 9, (uint32_t)(uintptr_t)&SaRestoreDefaults);
    std::vector<uint8_t> b{ 0xE8 }; AddRel(b, g_saAct + 82, (uint32_t)(uintptr_t)&SaRestoreSave);
    if (!WriteCode(g_saAct + 9, a) || !WriteCode(g_saAct + 82, b)) return false;
    Log("Restore defaults: %d constants set to ours, 0 launcher-set values left alone", (int)(sizeof g_saVals / sizeof g_saVals[0]) + (int)g_sa.nact * 4);
    return true;
}


// ------------------------------------------------------------------
// III: locked menu rows, greyed out (Frame Sync, Frame Limiter, Trails, Resolution)
// ------------------------------------------------------------------
// The launcher sets these at every launch (frame sync off, frame limiter on, trails on, desktop resolution),
// so the menu shouldn't change them. The menu's input code looks up the action of the row under the cursor in the menu
// table (aScreens: per page 0x184 bytes, rows of 20 from +0x1C, the action first) right before each switch on it; those
// loads go through our LockMask, which turns a locked row's action into 0 (nothing), so Enter, left/right, the mouse
// wheel and the slider clicks do nothing there. The drawing code's loads are left alone, so the rows show as usual,
// but in grey: Draw sets each row's final colour (highlighted or normal) once per row right before printing it; that
// call goes through ours, which swaps the colour for grey on a locked row.

static uint32_t g_lockTable;   // first row's action of the first page (aScreens + 0x1C)
static bool LockedIii(uint32_t action) { return action == 6 || action == 7 || action == 8 || action == 0x5E; }   // Brightness (0x0B) stays free (owner)
static bool g_lockVc;
static bool LockedVc(uint32_t action) { return action == 0x08 || action == 0x09 || action == 0x2B; }   // Frame Limiter, Trails (Sharptrails' row), Resolution
static uint32_t __cdecl LockMask(uint32_t action) { return (g_lockVc ? LockedVc(action & 0xFFFF) : LockedIii(action)) ? 0 : action; }
static void __cdecl GreyRow(uint8_t* rgba, uint32_t rowOff, uint32_t page)
{
    uint32_t action = 0;
    if (!Peek(g_lockTable + page * 0x184 + rowOff, &action, 4) || !LockedIii(action)) return;
    rgba[0] = rgba[1] = rgba[2] = 120;   // the alpha (menu fade) stays
}

// New memory with code that depends on its own address
static uint32_t MakeCave(const std::function<std::vector<uint8_t>(uint32_t)>& code)
{
    void* mem = VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem) return 0;
    uint32_t at = (uint32_t)(uintptr_t)mem;
    return PlaceCave(code(at), at);
}

// "mov reg, [table...]" (len bytes, >= 5, no relative operand) -> the same load, then reg = LockMask(reg); all else kept
static bool MaskLoad(uint32_t at, size_t len, int reg)
{
    std::vector<uint8_t> orig((const uint8_t*)(uintptr_t)at, (const uint8_t*)(uintptr_t)at + len);
    uint8_t slot = (uint8_t)((7 - reg) * 4);   // the register's place in pushad's frame
    uint32_t cave = MakeCave([&](uint32_t c0) {
        std::vector<uint8_t> c = orig;
        c.push_back(0x9C); c.push_back(0x60);                                    // pushfd / pushad
        c.push_back(0xFF); c.push_back(0x74); c.push_back(0x24); c.push_back(slot); // push [esp+slot]
        c.push_back(0xE8); AddRel(c, Here(c, c0), (uint32_t)(uintptr_t)&LockMask);
        c.push_back(0x83); c.push_back(0xC4); c.push_back(0x04);                 // add esp, 4
        c.push_back(0x89); c.push_back(0x44); c.push_back(0x24); c.push_back(slot); // mov [esp+slot], eax
        c.push_back(0x61); c.push_back(0x9D);                                    // popad / popfd
        c.push_back(0xE9); AddRel(c, Here(c, c0), at + (uint32_t)len);
        return c;
    });
    if (!cave) return false;
    std::vector<uint8_t> w{ 0xE9 }; AddRel(w, at, cave);
    while (w.size() < len) w.push_back(0x90);
    return WriteCode(at, w);
}

struct LockSite { uint32_t at; uint8_t len; int reg; };
static std::vector<LockSite> g_lockSites;
static uint32_t g_greyAt;

static bool LocateLockIii(const Image& img)
{
    struct P { const char* pat; int off[2]; };
    const P pats[] = {
        { "8B 8D 48 05 00 00 8B 85 4C 05 00 00 6B C9 61 8D 04 80 01 C1 8B 04 8D ?? ?? ?? ?? 8B 34 8D ?? ?? ?? ?? 83 E8 0B 83 F8 01", { 20, 27 } },
        { "8B 8B 48 05 00 00 8B 83 4C 05 00 00 6B C9 61 8D 04 80 01 C1 8B 04 8D ?? ?? ?? ?? 8B 14 8D ?? ?? ?? ?? 83 E8 03 83 F8 63", { 20, 27 } },
        { "01 C1 8B 04 8D ?? ?? ?? ?? 8B 14 8D ?? ?? ?? ?? 83 E8 0B 74 ?? 83 E8 01 74", { 2, 9 } },
        { "01 C6 8B 04 B5 ?? ?? ?? ?? 8B 14 B5 ?? ?? ?? ?? 83 E8 10 74 ?? 83 E8 4E", { 2, 9 } },
    };
    std::vector<LockSite> sites;
    uint32_t table = 0;
    for (auto& p : pats)
    {
        uint32_t m = img.One(p.pat);
        if (!m) return false;
        for (int o : p.off)
        {
            uint32_t a = m + o;
            if (img.B(a) != 0x8B) return false;
            uint8_t modrm = img.B(a + 1);
            if ((modrm & 0xC7) != 0x04) return false;          // [index*4 + disp32]
            uint32_t t = img.U32(a + 3);
            if (table && t != table) return false;
            table = t;
            sites.push_back({ a, 7, (modrm >> 3) & 7 });
        }
    }
    // the Enter switch: "lea ebx, [eax+edx] / mov ebx, [ebx+table] / lea esi, [ebx-2] / mov ecx, ebx / cmp esi, 63h"
    uint32_t e = img.One("8D 1C 10 8B 9B ?? ?? ?? ?? 8D 73 FE 89 D9 83 FE 63");
    if (!e || img.U32(e + 5) != table) return false;
    sites.push_back({ e + 3, 6, 3 });
    // Draw: "lea eax, [esp+37Ch] / push eax / call CFont::SetColor / pop ecx / inc [pass] / cmp [pass], 1 / jle"; the row's
    // table offset was put at [esp+10h] for the printing ("mov eax, [esp+38h] / mov [esp+10h], eax / mov [pass], 0")
    uint32_t g = img.One("8D 84 24 7C 03 00 00 50 E8 ?? ?? ?? ?? 59 FE 44 24 08 80 7C 24 08 01 0F 8E");
    if (!g || !img.One("8B 44 24 38 89 44 24 10 C6 44 24 08 00 80 3D") || !img.Has(table, 4)) return false;
    g_lockSites = sites;
    g_lockTable = table;
    g_greyAt = g + 7;
    return true;
}

static bool ApplyLockIii()
{
    // grey: "push eax / call SetColor" -> call ours (colour, row offset, page), then on to SetColor as the game did
    uint32_t setColor = g_greyAt + 6 + *(const uint32_t*)(uintptr_t)(g_greyAt + 2);
    uint32_t cave = MakeCave([&](uint32_t c0) {
        std::vector<uint8_t> c;
        c.push_back(0x50);                                                       // push eax (keep the colour)
        c.push_back(0xFF); c.push_back(0xB5); Add32(c, 0x548);                   // push [ebp+548h] (page)
        c.push_back(0xFF); c.push_back(0x74); c.push_back(0x24); c.push_back(0x1C); // push [esp+1Ch]: the game's [esp+10h] (ret + 2 pushes)
        c.push_back(0x50);                                                       // push eax
        c.push_back(0xE8); AddRel(c, Here(c, c0), (uint32_t)(uintptr_t)&GreyRow);
        c.push_back(0x83); c.push_back(0xC4); c.push_back(0x0C);                 // add esp, 12
        c.push_back(0x58);                                                       // pop eax
        c.push_back(0x59); c.push_back(0x50); c.push_back(0x51);                 // pop ecx (return) / push eax / push ecx
        c.push_back(0xE9); AddRel(c, Here(c, c0), setColor);                     // jmp SetColor
        return c;
    });
    if (!cave) return false;
    for (auto& s : g_lockSites) if (!MaskLoad(s.at, s.len, s.reg)) return false;
    std::vector<uint8_t> w{ 0xE8 }; AddRel(w, g_greyAt, cave); w.push_back(0x90);
    if (!WriteCode(g_greyAt, w)) return false;
    Log("Locked rows: %d menu input places masked, rows drawn grey", (int)g_lockSites.size());
    return true;
}

// Vice City: the same for Frame Limiter, Trails and Resolution (Brightness stays free). aScreens rows are 18 bytes with
// a 16-bit action, 0xE2 bytes per page (page at menu+0xF8, row under the cursor at menu+0x30). With Sharptrails the
// display page is its own rows (it adds Trails, action 9, after Frame Limiter), in the same table. Masked: the Enter
// switch, the left/right switch and the on/off switch. Grey: VC sets no per-row colour before printing, so the two
// CFont::PrintString calls of a row (its name, its value) go through ours: on a locked row the font colour is grey
// for the print and put back after it. The row being drawn comes from Draw's own action load ("movsx eax, word
// [esi+table]", esi = page * 0xE2 + row), noted by a small cave there.
// The Resolution row's value is drawn from the mode in use (m_nPrefsVideoMode, +0x5C) instead of the one being
// picked (+0x60): whatever steps the picked one for a moment (the mouse wheel did, v0.16.77), the row can't flicker.
static uint32_t g_vcTable, g_vcColour, g_vcSetColor, g_vcPrint, g_vcPrintAt[2], g_vcRowLoad, g_vcResText;
extern "C" { volatile uint32_t g_vcRowPos; }
static volatile LONG g_vcGreyLogged;
static void __cdecl PrintRowVc(float x, float y, const wchar_t* s)
{
    typedef void(__cdecl* PrintFn)(float, float, const wchar_t*);
    typedef void(__cdecl* ColourFn)(const uint8_t*);
    uint16_t action = 0;
    if (!Peek(g_vcTable + g_vcRowPos, &action, 2) || !LockedVc(action)) { ((PrintFn)(uintptr_t)g_vcPrint)(x, y, s); return; }
    if (!InterlockedExchange(&g_vcGreyLogged, 1)) Log("Locked rows: drawing a locked row grey (action 0x%X)", action);
    uint8_t old[4], grey[4];
    memcpy(old, (const void*)(uintptr_t)g_vcColour, 4);
    grey[0] = grey[1] = grey[2] = 120; grey[3] = old[3];
    ((ColourFn)(uintptr_t)g_vcSetColor)(grey);
    ((PrintFn)(uintptr_t)g_vcPrint)(x, y, s);
    ((ColourFn)(uintptr_t)g_vcSetColor)(old);
}

static bool LocateLockVc(const Image& img)
{
    uint32_t rowUse = img.One("8D 84 24 30 01 00 00 50 E8 ?? ?? ?? ?? 59 8B B5 F8 00 00 00 6B F6 71 6B F6 02 03 74 24 10 0F BF 86 ?? ?? ?? ?? 83 E8 07");
    uint32_t label = img.One("FF 74 24 14 50 D9 14 24 50 D9 C1 D9 1C 24 DE D9 E8 ?? ?? ?? ?? 83 C4 0C 85 DB 0F 84");
    uint32_t value = img.One("53 50 D9 14 24 50 D9 C1 D9 1C 24 DE D9 E8 ?? ?? ?? ?? 83 C4 0C B9");
    uint32_t enter = img.One("8D 3C 08 0F BF 9F ?? ?? ?? ?? 83 EB 02 83 FB 02 0F 86");
    uint32_t lr = img.One("01 F7 0F BF 04 7D ?? ?? ?? ?? 83 E8 0F 74 ?? 83 E8 11 74 ?? 83 E8 0B 0F 84");
    uint32_t onoff = img.One("01 CA 0F BF 04 55 ?? ?? ?? ?? 83 E8 05 0F 84");
    if (!rowUse || !label || !value || !enter || !lr || !onoff) return false;
    uint32_t table = img.U32(rowUse + 33);
    if (img.U32(enter + 6) != table || img.U32(lr + 6) != table || img.U32(onoff + 6) != table || !img.Has(table, 4)) return false;
    uint32_t setColor = rowUse + 13 + img.U32(rowUse + 9);
    // CFont::SetColor: "push ebx / sub esp,10h / mov ebx,[esp+18h] / mov dl,[ebx] / mov [colour],dl / mov al,[ebx+1] / mov [colour+1],al"
    if (img.B(setColor) != 0x53 || img.B(setColor + 8) != 0x8A || img.B(setColor + 10) != 0x88 || img.B(setColor + 11) != 0x15) return false;
    uint32_t colour = img.U32(setColor + 12);
    if (img.B(setColor + 19) != 0xA2 || img.U32(setColor + 20) != colour + 1) return false;
    uint32_t res = img.One("E8 ?? ?? ?? ?? 8B 7D 60 8D 94 24 90 00 00 00 52 FF 34 B8 E8");
    if (!res) return false;
    uint32_t p1 = label + 16, p2 = value + 13;
    uint32_t print = p1 + 5 + img.U32(p1 + 1);
    if (p2 + 5 + img.U32(p2 + 1) != print) return false;
    g_lockSites = { { enter + 3, 7, 3 }, { lr + 2, 8, 0 }, { onoff + 2, 8, 0 } };
    g_vcTable = table; g_vcColour = colour; g_vcSetColor = setColor; g_vcPrint = print;
    g_vcPrintAt[0] = p1; g_vcPrintAt[1] = p2;
    g_vcRowLoad = rowUse + 30;   // "movsx eax, word [esi+table]" (7 bytes)
    g_vcResText = res + 7;       // the 60h of "mov edi, [ebp+60h]"
    g_lockVc = true;
    return true;
}

static bool ApplyLockVc()
{
    std::vector<uint8_t> orig((const uint8_t*)(uintptr_t)g_vcRowLoad, (const uint8_t*)(uintptr_t)g_vcRowLoad + 7);
    uint32_t cave = MakeCave([&](uint32_t c0) {
        std::vector<uint8_t> c = orig;                                           // the game's load
        c.push_back(0x89); c.push_back(0x35); Add32(c, (uint32_t)(uintptr_t)&g_vcRowPos);   // mov [g_vcRowPos], esi
        c.push_back(0xE9); AddRel(c, Here(c, c0), g_vcRowLoad + 7);
        return c;
    });
    if (!cave) return false;
    for (auto& s : g_lockSites) if (!MaskLoad(s.at, s.len, s.reg)) return false;
    std::vector<uint8_t> j{ 0xE9 }; AddRel(j, g_vcRowLoad, cave); j.push_back(0x90); j.push_back(0x90);
    if (!WriteCode(g_vcRowLoad, j)) return false;
    for (uint32_t at : g_vcPrintAt) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, at, (uint32_t)(uintptr_t)&PrintRowVc); if (!WriteCode(at, w)) return false; }
    if (!WriteCode(g_vcResText, { 0x5C })) return false;
    Log("Locked rows: %d menu input places masked, rows drawn grey", (int)g_lockSites.size());
    return true;
}

// DrawStandardMenus: the Frame Limiter row's case, followed by Mip Mapping's (with the greyed-out colour)
static const char* SaLimiterRow = "8A 45 4C E9 ?? ?? ?? ?? 8A 85 C4 00 00 00 84 C0 B9 ?? ?? ?? ?? 74 07 68 ?? ?? ?? ?? EB 05 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8B F0 8A 85 E9 00 00 00 84 C0 0F 85 ?? ?? ?? ?? 68 FF 00 00 00 6A 2F 6A 1E 6A 0E";

// The main loop's "if (m_PrefsFrameLimiter)" in III and Vice City
static const char* ClassicLimiterCheck = "80 3D ?? ?? ?? ?? 00 ?? ?? DB 05 ?? ?? ?? ?? D8 3D";

static std::vector<uint32_t> Distinct32(const Image& img, const std::vector<uint32_t>& hits, uint32_t at)
{
    std::vector<uint32_t> v;
    for (uint32_t h : hits) { uint32_t x = img.U32(h + at); if (std::find(v.begin(), v.end(), x) == v.end()) v.push_back(x); }
    return v;
}

// San Andreas' m_bPrefsFrameLimiter, from two places that must agree when both are there:
// - the main loop's "cmp [m_bPrefsFrameLimiter], bl / jnz / cmp [CReplay::Mode], 1 / jz / mov ecx, AudioEngine"
//   (the Widescreen Fix NOPs that jnz, so the jump is a wildcard);
// - FrontEndMenuManager (the Widescreen Fix's own way to find it) + 0x4C.
static uint32_t SaFrameLimiterFlag(const Image& img)
{
    uint32_t loop = 0, menu = 0;
    uint32_t f = img.One("38 1D ?? ?? ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 01 74 ?? B9");
    if (f) loop = img.U32(f + 2);
    auto managers = Distinct32(img, img.Find("B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 6A 01 E8 ?? ?? ?? ?? 83 C4 04 E8 ?? ?? ?? ?? C6 46 ?? ?? A1 ?? ?? ?? ?? 83 C5 14 47 83 C3 2C"), 1);
    if (managers.size() == 1) menu = managers[0] + 0x4C;
    if (loop && menu && loop != menu) { Log("Frame limiter: the main loop and the menu give different addresses"); return 0; }
    uint32_t flag = loop ? loop : menu;
    return flag && img.Has(flag, 1) ? flag : 0;
}

static void BuildTweaks(const std::string& key, int cityLife)
{
    auto& list = g_tweaks;
    list.reserve(16);   // Locate lambdas refer to their own entry by index: no reallocation
    auto idx = [&]() { return list.size() - 1; };

    if (key == "gtasa")
    {
        // CPostEffects::m_SpeedFX (read after the radial blur call) = true, next to m_SpeedFXAlpha = 36
        list.push_back(Tweak()); list.back().Name = "Speed blur off"; list.back().Write = { 0 };
        { size_t i = idx(); list.back().Locate = [i](const Image& img) {
            uint32_t m = img.One("68 00 00 80 3F E8 ?? ?? ?? ?? 83 C4 04 A0 ?? ?? ?? ?? 84 C0 0F 84");
            if (!m) return false;
            uint32_t a = img.U32(m + 14);
            return img.Has(a, 8) && img.B(a) == 1 && img.U32(a + 4) == 36 && Set(g_tweaks[i], a);
        }; }
        if (cityLife > 0)
        {
            float mult = cityLife == 1 ? 1.5f : 2.0f;
            const char* label = cityLife == 1 ? "x1.5" : "x2";
            // CPopulation::PedDensityMultiplier and CCarCtrl::CarDensityMultiplier, both reset to 1.0 together
            const char* reset = "3A C3 C7 05 ?? ?? ?? ?? 00 00 80 3F C7 05 ?? ?? ?? ?? 00 00 80 3F 74";
            const uint32_t offs[2] = { 4, 14 };
            const char* names[2] = { "Pedestrians ", "Traffic " };
            for (int n = 0; n < 2; n++)
            {
                list.push_back(Tweak()); Tweak& t = list.back();
                t.Name = std::string(names[n]) + label; t.Density = mult;
                t.Write.resize(4); memcpy(t.Write.data(), &mult, 4);
                size_t i = idx(); uint32_t at = offs[n];
                t.Locate = [i, at, reset](const Image& img) {
                    uint32_t m = img.One(reset);
                    if (!m) return false;
                    uint32_t a = img.U32(m + at);
                    return img.Has(a, 4) && img.F32(a) == 1.0f && Set(g_tweaks[i], a);
                };
            }
        }
    }
    else if (cityLife > 0)
    {
        // III/VC: CCarCtrl::CarDensityMultiplier, found by Project2DFX's own pattern ("fmul [CarDensityMultiplier] /
        // fmul [...] / fild [...]"); the first match whose value is still 1.0. Kept while the game runs, like SA's.
        float mult = cityLife == 1 ? 1.5f : 2.0f;
        list.push_back(Tweak()); Tweak& t = list.back();
        t.Name = std::string("Traffic ") + (cityLife == 1 ? "x1.5" : "x2"); t.Density = mult;
        t.Write.resize(4); memcpy(t.Write.data(), &mult, 4);
        std::string pat = key == "gta3" ? "D8 0D ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DB 05 ?? ?? ?? ?? DE D9" : "D8 0D ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DB 05";
        size_t i = idx();
        t.Locate = [i, pat](const Image& img) {
            for (uint32_t m : img.Find(pat.c_str()))
            {
                uint32_t a = img.U32(m + 2);
                if (img.Has(a, 4) && img.F32(a) == 1.0f) return Set(g_tweaks[i], a);
            }
            return false;
        };
    }

    // The in-game Frame Limiter stays on. All three Widescreen Fixes (FusionFix code) take it over while the game starts:
    // its value becomes a step of their own limiter (0 off, 1 = 30 FPS, ...), the option handler is NOPed with a jump to
    // their step code over the first five bytes, and the main loop's own check is skipped. So the flag is found early
    // (data only) and held at 1; the lock only ever matches the hooked handler and takes that jump out. The unhooked code
    // is never changed: the fix looks for it at start.
    list.push_back(Tweak()); list.back().Name = "Frame limiter kept on"; list.back().Write = { 1 };
    size_t keep = idx();
    list.push_back(Tweak()); list.back().Name = "Frame limiter locked"; list.back().Late = true;
    size_t lock = idx();
    if (key == "gtasa")
    {
        list[keep].Locate = [keep](const Image& img) {
            uint32_t f = SaFrameLimiterFlag(img);
            if (!f) return false;
            g_tweaks[keep].Hold = f;
            return Set(g_tweaks[keep], f);
        };
        // "mov al,[esi+4Ch] / test / setz / mov ecx,esi / mov [esi+4Ch],al" hooked: the jump becomes "mov ecx, esi"
        list[lock].Write = Hex("8BCE909090");
        list[lock].Locate = [lock](const Image& img) {
            uint32_t m = img.One("E9 ?? ?? ?? ?? 90 90 90 90 90 90 90 90 E8 ?? ?? ?? ?? 5F 5E 8A C3");
            return m && Set(g_tweaks[lock], m);
        };
    }
    else
    {
        list[keep].Locate = [keep](const Image& img) {
            uint32_t f = img.One(ClassicLimiterCheck);
            if (!f) return false;
            uint32_t a = img.U32(f + 2);
            if (!img.Has(a, 1)) return false;
            g_tweaks[keep].Hold = a;
            return Set(g_tweaks[keep], a);
        };
        list[lock].Write = Hex("9090909090");
        bool vc = key == "gtavc";
        list[lock].Locate = [lock, vc](const Image& img) {
            // VC: "xor eax,eax / cmp byte [ebx+25h],0 / jnz / inc eax / mov [ebx+25h],al" (12 bytes) hooked
            // III: its "mov [m_PrefsFrameLimiter], al" hooked (the fix's step code there changes nothing, but the store is gone too)
            uint32_t m = vc
                ? img.One("E9 ?? ?? ?? ?? 90 90 90 90 90 90 90 EB ?? 31 C0 80 3D")
                : img.One("E9 ?? ?? ?? ?? 6A 00 68 98 00 00 00 E8 ?? ?? ?? ?? 89 D9 E8 ?? ?? ?? ?? E9 78 02 00 00");
            return m && Set(g_tweaks[lock], m);
        };
    }

    if (key == "gtasa")
    {
        // DrawStandardMenus, Frame Limiter row: "ON" in the game's own greyed-out colour (as Mip Mapping does in-game);
        // the Widescreen Fix then shows its "30 FPS" in place of "ON"
        struct Row { uint32_t text = 0, on = 0, get = 0, greyed = 0, row = 0; };
        auto row = std::make_shared<Row>();
        list.push_back(Tweak()); list.back().Name = "Frame limiter greyed out"; list.back().Late = true;
        size_t grey = idx();
        list[grey].Locate = [grey, row](const Image& img) {
            uint32_t m = img.One(SaLimiterRow);
            if (!m) return false;
            row->text = img.U32(m + 0x11);                       // TheText
            row->on = img.U32(m + 0x18);                         // "FEM_ON"
            row->get = m + 0x23 + 5 + img.U32(m + 0x24);         // CText::Get
            row->greyed = m + 0x38;                              // sets the greyed-out colour
            row->row = m;
            return img.Has(row->get, 1) && Set(g_tweaks[grey], m);
        };
        list[grey].Cave = [row](uint32_t at) {
            std::vector<uint8_t> c;
            c.push_back(0xB9); Add32(c, row->text);                          // mov ecx, TheText
            c.push_back(0x68); Add32(c, row->on);                            // push "FEM_ON"
            c.push_back(0xE8); AddRel(c, Here(c, at), row->get);             // call CText::Get
            c.push_back(0x8B); c.push_back(0xF0);                            // mov esi, eax
            c.push_back(0xE9); AddRel(c, Here(c, at), row->greyed);          // jmp to the greyed colour
            return c;
        };
        list[grey].WriteFor = [grey](uint32_t at) {
            std::vector<uint8_t> w{ 0xE9 }; AddRel(w, g_tweaks[grey].Address, at);
            w.push_back(0x90); w.push_back(0x90); w.push_back(0x90);
            return w;
        };

        // The Resolution row drawn in the greyed-out colour. DrawStandardMenus switches on (action - 24) through a jump
        // table: the table is the one whose Frame Limiter entry (action 24) is that row's code found above; the Resolution
        // entry (action 56) is pointed at a few bytes that set the grey colour (copied from Mip Mapping's, calls
        // relocated) and then go on to the row's own code. Anything unexpected: not changed.
        struct Res { uint32_t original = 0, ctor = 0, setColor = 0; std::vector<uint8_t> lea; };
        auto res = std::make_shared<Res>();
        list.push_back(Tweak()); list.back().Name = "Resolution greyed out"; list.back().Late = true;
        size_t rg = idx();
        list[rg].Locate = [rg, row, res](const Image& img) {
            uint32_t r = row->row ? row->row : img.One(SaLimiterRow);
            if (!r) return false;
            // after Mip Mapping's row: push 255,47,30,14 / lea ecx,[esp+x] / call CRGBA / push eax / call SetColor / add esp,4
            uint32_t p = r + 0x38 + 11;
            if (!img.Has(p, 32)) return false;
            int leaLen;
            if (img.B(p) == 0x8D && img.B(p + 1) == 0x4C && img.B(p + 2) == 0x24) leaLen = 4;
            else if (img.B(p) == 0x8D && img.B(p + 1) == 0x8C && img.B(p + 2) == 0x24) leaLen = 7;
            else return false;
            res->lea = img.At(p, leaLen);
            p += leaLen;
            if (img.B(p) != 0xE8) return false;
            res->ctor = p + 5 + img.U32(p + 1); p += 5;
            if (img.B(p) != 0x50 || img.B(p + 1) != 0xE8) return false;
            res->setColor = p + 6 + img.U32(p + 2); p += 6;
            if (img.B(p) != 0x83 || img.B(p + 1) != 0xC4 || img.B(p + 2) != 0x04) return false;
            if (!img.Has(res->ctor, 1) || !img.Has(res->setColor, 1)) return false;

            // the switch: "... ja default / [movzx eax, byte [eax+index]] / jmp [table+eax*4]"
            uint32_t entry = 0;
            for (uint32_t d : img.Find("0F 87 ?? ?? ?? ?? FF 24 85"))
            {
                uint32_t table = img.U32(d + 9);
                if (img.Has(table, 0x2A * 4) && img.U32(table) == r) { if (entry) return false; entry = table + 0x20 * 4; }
            }
            for (uint32_t d : img.Find("0F 87 ?? ?? ?? ?? 0F B6 80 ?? ?? ?? ?? FF 24 85"))
            {
                uint32_t index = img.U32(d + 9), table = img.U32(d + 16);
                if (!img.Has(index, 0x2A) || !img.Has(table, 4)) continue;
                auto ix = img.At(index, 0x2A);
                uint8_t mx = *std::max_element(ix.begin(), ix.end());
                if (!img.Has(table + mx * 4u, 4) || img.U32(table + ix[0] * 4u) != r) continue;
                if (std::count(ix.begin(), ix.end(), ix[0x20]) != 1) return false;   // shared with other rows: leave it
                if (entry) return false;
                entry = table + ix[0x20] * 4u;
            }
            if (!entry) return false;
            res->original = img.U32(entry);
            if (!img.Has(res->original, 1)) return false;
            return Set(g_tweaks[rg], entry);
        };
        list[rg].Cave = [res](uint32_t at) {
            std::vector<uint8_t> c = Hex("68FF0000006A2F6A1E6A0E");
            c.insert(c.end(), res->lea.begin(), res->lea.end());
            c.push_back(0xE8); AddRel(c, Here(c, at), res->ctor);
            c.push_back(0x50);
            c.push_back(0xE8); AddRel(c, Here(c, at), res->setColor);
            c.push_back(0x83); c.push_back(0xC4); c.push_back(0x04);
            c.push_back(0xE9); AddRel(c, Here(c, at), res->original);
            return c;
        };
        list[rg].WriteFor = [](uint32_t at) { std::vector<uint8_t> w; Add32(w, at); return w; };
    }

    if (key != "gtasa")
    {
        g_radioWanted = true;
        list.push_back(Tweak()); list.back().Name = "Radio: wheel down = next, up = previous"; list.back().Late = true;
        size_t rd = idx();
        bool vc = key == "gtavc";
        list[rd].Locate = [rd, vc](const Image& img) {
            Radio r; r.vc = vc;
            uint32_t call = img.One(vc ? "6A 00 E8 ?? ?? ?? ?? 59 89 C1 E8 ?? ?? ?? ?? 84 C0 0F 84 ?? ?? ?? ?? 85 F6 0F 84"
                                       : "6A 00 E8 ?? ?? ?? ?? 59 89 C1 E8 ?? ?? ?? ?? 84 C0 74 ?? 80 3D ?? ?? ?? ?? 01 74 ?? E8");
            if (!call) return false;
            r.padCheck = call + 15 + img.U32(call + 11);
            // the pad check starts with "push ebx / mov ebx, ecx / cmp [ebx+DisablePlayerControls], 0" (III byte, VC word)
            if (img.B(r.padCheck) != 0x53 || img.B(r.padCheck + 1) != 0x89 || img.B(r.padCheck + 2) != 0xCB) return false;
            if (img.B(r.padCheck + 3) == 0x80 && img.B(r.padCheck + 4) == 0xBB) r.disabledOff = img.U32(r.padCheck + 5);
            else if (img.B(r.padCheck + 3) == 0x66 && img.B(r.padCheck + 4) == 0x83 && img.B(r.padCheck + 5) == 0xBB) { r.disabledOff = img.U32(r.padCheck + 6); r.disabledWord = true; }
            else return false;
            uint32_t inc;
            if (vc)
            {
                inc = img.One("FF 05 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 14 00 00 00 C6 05");
                uint32_t mp3 = img.One("B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 75 0C 83 FB 09 75 07 FF 05");
                uint32_t st = img.One("0F B6 86 ?? ?? 00 00 03 05");
                if (!inc || !mp3 || !st) return false;
                r.counter = img.U32(inc + 2);
                r.mp3This = img.U32(mp3 + 1);
                r.mp3Fn = mp3 + 10 + img.U32(mp3 + 6);
                r.stationOff = img.U32(st + 3);
                if (img.U32(mp3 + 21) != r.counter || img.U32(st + 9) != r.counter || !img.Has(r.mp3Fn, 1)) return false;
            }
            else
            {
                uint32_t m = img.One("C7 05 ?? ?? ?? ?? 1E 00 00 00 FF 05 ?? ?? ?? ?? E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 74 ?? 83 3D");
                if (!m) return false;
                inc = m + 10;
                r.counter = img.U32(m + 12);
                uint32_t fn = m + 31 + img.U32(m + 27);
                // "sub esp, 8 / cmp dword [flag], 0 / ..."
                if (img.B(fn) != 0x83 || img.B(fn + 1) != 0xEC || img.B(fn + 3) != 0x83 || img.B(fn + 4) != 0x3D) return false;
                r.flag = img.U32(fn + 5);
                if (img.U32(m + 37) != r.counter) return false;   // "cmp [counter], 11" right after
            }
            if (!img.Has(r.counter, 4)) return false;
            g_radio = r;
            g_tweaks[rd].Hold = 0;
            g_tweaks[rd].Address = call;
            g_radioInc = inc;
            return true;
        };
        list[rd].Apply = [](const Tweak& t) { return ApplyRadio(t); };
    }

    if (key == "gta3" || key == "gtavc")
    {
        list.push_back(Tweak()); list.back().Name = "Restore defaults = ours"; list.back().Late = true;
        size_t rs = idx();
        std::string k = key;
        list[rs].Locate = [rs, k](const Image& img) { return LocateRestore(img, k) && Set(g_tweaks[rs], g_restoreSwitch); };
        list[rs].Apply = [](const Tweak&) { return ApplyRestore(); };
    }
    if (key == "gtavc")
    {
        list.push_back(Tweak()); list.back().Name = "Locked menu rows greyed out"; list.back().Late = true;
        size_t lk = idx();
        list[lk].Locate = [lk](const Image& img) { return LocateLockVc(img) && Set(g_tweaks[lk], g_vcPrintAt[0]); };
        list[lk].Apply = [](const Tweak&) { return ApplyLockVc(); };
    }
    if (key == "gta3")
    {
        list.push_back(Tweak()); list.back().Name = "Locked menu rows greyed out"; list.back().Late = true;
        size_t lk = idx();
        list[lk].Locate = [lk](const Image& img) { return LocateLockIii(img) && Set(g_tweaks[lk], g_greyAt); };
        list[lk].Apply = [](const Tweak&) { return ApplyLockIii(); };
    }
    if (key == "gtasa")
    {
        list.push_back(Tweak()); list.back().Name = "Restore defaults = ours"; list.back().Late = true;
        size_t rs = idx();
        list[rs].Locate = [rs](const Image& img) { return LocateRestoreSa(img) && Set(g_tweaks[rs], g_saAct); };
        list[rs].Apply = [](const Tweak&) { return ApplyRestoreSa(); };
    }

    // Resolution: the game starts at the desktop resolution, and the menu's Resolution row can't pick another one: its
    // shown choice (m_nDisplayVideoMode) is put back to the one in use (m_nPrefsVideoMode) about every millisecond, so
    // Enter never has a different mode to switch to. FrontEndMenuManager comes from the frame limiter flag (SA +0x4C,
    // VC +0x25); offsets from the Widescreen Fix's CMenuManager layout (SA 0xD4/0xD8, VC 0x5C/0x60). III: not known yet.
    if (key != "gta3")
    {
        list.push_back(Tweak()); list.back().Name = "Resolution locked";
        size_t rl = idx();
        auto prefs = std::make_shared<uint32_t>(0);
        bool sa = key == "gtasa";
        list[rl].Locate = [rl, prefs, sa](const Image& img) {
            uint32_t fem;
            if (sa)
            {
                uint32_t f = SaFrameLimiterFlag(img);
                if (!f) return false;
                fem = f - 0x4C;
                *prefs = fem + 0xD4;
            }
            else
            {
                uint32_t f = img.One(ClassicLimiterCheck);
                auto managers = Distinct32(img, img.Find("B9 ?? ?? ?? ?? 6A 01 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8"), 1);
                if (!f || managers.size() != 1 || img.U32(f + 2) != managers[0] + 0x25) return false;
                fem = managers[0];
                *prefs = fem + 0x5C;
            }
            if (!img.Has(*prefs, 8)) return false;
            return Set(g_tweaks[rl], *prefs);
        };
        list[rl].Keep = [prefs]() {
            int32_t v[2];
            if (!Peek(*prefs, v, 8)) return;
            if (v[0] > 0 && v[0] < 4096 && v[1] != v[0]) Poke(*prefs + 4, &v[0], 4);
        };
    }
}

// Find and apply every tweak not applied yet. live = the game's own code is already running.
static void ApplyAll(bool live, bool lastTry)
{
    bool any = false;
    for (auto& t : g_tweaks) if (!t.Applied && !t.GaveUp && (live || !t.Late)) any = true;
    if (!any) return;
    Image img;
    if (!Snapshot(img)) { Log("Tweaks: couldn't read the game's .exe in memory"); return; }
    for (auto& t : g_tweaks)
    {
        if (t.Applied || t.GaveUp || (!live && t.Late)) continue;
        bool found = false;
        try { found = t.Locate && t.Locate(img); } catch (...) { found = false; }
        if (!found)
        {
            if (lastTry) { t.GaveUp = true; Log("Tweak skipped: %s (this .exe doesn't have that code)", t.Name.c_str()); }
            continue;
        }
        if (t.Apply)
        {
            t.Applied = t.Apply(t);
            if (!t.Applied) { t.GaveUp = true; Log("Tweak skipped: %s (couldn't write it)", t.Name.c_str()); }
            else Log("Tweak applied: %s at 0x%X%s", t.Name.c_str(), t.Address, live ? " (after start)" : "");
            continue;
        }
        if (!t.Cave && t.Write.empty())
        {
            t.Applied = true;   // nothing to write: it only watches (Keep)
            Log("Tweak applied: %s, watching 0x%X%s", t.Name.c_str(), t.Address, live ? " (after start)" : "");
            continue;
        }
        if (t.Cave)
        {
            void* mem = VirtualAlloc(nullptr, 256, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
            if (!mem) { t.GaveUp = true; Log("Tweak skipped: %s (no memory for it)", t.Name.c_str()); continue; }
            uint32_t at = (uint32_t)(uintptr_t)mem;
            if (!PlaceCave(t.Cave(at), at)) { t.GaveUp = true; Log("Tweak skipped: %s (couldn't place its code)", t.Name.c_str()); continue; }
            t.Write = t.WriteFor(at);
        }
        t.Applied = WriteCode(t.Address, t.Write);
        if (!t.Applied) { t.GaveUp = true; Log("Tweak skipped: %s (couldn't write at 0x%X, error %lu)", t.Name.c_str(), t.Address, GetLastError()); }
        else Log("Tweak applied: %s at 0x%X%s", t.Name.c_str(), t.Address, live ? " (after start)" : "");
    }
}

// ------------------------------------------------------------------
// Better audio: DirectSound loads go to DSOAL (game folder)
// ------------------------------------------------------------------

typedef NTSTATUS(NTAPI* LdrLoadDllFn)(PWSTR path, PULONG flags, PUNICODE_STRING name, PHANDLE handle);
static LdrLoadDllFn oLdrLoadDll;
static UNICODE_STRING g_dsoal;
static wchar_t g_dsoalPath[MAX_PATH];

// A name that is "dsound.dll" or ends in "\dsound.dll" or "/dsound.dll" (any case) is swapped for DSOAL's full path.
// Full paths alone weren't enough (v0.16.11): the System32 copy also came in by its bare name with a system-only search.
// OpenAL Soft must then never use its DirectSound backend (ALSOFT_DRIVERS=wasapi), or it would load DSOAL itself.
static NTSTATUS NTAPI HookLdrLoadDll(PWSTR path, PULONG flags, PUNICODE_STRING name, PHANDLE handle)
{
    if (name && name->Buffer && name->Length >= 20)
    {
        size_t chars = name->Length / 2;
        const wchar_t* tail = name->Buffer + chars - 10;
        if (_wcsnicmp(tail, L"dsound.dll", 10) == 0 && (chars == 10 || tail[-1] == L'\\' || tail[-1] == L'/'))
            name = &g_dsoal;
    }
    return oLdrLoadDll(path, flags, name, handle);
}

static void RedirectDsound(const std::wstring& dir)
{
    std::wstring ds = dir + L"\\dsound.dll", drv = dir + L"\\dsoal-aldrv.dll";
    if (GetFileAttributesW(ds.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(drv.c_str()) == INVALID_FILE_ATTRIBUTES) return;   // Better audio off
    if (ds.size() >= MAX_PATH) return;
    wcscpy_s(g_dsoalPath, ds.c_str());
    g_dsoal.Buffer = g_dsoalPath;
    g_dsoal.Length = (USHORT)(ds.size() * 2);
    g_dsoal.MaximumLength = (USHORT)(ds.size() * 2 + 2);

    HMODULE loaded = GetModuleHandleW(L"dsound.dll");
    if (loaded)
    {
        wchar_t p[MAX_PATH] = L"";
        GetModuleFileNameW(loaded, p, MAX_PATH);
        if (_wcsicmp(p, g_dsoalPath) != 0) Log("Audio: %ls was loaded before the plugin; DirectSound not redirected", p);
        return;
    }
    void* f = (void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrLoadDll");
    MH_STATUS s = MH_Initialize();
    if (!f || (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED)
        || MH_CreateHook(f, (void*)&HookLdrLoadDll, (void**)&oLdrLoadDll) != MH_OK || MH_EnableHook(f) != MH_OK)
    { Log("Audio: couldn't hook LdrLoadDll; DirectSound not redirected"); return; }
    g_betterAudio = true;
    Log("Audio: DirectSound loads go to %ls", g_dsoalPath);
}

// ------------------------------------------------------------------
// Running it
// ------------------------------------------------------------------

static HWND g_window;

static BOOL CALLBACK FindWindowOfOurs(HWND w, LPARAM found)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w)) { g_window = w; *(bool*)found = true; return FALSE; }
    return TRUE;
}

// Alt-tab keeps the game running (all three; SA's Widescreen Fix option only works in the game's own windowed mode):
// the game pauses when Windows tells its window the app lost focus, so those messages are kept from it: WM_ACTIVATEAPP
// FALSE (enough for III), WM_ACTIVATE WA_INACTIVE, and (VC still paused with those two hidden, v0.16.62) WM_KILLFOCUS
// and WM_NCACTIVATE FALSE (answered TRUE so Windows still lets the window go inactive). VC still showed its pause menu
// when coming back with all of those hidden (v0.16.63), so the messages of coming back (ACTIVATEAPP TRUE, ACTIVATE
// active, NCACTIVATE TRUE, SETFOCUS) go to Windows' own handling instead of the game while it never knew it was left. The crash seen
// with v0.16.59 came before the game's first frame, when nothing can be hidden yet (the device isn't known), so it was
// not this. Every focus message the window gets is logged (first 40), to see what a game still reacts to. Coming back (TRUE) goes through as usual, so the game takes its mouse back. Only with a windowed device
// (Borderless window on): a full-screen game is minimised on alt-tab and must know it.
extern volatile LONG g_deviceWindowed;   // main.cpp: from the device's present parameters, -1 = not known yet
static WNDPROC g_gameProc;
static bool g_unicode;
static volatile LONG g_hidden, g_focusLogged;
static volatile bool g_away;   // focus loss hidden: coming back is kept from the game too

static LRESULT CALLBACK FocusProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    bool focus = m == WM_ACTIVATEAPP || m == WM_ACTIVATE || m == WM_NCACTIVATE || m == WM_SETFOCUS || m == WM_KILLFOCUS
              || (m == WM_SIZE && wp == SIZE_MINIMIZED) || (m == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_MINIMIZE);
    bool hide = g_deviceWindowed == 1 && ((m == WM_ACTIVATEAPP && !wp) || (m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE)
                                          || m == WM_KILLFOCUS || (m == WM_NCACTIVATE && !wp));
    (void)focus;
    bool back = g_away && ((m == WM_ACTIVATEAPP && wp) || (m == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE) || (m == WM_NCACTIVATE && wp) || m == WM_SETFOCUS);
    if (back)
    {
        if (m == WM_SETFOCUS) g_away = false;   // the last one of coming back

        return g_unicode ? DefWindowProcW(w, m, wp, lp) : DefWindowProcA(w, m, wp, lp);
    }
    if (hide)
    {
        g_away = true;
        if (InterlockedIncrement(&g_hidden) == 1) Log("Alt-tab: the game keeps running (its focus loss was hidden from it)");
        return m == WM_NCACTIVATE ? TRUE : 0;
    }
    return g_unicode ? CallWindowProcW(g_gameProc, w, m, wp, lp) : CallWindowProcA(g_gameProc, w, m, wp, lp);
}

static void KeepRunningOnAltTab(HWND w)
{
    g_unicode = IsWindowUnicode(w) != FALSE;
    LONG_PTR old = g_unicode ? SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)FocusProc) : SetWindowLongPtrA(w, GWLP_WNDPROC, (LONG_PTR)FocusProc);
    if (!old) { Log("Alt-tab: couldn't watch the game window (error %lu)", GetLastError()); return; }
    g_gameProc = (WNDPROC)old;
    Log("Alt-tab: watching the game window");
}

static DWORD WINAPI TweakLoop(LPVOID)
{
    if (g_radioWanted) HookDirectInput();   // LoadLibrary/COM: not under the loader lock of DllMain
    bool fast = false;
    for (auto& t : g_tweaks) if (t.Keep) fast = true;
    if (fast) timeBeginPeriod(1);
    DWORD window = 0, nextTry = 0, nextHold = 0, nextLook = 0;
    bool done = false;
    for (;;)
    {
        DWORD now = GetTickCount();
        // Code changes once the game window is up (mods have hooked by then), and what a packed .exe only unpacks after
        // start: looked for every 2.4 s during the first minute after the window appears
        if (!window && now >= nextLook)
        {
            bool found = false;
            EnumWindows(FindWindowOfOurs, (LPARAM)&found);
            if (found) { window = now ? now : 1; nextTry = window + 2400; KeepRunningOnAltTab(g_window); }
            nextLook = now + 400;
        }
        if (window && !done && (LONG)(now - nextTry) >= 0)
        {
            bool last = nextTry - window >= 60000;
            ApplyAll(true, last);
            nextTry += 2400;
            done = last;
        }
        // The saved settings load after start, so keep the frame limiter on; missions put density back to 1.0 when they
        // end, so put City life back then
        if ((LONG)(now - nextHold) >= 0)
        {
            for (auto& t : g_tweaks)
            {
                if (!t.Applied) continue;
                if (t.Hold) { uint8_t one = 1; Poke(t.Hold, &one, 1); }
                if (t.Density > 0) { float v; if (Peek(t.Address, &v, 4) && v == 1.0f) Poke(t.Address, &t.Density, 4); }
            }
            nextHold = now + 50;
        }
        // The menu's Resolution row showed another mode for a frame when scrolled (v0.16.16): about every millisecond
        for (auto& t : g_tweaks) if (t.Applied && t.Keep) t.Keep();
        Sleep(fast ? 1 : 50);
    }
    return 0;
}

// From DllMain (the ASI loader loads plugins before the game's own code runs)
void StartTweaks()
{
    char key[16] = "", life[8] = "";
    GetEnvironmentVariableA("CTE_GAME", key, sizeof key);
    GetEnvironmentVariableA("CTE_CITYLIFE", life, sizeof life);
    std::string k = key;
    if (k != "gta3" && k != "gtavc" && k != "gtasa") { Log("Tweaks: not started by the launcher, no in-game changes"); return; }

    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    RedirectDsound(dir);

    try
    {
        BuildTweaks(k, atoi(life));
        std::string names;
        for (auto& t : g_tweaks) names += (names.empty() ? "" : " | ") + t.Name;
        Log("Tweak list: %s", names.c_str());
        ApplyAll(false, false);
    }
    catch (...) { Log("Tweaks: couldn't start"); return; }
    HANDLE th = CreateThread(nullptr, 0, TweakLoop, nullptr, 0, nullptr);
    if (th) { SetThreadPriority(th, THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(th); }
}
