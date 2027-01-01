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
#include <unordered_map>
#include <string>
#include <functional>
#include <memory>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <cstdio>
#include <cmath>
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

// The common no-disk gta_sa.exe reads 4 bytes of its own code as a key in 32 little pieces of code ("not reg / xor reg, [code]")
// to find pools and values: a change on those bytes makes the key wrong and the game crashes later (v0.22: the walker hook at
// 0x612F90 changed the vehicle pool's key at 0x612F94: crash at 0x6E38F7 on every load). Found once (FindKeys), never written.
static std::vector<uint32_t> g_keys;
static bool Keyed(uint32_t at, size_t n)
{
    for (uint32_t k : g_keys)
        if (at < k + 4 && k < at + n) { Log("Kept away from 0x%X: the .exe reads the code there as a key", k); return true; }
    return false;
}

// Code or read-only data: made writable for the change, then put back
static bool WriteCode(uint32_t at, const std::vector<uint8_t>& b)
{
    if (b.empty() || Keyed(at, b.size())) return false;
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

// The game's .exe as it is on disk, laid out as loaded: for finding addresses in code that a mod may have changed in
// memory (only to read addresses from; changes are made where the code is in memory). Read once; empty if it can't be.
static const Image& Pristine()
{
    static Image img;
    static bool tried;
    if (tried) return img;
    tried = true;
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return img;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return img;
    std::vector<uint8_t> file;
    DWORD size = GetFileSize(f, nullptr), got = 0;
    if (size != INVALID_FILE_SIZE && size < 0x4000000) { file.resize(size); if (!ReadFile(f, file.data(), size, &got, nullptr) || got != size) file.clear(); }
    CloseHandle(f);
    if (file.size() < sizeof(IMAGE_DOS_HEADER)) return img;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)file.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > file.size()) return img;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(file.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.SizeOfImage > 0x8000000) return img;
    std::vector<uint8_t> data(nt->OptionalHeader.SizeOfImage, 0);
    size_t hdr = nt->OptionalHeader.SizeOfHeaders;
    if (hdr > file.size() || hdr > data.size()) return img;
    memcpy(data.data(), file.data(), hdr);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
    {
        if ((const uint8_t*)(sec + i + 1) > file.data() + file.size()) return img;
        size_t raw = sec[i].PointerToRawData, len = sec[i].SizeOfRawData, va = sec[i].VirtualAddress;
        if (len > sec[i].Misc.VirtualSize && sec[i].Misc.VirtualSize) len = sec[i].Misc.VirtualSize;
        if (raw + len > file.size() || va + len > data.size()) continue;
        memcpy(data.data() + va, file.data() + raw, len);
    }
    img.Base = nt->OptionalHeader.ImageBase;
    img.Data.swap(data);
    return img;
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

// The pause map's zoom (all three; owner, 2026-12-18: one notch works, a fast spin got stuck): the games zoom when the wheel
// "just moved" (this frame yes, the last frame no), so a wheel turning frame after frame counted once. On the map the notches are
// queued and handed to the game one per two frames: a notch, then a frame without one.
static volatile bool g_mapWheel;          // play.inl: the map page is up
static volatile DWORD g_playFrames;       // play.inl: frames drawn
static LONG MapWheel(LONG z)
{
    static LONG queued, given; static DWORD frame;
    if (!g_mapWheel) { queued = given = 0; return z; }
    if (z) { LONG n = (z < 0 ? -z : z) / 120; if (n < 1) n = 1; queued += z < 0 ? -n : n; if (queued > 8) queued = 8; if (queued < -8) queued = -8; }
    if (g_playFrames != frame)
    {
        frame = g_playFrames;
        if (given) given = 0;
        else if (queued) { given = queued > 0 ? 120 : -120; queued += queued > 0 ? -1 : 1; }
    }
    return given;
}

static HRESULT WINAPI HookGetDeviceState(void* self, DWORD size, void* data)
{
    HRESULT hr = oGetDeviceState(self, size, data);
    if (SUCCEEDED(hr) && data && (size == 16 || size == 20))   // DIMOUSESTATE / DIMOUSESTATE2: lX, lY, lZ, buttons
    {
        LONG z = ((LONG*)data)[2];
        ((LONG*)data)[2] = MapWheel(z);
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
// The station's name is shown for 60 frames when it's another name than the last one shown. "Off" shows none, so off -> the same station again went
// on with what was left of its 60 frames, often nothing (owner, 2026-12-31: off to Head Radio, sometimes no text). Every press forgets the last name.
static uint32_t g_radioName;        // cMusicManager::DisplayRadioStationName's pCurrentStation
extern "C" void __cdecl RadioCount(uint32_t esi)
{
    if (g_radioName) *(uint32_t*)(uintptr_t)g_radioName = 0;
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
// for the print and put back after it. The row being drawn: edi at the name print (page * 0xE2 + row), noted by a
// small cave there; the value print comes right after for the same row.
// The Resolution row's value is drawn from the mode in use (m_nPrefsVideoMode, +0x5C) instead of the one being
// picked (+0x60): whatever steps the picked one for a moment (the mouse wheel did, v0.16.77), the row can't flicker.
static uint32_t g_vcTable, g_vcColour, g_vcSetColor, g_vcPrint, g_vcPrintAt[2], g_vcResText;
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

// Each part stands on its own (owner's v0.16.79 test: with SilentPatch VC loaded, one of these didn't match and the whole
// tweak was skipped): the input masks, the grey, the Resolution text. A pattern that doesn't match exactly once is
// logged once with its match count, so the log says which.
static bool g_vcGrey, g_vcRes;
static bool LocateLockVc(const Image& img)
{
    static std::string reported;
    std::string missing;
    auto one = [&](const char* name, const char* pat) {
        auto hits = img.Find(pat);
        if (hits.size() == 1) return hits[0];
        missing += std::string(missing.empty() ? "" : ", ") + name + " (" + std::to_string(hits.size()) + " matches)";
        return (uint32_t)0;
    };
    uint32_t enter = one("Enter switch", "8D 3C 08 0F BF 9F ?? ?? ?? ?? 83 EB 02 83 FB 02 0F 86");
    uint32_t lr = one("left/right switch", "01 F7 0F BF 04 7D ?? ?? ?? ?? 83 E8 0F 74 ?? 83 E8 11 74 ?? 83 E8 0B 0F 84");
    uint32_t onoff = one("on/off switch", "01 CA 0F BF 04 55 ?? ?? ?? ?? 83 E8 05 0F 84");
    // CFont::SetColor and SetDropColor have the same body ("push ebx / sub esp,10h / mov ebx,[esp+18h] / mov dl,[ebx] /
    // mov [colour],dl / mov al,[ebx+1] / mov [colour+1],al"): SetColor's colour comes first in CFont's details
    uint32_t setColor = 0;
    for (uint32_t f : img.Find("53 83 EC 10 8B 5C 24 18 8A 13 88 15 ?? ?? ?? ?? 8A 43 01 A2"))
        if (!setColor || img.U32(f + 12) < img.U32(setColor + 12)) setColor = f;
    if (!setColor) missing += std::string(missing.empty() ? "" : ", ") + "CFont::SetColor";
    // the row's name print, from "add edi, [esp+10h] / movsx eax, word [edi+table+0Eh]" (the row's y): edi is the row's
    // place in the table (page * 0E2h + row) right up to the print (the earlier hook on Draw's action load didn't match
    // with SilentPatch VC, owner's v0.16.81 log)
    uint32_t label = one("row name print", "03 7C 24 10 0F BF 87 ?? ?? ?? ?? 89 84 24 88 00 00 00 A1 ?? ?? ?? ?? DB 84 24 88 00 00 00 3D C0 01 00 00 DD D9 74 ?? D8 0D ?? ?? ?? ?? 89 84 24 88 00 00 00 DA 8C 24 88 00 00 00 FF 74 24 14 50 D9 14 24 50 D9 C1 D9 1C 24 DE D9 E8 ?? ?? ?? ?? 83 C4 0C 85 DB 0F 84");
    uint32_t value = one("row value print", "53 50 D9 14 24 50 D9 C1 D9 1C 24 DE D9 E8 ?? ?? ?? ?? 83 C4 0C B9");
    uint32_t res = one("resolution text", "E8 ?? ?? ?? ?? 8B 7D 60 8D 94 24 90 00 00 00 52 FF 34 B8 E8");
    if (!missing.empty() && missing != reported) { reported = missing; Log("Locked rows: not found: %s", missing.c_str()); }
    if (!enter || !lr || !onoff) return false;
    uint32_t table = img.U32(enter + 6);
    if (img.U32(lr + 6) != table || img.U32(onoff + 6) != table || !img.Has(table, 4)) return false;
    g_lockSites = { { enter + 3, 7, 3 }, { lr + 2, 8, 0 }, { onoff + 2, 8, 0 } };
    g_vcTable = table;
    g_vcGrey = false;
    if (label && value && setColor && img.U32(label + 7) == table + 0x0E)
    {
        uint32_t colour = img.U32(setColor + 12);
        uint32_t p1 = label + 75, p2 = value + 13;
        uint32_t print = p1 + 5 + img.U32(p1 + 1);
        if (img.B(setColor) == 0x53 && img.B(setColor + 8) == 0x8A && img.B(setColor + 10) == 0x88 && img.B(setColor + 11) == 0x15 &&
            img.B(setColor + 19) == 0xA2 && img.U32(setColor + 20) == colour + 1 && p2 + 5 + img.U32(p2 + 1) == print)
        {
            g_vcColour = colour; g_vcSetColor = setColor; g_vcPrint = print;
            g_vcPrintAt[0] = p1; g_vcPrintAt[1] = p2;
            g_vcGrey = true;
        }
        else Log("Locked rows: the font calls of the row drawing aren't the expected ones (no grey)");
    }
    g_vcRes = res != 0;
    if (res) g_vcResText = res + 7;   // the 60h of "mov edi, [ebp+60h]"
    g_lockVc = true;
    return true;
}

// ------------------------------------------------------------------
// Locked menu rows hidden (owner, 2026-12-18: "no grey options in the games' settings"; he had asked before and they stayed)
// ------------------------------------------------------------------
// The settings the launcher locks (III Frame Sync, Frame Limiter, Trails, Resolution; VC Frame Limiter, Trails (Sharptrails' row),
// Resolution; SA Frame Limiter, Resolution) are taken out of the menu table (aScreens): the rows below move up, the freed ones at
// the end are left empty like the game's own unused rows. A row is found by its action and its text key together (a row without
// a key in the list, VC's Trails, only on a page that has one of the others), so nothing else is touched.
// III: rows of 20 (action int, key +4), 18 a page of 0x184 from +0x1C. VC: rows of 18 (action short, key +2, y +0x0E), 12 a page of
// 0xE2 from +10: each slot keeps its y, so the rows stay evenly spaced. SA: rows of 18 (action byte, key +1), 12 a page of 0xE2 from
// +10; the game places most rows one under the other, the few with their own place keep it.
struct MenuRows { uint32_t first = 0; int page = 0, rows = 0, size = 0, actSize = 0, key = 0, y = -1; };
struct LockedRow { int action; const char* key; };
static MenuRows g_hide;
static std::vector<LockedRow> g_hideRows;
static std::vector<uint32_t> g_hidePages;
static int RowLocked(const uint8_t* r, bool loose)   // 1: by action and key, 2: by action only (loose)
{
    int a = 0;
    memcpy(&a, r, g_hide.actSize);
    for (auto& l : g_hideRows)
        if (a == l.action && (l.key ? strncmp((const char*)r + g_hide.key, l.key, 8) == 0 : loose)) return l.key ? 1 : 2;
    return 0;
}
static bool LocateHide(MenuRows t, std::vector<LockedRow> rows)
{
    g_hide = t; g_hideRows = rows; g_hidePages.clear();
    std::vector<uint8_t> b(t.rows * t.size);
    for (int p = 0; p < 80; p++)
    {
        uint32_t pg = t.first + p * t.page;
        if (!Peek(pg, b.data(), b.size())) break;
        for (int r = 0; r < t.rows; r++) if (RowLocked(&b[r * t.size], false) == 1) { g_hidePages.push_back(pg); break; }
    }
    return !g_hidePages.empty() && g_hidePages.size() <= 2;
}
static bool ApplyHide()
{
    int gone = 0;
    const int n = g_hide.size;
    for (uint32_t pg : g_hidePages)
    {
        std::vector<uint8_t> rows(g_hide.rows * n), out(rows.size(), 0);
        if (!Peek(pg, rows.data(), rows.size())) return false;
        int k = 0;
        for (int r = 0; r < g_hide.rows; r++)
        {
            if (RowLocked(&rows[r * n], true)) { gone++; continue; }
            memcpy(&out[k * n], &rows[r * n], n);
            if (g_hide.y >= 0) memcpy(&out[k * n + g_hide.y], &rows[k * n + g_hide.y], 2);
            k++;
        }
        if (k < g_hide.rows && !WriteCode(pg, out)) return false;
    }
    Log("Locked rows: %d taken out of the menu", gone);
    return gone > 0;
}

static bool ApplyLockVc()
{
    for (auto& s : g_lockSites) if (!MaskLoad(s.at, s.len, s.reg)) return false;
    if (g_vcGrey)
    {
        // the name print: note the row (edi), then on to ours; the value print that follows uses the same row
        uint32_t cave = MakeCave([&](uint32_t c0) {
            std::vector<uint8_t> c;
            c.push_back(0x89); c.push_back(0x3D); Add32(c, (uint32_t)(uintptr_t)&g_vcRowPos);   // mov [g_vcRowPos], edi
            c.push_back(0xE9); AddRel(c, Here(c, c0), (uint32_t)(uintptr_t)&PrintRowVc);
            return c;
        });
        if (!cave) return false;
        std::vector<uint8_t> w1{ 0xE8 }; AddRel(w1, g_vcPrintAt[0], cave);
        std::vector<uint8_t> w2{ 0xE8 }; AddRel(w2, g_vcPrintAt[1], (uint32_t)(uintptr_t)&PrintRowVc);
        if (!WriteCode(g_vcPrintAt[0], w1) || !WriteCode(g_vcPrintAt[1], w2)) return false;
    }
    if (g_vcRes && !WriteCode(g_vcResText, { 0x5C })) return false;
    Log("Locked rows: %d menu input places masked%s%s", (int)g_lockSites.size(), g_vcGrey ? ", rows drawn grey" : ", no grey", g_vcRes ? "" : ", resolution text as the game has it");
    return true;
}

// ------------------------------------------------------------------
// III and VC: walk key (Left Alt held = walk), as SA has
// ------------------------------------------------------------------
// On foot the player's speed comes from the pad's walk axes (CPad::GetPedWalkLeftRight / UpDown, -128..128): the
// player control code divides their length by 60 and walks below 1, runs above. A key gives 128 (run). While Left
// Alt is held (and the game window has the focus) both axes are scaled to 0.32, so straight and diagonal both stay
// under 60: a walk. The calls are in the on-foot control functions (III 2, VC 2): "call LR / movsx eax,ax /
// mov ecx,pad / mov [esp+x],eax / fild / fstp / call UD / movsx eax,ax". Alt alone also opens the window menu in a
// window (and that stops the game): FocusProc swallows Alt's system-key messages while this is on.
static uint32_t g_walkLR, g_walkUD;
static std::vector<uint32_t> g_walkSites;
static volatile bool g_walkKey;
static HWND g_window;   // the game's window (found by TweakLoop)
static bool Walking() { return (GetAsyncKeyState(VK_LMENU) & 0x8000) && GetForegroundWindow() == g_window; }
static int16_t __fastcall WalkLR(void* pad, void*)
{
    typedef int16_t(__thiscall* Fn)(void*);
    int16_t v = ((Fn)(uintptr_t)g_walkLR)(pad);
    return Walking() ? (int16_t)(v * 0.32f) : v;
}
static int16_t __fastcall WalkUD(void* pad, void*)
{
    typedef int16_t(__thiscall* Fn)(void*);
    int16_t v = ((Fn)(uintptr_t)g_walkUD)(pad);
    return Walking() ? (int16_t)(v * 0.32f) : v;
}
static bool LocateWalk(const Image& img)
{
    auto hits = img.Find("E8 ?? ?? ?? ?? 0F BF C0 89 ?? 89 44 24 ?? DB 44 24 ?? D9 5C 24 ?? E8 ?? ?? ?? ?? 0F BF C0");
    if (hits.empty() || hits.size() > 2) return false;
    auto to = [&](uint32_t at) { return at + 5 + img.U32(at + 1); };
    uint32_t lr = to(hits[0]), ud = to(hits[0] + 22);
    for (uint32_t h : hits) if (to(h) != lr || to(h + 22) != ud) return false;
    g_walkLR = lr; g_walkUD = ud; g_walkSites = hits;
    return true;
}
static bool ApplyWalk()
{
    for (uint32_t h : g_walkSites)
    {
        std::vector<uint8_t> a{ 0xE8 }; AddRel(a, h, (uint32_t)(uintptr_t)&WalkLR);
        std::vector<uint8_t> b{ 0xE8 }; AddRel(b, h + 22, (uint32_t)(uintptr_t)&WalkUD);
        if (!WriteCode(h, a) || !WriteCode(h + 22, b)) return false;
    }
    g_walkKey = true;
    return true;
}

// ------------------------------------------------------------------
// III and VC, City life busier/packed: the city fills up quickly, and more random cars
// ------------------------------------------------------------------
// After loading a save the streets stay empty for a while (owner, 2026-12-14): each frame the game tries to create one
// random car (CCarCtrl::GenerateRandomCars -> GenerateOneRandomCar) and one pedestrian (CPopulation::Update ->
// AddToPopulation, which places it out of sight). Both per-frame calls go through ours, which calls them 3 times, so
// the city fills three times as fast (the game's own limits still apply; a frame may go 2 over the ped limit until
// some walk off). GenerateRandomCars also stops at 30 random cars whatever the limit from gta3.ini (packed: 36):
// that 30 becomes 60.
static uint32_t g_genCar, g_addPeds, g_genCarAt, g_addPedsAt, g_carCapAt, g_genCarAt2;
static uint8_t g_carCap = 60;
static bool g_fillSa;
static int g_cityLife;
// v0.17.11, Metropolis: 6 tries a frame (cars and peds) and up to 120 random cars (owner: "bumper to bumper")
static int Tries() { return g_cityLife >= 2 ? 6 : 3; }
// v0.20 (owner, 2026-12-17: the streets are nearly empty after loading, full only after driving a while). GenerateOneRandomCar picks the spot by
// the frame's number: ahead at 120 m x GenerationDistMultiplier, or 40 m to the side, so every try of one frame looked at the same
// place. Each try now counts as a frame of its own. For 2.5 s after a game starts or loads there are many more tries, and the multiplier goes
// through 0.35..1 so the whole street fills, not only its far end (creation and the "too close on screen" check both use it).
static volatile DWORD g_fillFrom;                          // play.inl: when the player appeared
static uint32_t g_frameNo, g_genDist, g_numCars;
static bool Filling() { return g_fillFrom && GetTickCount() - g_fillFrom < 2500; }
static volatile bool g_farBusy; static bool g_farOn;     // play.inl: cars made farther away
static void CarMade(); static void WalkerMade();           // play.inl: the model just used
static int StockUp();                                      // traffic.inl: every kind of car loaded before the first is made
static void __cdecl MoreCars()
{
    typedef void(__cdecl* Fn)();
    int n = g_fillSa ? 1 : Tries();   // SA makes two calls a frame itself
    bool fill = Filling();
    static DWORD stocked; if (fill && !g_fillSa && stocked != g_fillFrom) { stocked = g_fillFrom; StockUp(); }
    // The multiplier also scales the game's "not in view closer than 110 m" (III 0x417AD3), so near spots only in the first second, while the
    // screen is still black: up to v0.23.3 (2.5 s) cars appeared 40 m in front of the player (owner, 2026-12-30).
    bool closeBy = fill && GetTickCount() - g_fillFrom < 1000;
    if (fill) n = g_fillSa ? 4 : 24;
    uint32_t* frame = (uint32_t*)(uintptr_t)g_frameNo; float* dist = (float*)(uintptr_t)g_genDist; int* cars = (int*)(uintptr_t)g_numCars;
    uint32_t f0 = frame ? *frame : 0; float d0 = dist ? *dist : 0;
    static const float ring[4] = { 1.0f, 0.2f, 0.35f, 0.5f };   // of 240 m (play.inl, "Cars and people from farther away")
    g_farBusy = true;
    for (int i = 0; i < n; i++)
    {
        int before = cars ? *cars : 0;
        if (frame) *frame = f0 + i;
        if (closeBy && dist) *dist = d0 * ring[(i / 2) % 4];
        ((Fn)(uintptr_t)g_genCar)();
        if (!cars || *cars > before) CarMade();
    }
    if (frame) *frame = f0;
    if (dist) *dist = d0;
    g_farBusy = false;
}
static uint8_t __cdecl MorePedsSa(float a, float b, float c, float d)
{
    typedef uint8_t(__cdecl* Fn)(float, float, float, float);
    uint8_t r = 0;
    for (int i = 0; i < (Filling() ? 6 : 2); i++) { uint8_t made = ((Fn)(uintptr_t)g_addPeds)(a, b, c, d); if (made) WalkerMade(); r |= made; }
    return r;
}
static int __cdecl MorePeds(float a, float b, float c, float d)
{
    typedef int(__cdecl* Fn)(float, float, float, float);
    int n = 0;
    for (int i = 0; i < (Filling() ? 8 : 2); i++) { int made = ((Fn)(uintptr_t)g_addPeds)(a, b, c, d); if (made > 0) WalkerMade(); n += made; }
    return n;
}
// San Andreas: GenerateRandomCars makes 2 a frame up to 45 random cars ("cmp eax, 2Dh / fmul / fsubr / fstp / jge"),
// "pop esi / jmp / call GenerateOneRandomCar / call GenerateOneRandomCar"; CPopulation::Update's AddToPopulation call
// returns a bool ("call / add esp,10h / test al,al / jz"), the start-of-game loop is "call / add esp,10h / dec esi".
// Each car call makes 2 (4 a frame), peds 3 a frame, up to 70 random cars.
static bool LocateFillSa(const Image& img)
{
    uint32_t cap = img.One("83 F8 2D D8 0D ?? ?? ?? ?? D8 2D ?? ?? ?? ?? D9 1D ?? ?? ?? ?? 7D");
    uint32_t cars = img.One("5E EB 0A E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8");
    uint32_t start = img.One("E8 ?? ?? ?? ?? 83 C4 10 4E");
    if (!cap || !cars || !start) return false;
    auto to = [&](uint32_t at) { return at + 5 + img.U32(at + 1); };
    if (to(cars + 3) != to(cars + 8)) return false;
    uint32_t add = to(start), frame = 0;
    for (uint32_t h : img.Find("E8 ?? ?? ?? ?? 83 C4 10 84 C0 0F 84")) if (to(h) == add) { if (frame) return false; frame = h; }
    if (!frame) return false;
    g_genCar = to(cars + 3); g_genCarAt = cars + 3; g_genCarAt2 = cars + 8;
    g_addPeds = add; g_addPedsAt = frame; g_carCapAt = cap + 2; g_carCap = g_cityLife >= 2 ? 60 : 45; g_fillSa = true;   // the game's own is 45; 120 / 70 up to v0.18, 80 / 60 up to v0.23.3
    return true;
}

static bool LocateStayIii(const Image& img); static bool LocateStayVc(const Image& img);
static uint32_t g_stayCar, g_vcCar;
static std::string g_key;
static bool LocateFill(const Image& img)
{
    // GenerateRandomCars: "cmp [NumRandomCars], 30 / jge / cmp [CountDownToCarsAtStart], 0 / je / dec ..."; the per-frame
    // call: "call GenerateOneRandomCar / mov eax, [..] / mov ecx, [..] / and eax, 0FFFFF000h"
    uint32_t cap = img.One("83 3D ?? ?? ?? ?? 1E 7D ?? 80 3D ?? ?? ?? ?? 00 74 ?? FE 0D");
    uint32_t car = img.One("E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 25 00 F0 FF FF");
    // AddToPopulation: called in the start-of-game loop ("call / inc ebx / add esp,10h / cmp bx, ..") and once per frame
    // at the end of CPopulation::Update ("call / add esp,10h / add esp,x / ret")
    uint32_t start = img.One("E8 ?? ?? ?? ?? 43 83 C4 10 66 83 FB");
    if (!cap || !car || !start) return false;
    auto to = [&](uint32_t at) { return at + 5 + img.U32(at + 1); };
    uint32_t add = to(start), frame = 0;
    for (uint32_t h : img.Find("E8 ?? ?? ?? ?? 83 C4 10 83 C4 ?? C3")) if (to(h) == add) { if (frame) return false; frame = h; }
    // the per-frame car call sits right after the start-of-game burst in the same function (within 0x40 bytes)
    if (!frame || car < cap || car - cap > 0x40) return false;
    g_genCar = to(car); g_addPeds = add; g_genCarAt = car; g_addPedsAt = frame; g_carCapAt = cap + 6;
    g_carCap = g_cityLife >= 2 ? 120 : 60;
    g_numCars = img.Has(img.U32(cap + 2), 4) ? img.U32(cap + 2) : 0;
    // CTimer::m_FrameCounter (III 0x9412EC, VC 0xA0D898): only if this .exe uses it a lot; GenerationDistMultiplier from the removal code
    auto uses = [&](uint32_t v) { int n = 0; uint8_t k[4]; memcpy(k, &v, 4); for (size_t i = 0; i + 4 <= img.Data.size(); i++) if (memcmp(&img.Data[i], k, 4) == 0) n++; return n; };
    uint32_t fc = g_key == "gta3" ? 0x9412EC : 0xA0D898;
    g_frameNo = img.Has(fc, 4) && uses(fc) >= 10 ? fc : 0;
    if (!g_frameNo) Log("City fills: the frame counter wasn't found, slower");
    uint32_t at = g_key == "gta3" ? (LocateStayIii(img) ? g_stayCar + 31 : 0) : (LocateStayVc(img) ? g_vcCar + 12 : 0);
    if (at && img.Has(img.U32(at), 4)) g_genDist = img.U32(at);
    return true;
}
static bool ApplyFill()
{
    std::vector<uint8_t> a{ 0xE8 }; AddRel(a, g_genCarAt, (uint32_t)(uintptr_t)&MoreCars);
    std::vector<uint8_t> b{ 0xE8 }; AddRel(b, g_addPedsAt, g_fillSa ? (uint32_t)(uintptr_t)&MorePedsSa : (uint32_t)(uintptr_t)&MorePeds);
    if (g_genCarAt2) { std::vector<uint8_t> c{ 0xE8 }; AddRel(c, g_genCarAt2, (uint32_t)(uintptr_t)&MoreCars); if (!WriteCode(g_genCarAt2, c)) return false; }
    return WriteCode(g_genCarAt, a) && WriteCode(g_addPedsAt, b) && WriteCode(g_carCapAt, { g_carCap });
}

// ------------------------------------------------------------------
// III and Vice City: cars heavier and more planted (owner: "like weightless cardboard boxes"; mild first version)
// ------------------------------------------------------------------
// cHandlingDataMgr::LoadHandlingData reads each car line of handling.cfg into a tHandlingData, then calls
// ConvertDataToGameUnits(this, data) (III 0x5471E8, VC 0x5AB9D7). That call goes through ours, which changes the read
// values first: centre of mass 0.1 m lower (+0x24), suspension damping x1.4 (+0xB4), traction x1.1 (+0x30). Same layout in
// both games (checked against their parsers). handling.cfg on disk is untouched; applied before the game loads it.
static uint32_t g_convertFn;
static int g_handling;   // CTE_HANDLING: 0 normal, 1 heavy, 2 heaviest (launcher: Car handling)
// v0.17.10: towards GTA IV's feel (owner: still cardboard on Heaviest): heavier bodies (mass, and with it the turn mass
// the converter works out), softer springs (GTA IV's cars sit on soft suspension and roll), a little more damping so
// they don't bounce off bumps, more grip and less slide. Engine and brakes are accelerations in these games, so speed
// and stopping stay as they were; against other cars the ratio is the same (they're heavier too), against people,
// objects and the world the car is clearly heavier.
static float HlMass() { return g_handling >= 2 ? 2.0f : 1.5f; }
static float HlCom() { return g_handling >= 2 ? 0.15f : 0.1f; }
static float HlSpring() { return g_handling >= 2 ? 0.7f : 0.85f; }
static float HlDamp() { return g_handling >= 2 ? 1.25f : 1.1f; }
static float HlTrac() { return g_handling >= 2 ? 1.2f : 1.1f; }
static float HlLoss() { return g_handling >= 2 ? 0.85f : 0.92f; }
// Springs (III, VC): from v0.17.10 to v0.32.1 softer than Rockstar's (x0.7, "GTA IV's cars roll"), but with brakes 1.6 times as strong the nose went
// down to the road, rose at every start, and long cars scraped in turns; lower wheels instead (v0.32.1) didn't cure it (owner, 2026-12-31, the
// Idaho). Now x1.4 and more damping: with the stronger brakes the nose moves a little less than Rockstar's. Stiffer springs carry the car
// higher, so the wheels go up by that, less 1 cm: standing, it's as high as it was. SA keeps its own numbers (HlSpring), nothing was wrong there.
static bool RoadCar(int kind)
{
    // not III's boats, train, planes and RC car, not VC's (from 81 on: bikes, boats, aircraft)
    static const uint8_t iii[] = { 29, 33, 34, 35, 40, 49, 50, 51, 52 }, vice[] = { 31, 32, 33, 38, 40, 41 };
    bool vc = g_key == "gtavc";
    if (kind < 0 || kind > (vc ? 80 : 56)) return false;
    for (uint8_t no : iii) if (!vc && no == kind) return false;
    for (uint8_t no : vice) if (vc && no == kind) return false;
    return true;
}
static void Springs(uint8_t* h)
{
    float &force = *(float*)(h + 0xB0), &damp = *(float*)(h + 0xB4), &up = *(float*)(h + 0xB8), &down = *(float*)(h + 0xBC);
    if (!RoadCar(*(int*)h) || !(force > 0.1f && force < 10) || !(up - down > 0.05f && up - down < 2)) return;
    auto sinks = [](float f) { return (std::min)(1.0f, 1 / (4 * f)); };                      // of its travel, standing: a quarter of the weight on each
    float higher = (up - down) * (sinks(force) - sinks(force * 1.4f)), by = (std::max)(0.0f, higher - 0.01f);
    force *= 1.4f; damp *= 1.6f; up += by; down += by;
}
static void __fastcall HeavierCar(void* mgr, void*, uint8_t* h)
{
    *(float*)(h + 0x04) *= HlMass();
    *(float*)(h + 0x24) -= HlCom();
    Springs(h);
    *(float*)(h + 0x30) *= HlTrac();
    *(float*)(h + 0xA4) *= HlLoss();
    ((void (__fastcall*)(void*, void*, uint8_t*))(uintptr_t)g_convertFn)(mgr, nullptr, h);
}

// San Andreas: the car section of LoadHandlingData (0x5BD830, called with ecx = mod_HandlingManager 0xC2B9C8) fills
// m_aVehicleHandling[i] (+0x14, 0xE0 each, 210) and calls ConvertDataToGameUnits (0x6F5080) at 0x5BE44C. SA's layout:
// centre of mass z +0x1C, traction +0x28, suspension damping +0xB0 (the converter doesn't touch these three). SA's code
// changes are Late, so the data may already be loaded by then: the entries already there are changed in place, later ones
// go through the hooked call.
static uint32_t g_saHandling, g_saHandlingCount;
// Cars only: bikes (162 on), boats, planes and helicopters stay the game's (the schools are tuned for them).
static bool HeavySaCar(const uint8_t* h) { return *(const uint32_t*)h < 162; }
static void HeavierSa(uint8_t* h)
{
    if (!HeavySaCar(h)) return;
    *(float*)(h + 0x04) *= HlMass();
    *(float*)(h + 0x0C) *= HlMass();   // SA's turn mass is its own column
    *(float*)(h + 0x1C) -= HlCom();
    *(float*)(h + 0xAC) *= HlSpring();
    *(float*)(h + 0xB0) *= HlDamp();
    *(float*)(h + 0x28) *= HlTrac();
    *(float*)(h + 0xA4) *= HlLoss();
}
static void __fastcall HeavierCarSa(void* mgr, void*, uint8_t* h)
{
    HeavierSa(h);
    ((void (__fastcall*)(void*, void*, uint8_t*))(uintptr_t)g_convertFn)(mgr, nullptr, h);
}
// v0.17.11: the owner's SA log said "not applied" for this one (v0.17.10). The array (count + loader call) is all it
// needs now: the hooked convert call is used when it is found and still the game's own, else the entries are changed in
// place once they are loaded (watched for 60 s). Whatever is missing is logged.
static bool g_saHeavyDone;
static int g_saHeavyWhy;
static bool LocateHeavierSa(const Image& img, uint32_t& site)
{
    site = 0; g_saHeavyWhy = 0;
    uint32_t loader = img.One("81 EC FC 00 00 00 55 56 68");
    uint32_t cnt = img.One("68 ?? 00 00 00 6A 0E 68 ?? ?? ?? ?? 50 8B CF E8 ?? ?? ?? ?? 8B D0 69 D2 E0 00 00 00");
    if (!loader) { g_saHeavyWhy = 1; return false; }
    if (!cnt) { g_saHeavyWhy = 2; return false; }
    g_saHandlingCount = img.U32(cnt + 1);
    g_saHandling = 0;
    for (uint32_t a : img.Find("B9 ?? ?? ?? ?? E8"))
        if (CallTo(img, a + 5) == loader) { if (g_saHandling) { g_saHeavyWhy = 3; return false; } g_saHandling = img.U32(a + 1) + 0x14; }
    // v0.18.0: the Limit Adjuster (Detailed distance) moves the handling manager to its own memory and rewrites the
    // loader call's "mov ecx", so the array is wherever that says, not only inside the .exe ("not applied" up to v0.17)
    MEMORY_BASIC_INFORMATION mbi = {};
    bool there = g_saHandling && g_saHandlingCount > 0 && g_saHandlingCount < 400 && VirtualQuery((void*)(uintptr_t)g_saHandling, &mbi, sizeof mbi)
        && mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
        && (uintptr_t)mbi.BaseAddress + mbi.RegionSize >= (uintptr_t)g_saHandling + g_saHandlingCount * 0xE0;
    if (!there) { g_saHeavyWhy = 4; return false; }
    uint32_t m = img.One("55 8B CF E8 ?? ?? ?? ?? 8B 4C 24 34 51 E8");
    if (m)
    {
        uint32_t fn = CallTo(img, m + 3);
        auto head = img.At(fn, 7);
        static const uint8_t want[7] = { 0x51, 0x8B, 0x4C, 0x24, 0x08, 0xD9, 0x05 };
        if (head.size() == 7 && memcmp(head.data(), want, 7) == 0) { site = m + 3; g_convertFn = fn; }
    }
    return true;
}
static int HeavierSaInPlace()
{
    int done = 0;
    for (uint32_t i = 0; i < g_saHandlingCount; i++)
    {
        uint8_t* h = (uint8_t*)(uintptr_t)(g_saHandling + i * 0xE0);
        if (*(float*)(h + 4) == 0.0f || !HeavySaCar(h)) continue;
        HeavierSa(h);
        // already converted (0x6F5080): what the game worked out from the mass goes along: 1/mass, buoyancy, collision damage
        *(float*)(h + 0x08) = 1.0f / *(float*)(h + 4); *(float*)(h + 0x24) *= HlMass(); *(float*)(h + 0xC8) /= HlMass(); done++;
    }
    return done;
}
static bool ApplyHeavierSa(uint32_t site)
{
    if (site)
    {
        std::vector<uint8_t> w{ 0xE8 }; AddRel(w, site, (uint32_t)(uintptr_t)&HeavierCarSa);
        if (!WriteCode(site, w)) return false;
    }
    int done = HeavierSaInPlace();
    if (done) { g_saHeavyDone = true; Log("Heavier cars: %d already loaded, changed in place%s", done, site ? "" : " (the loader's convert call isn't the game's own: in place only)"); }
    else if (site) g_saHeavyDone = true;   // not loaded yet: the hooked call does them
    else Log("Heavier cars: handling loads later, changed then");
    return true;
}

// ------------------------------------------------------------------
// III: people and cars stay (City life Lively / Metropolis; owner: "they shouldn't vanish when I turn the camera")
// ------------------------------------------------------------------
// Cars, CCarCtrl::PossiblyRemoveVehicle (0x418571): on screen a car goes past 130 m x GenerationDistMultiplier, off screen
// past 50 m, so turning the camera removed every car behind. Now one radius for both, ours: 150 m x the multiplier (cars
// spawn at 120 m x). Peds, CPopulation::ManagePopulation (0x4F3F5D): removed past 65 m x (multiplier x the area's
// PedCreationDistMultiplier), off screen past 51 m x, and off screen past 25 m when not visible; now 100 m for all three.
// Peds were also created in view at 40-50 m x (CPopulation::Update 0x4F3A7D/0x4F3A94: the visible pop-in); now 60-75 m x.
// Each instruction gets its own constant (the game's literals are shared with unrelated code).
// v0.17.10: back to the game's own radii and creation distances. v0.17.2-v0.17.9 kept cars/peds to 150-200 m / 100 m and
// created them farther (cars 160 m, peds 60-75 m): GenerateOneRandomCar deletes a car it made on screen past
// ONSCREEN_DESPAWN_RANGE (120 m x) or closer than 100 m x, and CPopulation's creation needs nodes in its ring, so the city
// emptied (owner's video 2026-12-14: "ghost town"). Now only the off-screen removal is the on-screen one: cars to
// 130 m (III) / 120 m (VC) x, peds to 65 m x, whichever way the camera looks; creation untouched.
static float g_pedKeep = 65.0f;
static uint32_t g_stayPed, g_stayPedSpawn;
static bool LocateStayIii(const Image& img)
{
    g_stayCar = img.One("8A 83 ?? ?? 00 00 24 01 75 0D 8A 83 ?? ?? 00 00 C0 E8 03 24 01 74 0F D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? EB 07 90 D9 05");
    g_stayPed = img.One("E8 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DE C9 D8 5C 24 ?? DF E0 80 E4 05 80 FC 01 0F 84");
    g_stayPedSpawn = img.One("E8 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DE C9 D9 5C 24 08 E8 ?? ?? ?? ?? D9 05");
    if (!g_stayCar || !g_stayPed || !g_stayPedSpawn) return false;
    // the ped checks: "fld [65]" operand at +7, "fmul [51]" at +57, "fmul [25]" at +88
    static const float want[3] = { 65.0f, 51.0f, 25.0f };
    uint32_t at[3] = { g_stayPed + 7, g_stayPed + 57, g_stayPed + 88 };
    for (int i = 0; i < 3; i++) if (img.F32(img.U32(at[i])) != want[i]) return false;
    if (img.F32(img.U32(g_stayPedSpawn + 7)) != 50.0f || img.F32(img.U32(g_stayPedSpawn + 30)) != 40.0f) return false;
    if (img.F32(img.U32(g_stayCar + 25)) != 130.0f) return false;
    return true;
}
// Vice City, same idea: CCarCtrl::PossiblyRemoveVehicle (0x426196): 120 m x the multiplier when the car is on screen or
// new, else 40 m: the "else" jump (jae) goes, and the radius is ours. CPopulation::ManagePopulation: 65 m x, off screen
// 51 m x, then 25 m (0x53DD2A, 0x53DE0A, 0x53DEDA). Created in view at 40-50 m x (CPopulation::Update 0x53E979).
static uint32_t g_vcPed[3], g_vcSpawn;
static bool LocateStayVc(const Image& img)
{
    g_vcCar = img.One("39 C2 73 0E D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? EB 06 D9 05");
    g_vcPed[0] = img.One("D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? D8 4C 24 3C D8 5C 24 34");
    g_vcPed[1] = img.One("D9 05 ?? ?? ?? ?? D8 4C 24 40 D8 0D ?? ?? ?? ?? D8 5C 24 34");
    g_vcPed[2] = img.One("D9 05 ?? ?? ?? ?? D8 4C 24 44 D8 5C 24 34");
    g_vcSpawn = img.One("D9 05 ?? ?? ?? ?? D8 C9 D8 4C 24 0C 50 D9 1C 24 D9 05 ?? ?? ?? ?? D8 C9");
    if (!g_vcCar || !g_vcPed[0] || !g_vcPed[1] || !g_vcPed[2] || !g_vcSpawn) return false;
    static const float ped[3] = { 65.0f, 51.0f, 25.0f };
    for (int i = 0; i < 3; i++) if (img.F32(img.U32(g_vcPed[i] + 2)) != ped[i]) return false;
    return img.F32(img.U32(g_vcCar + 6)) == 120.0f && img.F32(img.U32(g_vcSpawn + 2)) == 50.0f && img.F32(img.U32(g_vcSpawn + 18)) == 40.0f;
}
static bool ApplyStayVc()
{
    auto addr = [](uint32_t at, float* f) { std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)f); return WriteCode(at, w); };
    bool ok = WriteCode(g_vcCar + 2, { 0x90, 0x90 });
    for (int i = 1; i < 3; i++) ok = ok && addr(g_vcPed[i] + 2, &g_pedKeep);
    return ok;
}
// San Andreas: CCarCtrl::PossiblyRemoveVehicle (0x4250DE) keeps on-screen cars to 170 m x GenerationDistMultiplier but
// off-screen ones only to 45 m (an immediate): now 150 m. CPopulation::ManagePed (0x6120F2): 65 m x, off screen 54.5 m x,
// then 25 m: now 100 m for all three (own constant; SA's literals are shared). Creation, CPopulation::Update (0x615D23):
// AddToPopulation(10, 50.5 x PedCreationDistMultiplier, 10, 50.5 x) for both rings, so peds could appear 10 m away in
// view; now 60-75 m x, like III/VC.
static uint32_t g_saCar, g_saPed, g_saSpawn;
static bool LocateStaySa(const Image& img)
{
    g_saCar = img.One("C7 44 24 34 00 00 34 42 EB 10 D9 05");
    g_saPed = img.One("E8 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? D8 0D ?? ?? ?? ?? D8 5C 24 04 DF E0 F6 C4 05 0F 8B ?? ?? ?? ?? F6 86 70 04 00 00 40 75 ?? E8");
    g_saSpawn = img.One("E8 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? 51 D9 1C 24 68 00 00 20 41 E8 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? 51 D9 1C 24 68 00 00 20 41 E8");
    if (!g_saCar || !g_saPed || !g_saSpawn) return false;
    if (img.F32(img.U32(g_saSpawn + 7)) != 50.5f || img.F32(img.U32(g_saSpawn + 27)) != 50.5f) return false;
    return img.F32(img.U32(g_saPed + 13)) == 65.0f && img.F32(img.U32(g_saPed + 54)) == 54.5f && img.F32(img.U32(g_saPed + 80)) == 25.0f;
}
static bool ApplyStaySa()
{
    auto addr = [](uint32_t at, float* f) { std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)f); return WriteCode(at, w); };
    std::vector<uint8_t> keep; Add32(keep, 0x428C0000);   // 70.0f; 150 up to v0.23.3: a crowd of unseen cars behind the player, out where the ground may not be loaded
    std::vector<uint8_t> minDist; Add32(minDist, 0x42700000);   // 60.0f
    (void)minDist;
    return WriteCode(g_saCar + 4, keep) && addr(g_saPed + 54, &g_pedKeep) && addr(g_saPed + 80, &g_pedKeep);
}
static bool ApplyStayIii()
{
    auto addr = [](uint32_t at, float* f) { std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)f); return WriteCode(at, w); };
    return WriteCode(g_stayCar + 21, { 0x90, 0x90 }) && addr(g_stayPed + 57, &g_pedKeep) && addr(g_stayPed + 88, &g_pedKeep);
}

// ------------------------------------------------------------------
// III and Vice City: more people and cars than gta3.ini's 3x (City life Lively and Metropolis)
// ------------------------------------------------------------------
// CIniFile::LoadIniFile (CGame::Initialise) reads gta3.ini's ped and car multipliers and clamps each to 0.5..3, then sets
// MaxNumberOfPedsInUse = 25 x (VC: and 40 x indoors) and MaxNumberOfCarsInUse = 12 x; AddToPopulation and
// GenerateOneRandomCar also multiply by them. The clamp's top (4 loads of the 3.0, III 0x618318, VC 0x6DBA24) reads ours,
// 4.0; the launcher writes up to 4.0 (Metropolis): 100 peds, 48 cars, within the games' pools (140 peds, 110 vehicles).
static float g_iniMax = 4.0f;
static std::vector<uint32_t> g_iniMaxAt;
static bool LocateIniMax(const Image& img)
{
    uint32_t f = img.One("68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 C3 59 85 DB 59 0F 84 F5 00 00 00 68 C8 00 00 00");
    if (!f) return false;
    g_iniMaxAt.clear();
    uint32_t k = 0;
    for (uint32_t m : img.Find("D9 05 ?? ?? ?? ?? D8 D9 DF E0 80 E4 05 80 FC 01 75 08 D9 05 ?? ?? ?? ?? DD D9"))
    {
        if (m < f || m > f + 0x140) continue;
        for (uint32_t at : { m + 2, m + 20 })
        {
            uint32_t a = img.U32(at);
            if ((k && a != k) || img.F32(a) != 3.0f) return false;
            k = a; g_iniMaxAt.push_back(at);
        }
    }
    return g_iniMaxAt.size() == 4;
}
static bool ApplyIniMax()
{
    for (uint32_t at : g_iniMaxAt) { std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)&g_iniMax); if (!WriteCode(at, w)) return false; }
    return true;
}

// ------------------------------------------------------------------
// III and Vice City: traffic out of view isn't thrown away (City life Lively / Metropolis)
// ------------------------------------------------------------------
// CCarCtrl::PossiblyRemoveVehicle has a second removal after the distance one (re3/reVC): a random car that is out of
// view, more than 25 m (VC 22 m) away, not waiting at a light and older than 5 s ("cmp eax, 1388h / jbe") is deleted on
// the spot. So every car the camera wasn't looking at vanished within seconds, whatever the keep radius: the city only
// had cars in front of the camera (owner's video, 2026-12-14: "still too empty"). The jbe becomes a jmp: out-of-view
// cars now go only past the keep radius (130 m / 120 m x GenerationDistMultiplier, see "stay" above).
static uint32_t LocateOffscreenCleanup(const Image& img)
{
    return img.One("A1 ?? ?? ?? ?? 2B 83 ?? 01 00 00 3D 88 13 00 00 0F 86");
}

// III and Vice City: CIniFile::LoadIniFile sets MaxNumberOfPedsInUse (25 x gta3.ini's multiplier; VC also the interior
// one, 40 x) and MaxNumberOfCarsInUse (12 x): with gta3.ini's 4.0, 100 peds and 48 cars in all, parked, mission and
// police cars included. City life holds them higher (every 50 ms, only ever raising them): Lively 120 peds / 70 cars,
// Metropolis 250 / 150 with the Limit Adjuster loaded (Detailed distance on: its pools grow), else within the games' own
// pools (140 peds, 110 vehicles): 125 / 95.
static std::vector<uint32_t> g_maxPedsAt;
static uint32_t g_maxCarsAt;
static int g_maxPeds, g_maxCars;
static bool LocateMaxInUse(const Image& img)
{
    uint32_t f = img.One("68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 C3 59 85 DB 59 0F 84 F5 00 00 00 68 C8 00 00 00");
    if (!f) return false;
    // the results go out as "mov eax, [esp+8] / mov [var], eax": peds (VC: then interior peds), then cars
    std::vector<uint32_t> st;
    for (uint32_t m : img.Find("8B 44 24 08 A3"))
        if (m > f && m < f + 0x200) st.push_back(img.U32(m + 5));
    if (st.size() != 2 && st.size() != 3) return false;
    for (uint32_t a : st) { if (!img.Has(a, 4)) return false; }
    g_maxPedsAt.assign(st.begin(), st.end() - 1);
    g_maxCarsAt = st.back();
    return true;
}
static void HoldMaxInUse()
{
    // the Limit Adjuster loads after us (plugins load by name): asked here, not when found
    bool big = GetModuleHandleA("III.VC.SA.LimitAdjuster.asi") != nullptr;
    g_maxPeds = g_cityLife >= 2 ? (g_farOn ? 140 : 110) : 70;   // 250 / 120 up to v0.19: too many people (owner, 2026-12-17)
    g_maxCars = g_cityLife >= 2 ? (big ? (g_farOn ? 200 : 150) : 95) : 70;
    for (uint32_t a : g_maxPedsAt) { int v; if (Peek(a, &v, 4) && v > 0 && v < g_maxPeds) Poke(a, &g_maxPeds, 4); }
    int v; if (g_maxCarsAt && Peek(g_maxCarsAt, &v, 4) && v > 0 && v < g_maxCars) Poke(g_maxCarsAt, &g_maxCars, 4);
}
static bool g_maxHeld;

// ------------------------------------------------------------------
// III: Esc pauses cutscenes (owner: Esc did nothing in them)
// ------------------------------------------------------------------
// CMenuManager::Process (0x485100) returns at once while TheCamera reports a screen fade (CCamera::GetScreenFadeStatus,
// 0x46B9C0; the save menu aside), and in cutscenes it does, so Esc never reached the menu. During a cutscene
// (CCutsceneMgr::ms_running, 0x95CCF5) that check now reads "no fade": the menu opens and stops the game's clock, which
// the cutscene runs on. Open question for the owner's test: the cutscene's sound stream while paused.
static uint32_t g_fadeFn, g_csRunning, g_wideReal;
static volatile uint8_t g_wideForMenu;
static uint8_t* PlayerPed();   // play.inl
static int __fastcall FadeForMenu(void* cam, void*)
{
    // v0.19: whenever a game is running, not only in cutscenes (owner: Esc always pauses, also in scripted scenes)
    if (*(uint8_t*)(uintptr_t)g_csRunning || PlayerPed()) return 0;
    return ((int (__fastcall*)(void*, void*))(uintptr_t)g_fadeFn)(cam, nullptr);
}

// San Andreas, quick load: the films are skipped the way a key press skips them (WndProc: GS_LOGO_MPEG 2 -> 3,
// GS_INTRO_MPEG 4 -> 5), by a small thread that watches gGameState from the start (owner, 2026-12-14: the Late table
// patch came too late, the films played). Data only, no code changed early (SA's rule).
static volatile int* g_saState;
// v0.17.11, the copyright screen (owner: "the splash isn't skipped"): GS_FRONTEND_LOADING (5) fades it in
// (CLoadingScreen::DoPCTitleFadeIn, 50 frames) and GS_FRONTEND_LOADED (6) holds it and fades it out (DoPCTitleFadeOut,
// 200 + 50 frames, ~4 s). For a quick load the first call goes and the second becomes what gta-reversed's fast loader
// does (SkipCopyrightSplash): copyright as the current splash, the next one faded in from black. The two calls are changed
// by the watcher as soon as the game's state machine runs (state 1+: every plugin has loaded by then), before state 5.
// v0.19 (owner: "the splash twice, then the game without loading"): the copyright picture stayed up for the whole load, because
// CLoadingScreen::NewChunkLoaded (0x590D00) only goes on to the loading pictures after 5.5 s. Now the first loading picture is
// the current one from the start, with the bar counting from 0.
static uint32_t g_saFadeInSite, g_saFadeOutSite, g_saFadeNext, g_saSplash, g_saBarFrom;
static void __cdecl SaSkipCopyright()
{
    *(uint8_t*)(uintptr_t)g_saFadeNext = g_saBarFrom ? 0 : 1;
    *(int*)(uintptr_t)g_saSplash = g_saBarFrom ? 1 : 0;
    if (g_saBarFrom) *(int*)(uintptr_t)g_saBarFrom = 0;
}
static bool LocateSaCopyright(const Image& img)
{
    uint32_t in = img.One("53 57 E8 ?? ?? ?? ?? 83 C4 08 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 75 06 89 3D");
    uint32_t out = img.One("C7 05 ?? ?? ?? ?? 07 00 00 00 E8 ?? ?? ?? ?? E9");
    uint32_t fn = img.One("51 56 C6 05 ?? ?? ?? ?? 01 C7 05 ?? ?? ?? ?? 00 00 00 00 C6 05 ?? ?? ?? ?? 01 BE C8 00 00 00");
    if (!in || !out || !fn || CallTo(img, out + 10) != fn || img.U32(out + 2) != (uint32_t)(uintptr_t)g_saState) return false;
    g_saFadeInSite = in + 10; g_saFadeOutSite = out + 10;
    g_saFadeNext = img.U32(fn + 4); g_saSplash = img.U32(fn + 11);
    uint32_t chunk = img.One("51 A0 ?? ?? ?? ?? 84 C0 74 7A A1 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 40 83 F9 FF A3");
    g_saBarFrom = chunk && img.Has(img.U32(chunk + 17), 4) ? img.U32(chunk + 17) : 0;
    return img.Has(g_saFadeNext, 1) && img.Has(g_saSplash, 4);
}
// The loading tune (owner: "no music while loading"): it plays at the effects fader's level, which the main menu raises
// while it is shown (CAudioEngine::ServiceLoadingTune: +0.005 a call, to 1.0). A quick load leaves the menu at once, so
// the tune started silent. Before the load starts ours calls it 200 times (gta-reversed's fast loader does the same).
static uint32_t g_saTuneFn, g_saAudio;
static bool LocateSaTune(const Image& img)
{
    uint32_t f = img.One("B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? D9 44 24 04 D8 D9 DF E0 F6 C4 41 75 17 D8 05");
    uint32_t a = img.One("C7 05 ?? ?? ?? ?? 08 00 00 00 0F 84 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8");
    if (!f || !a) return false;
    g_saTuneFn = f; g_saAudio = img.U32(a + 17);
    return img.Has(g_saAudio, 4);
}
static void SaTuneUp()
{
    if (!g_saTuneFn) return;
    for (int i = 0; i < 200; i++) ((void (__thiscall*)(void*, float))(uintptr_t)g_saTuneFn)((void*)(uintptr_t)g_saAudio, 1.0f);
}
static DWORD WINAPI SaFilmWatch(LPVOID)
{
    bool patched = false;
    for (int i = 0; i < 6000; i++)   // up to a minute
    {
        int st = *g_saState;
        if (!patched && st >= 1 && g_saFadeInSite)
        {
            patched = true;
            bool a = st < 5 && WriteCode(g_saFadeInSite, { 0x90, 0x90, 0x90, 0x90, 0x90 });
            std::vector<uint8_t> w{ 0xE8 }; AddRel(w, g_saFadeOutSite, (uint32_t)(uintptr_t)&SaSkipCopyright);
            bool b = st < 6 && WriteCode(g_saFadeOutSite, w);
            Log("Quick load: copyright screen %s (fade in %s, hold and fade out %s; state %d)", a && b ? "skipped" : "partly skipped", a ? "gone" : "kept", b ? "gone" : "kept", st);
        }
        if (st == 2) *g_saState = 3;        // logo film playing: on to the intro (exactly what a key press does)
        else if (st == 4) *g_saState = 5;   // intro film playing: on to GS_INIT_ONCE
        else if (st >= 6) return 0;
        Sleep(st >= 1 ? 1 : 10);
    }
    return 0;
}

// ------------------------------------------------------------------
// III and Vice City: quick load. Play goes straight into the latest save: no intro films, no menu (owner's wish).
// ------------------------------------------------------------------
// The launcher picks the newest GTA3sfN.b / GTAVCsfN.b and passes N in CTE_QUICKLOAD (0 or unset = normal start: the Quick load
// switch off, or no saves). Intros: the game-state machine's first step, GS_START_UP -> GS_INIT_LOGO_MPEG (1), goes to
// GS_INIT_ONCE (5) instead, skipping both films (the same steps a key press takes in the WndProc: 2->3, 4->5). Load: when
// the frontend first shows its main menu (FEM_MM: III page 51, VC page 29; menu active: III +0x111, VC +0x38), we set
// the menu's save slot and its page to "loading" (FET_LG: III 14, VC 12); the menu's own code then runs as if Load game
// had been chosen there (CheckSlotDataValid, want-to-restart, want-to-load). Done once per start.
struct QuickLoadAt { uint32_t menu, pageOff, slotOff, activeOff; int mainPage, loadPage; };
static QuickLoadAt g_ql;
static int g_quickSlot;           // 1..8, 0 = off
static bool g_qlArmed, g_qlSet;
static int g_thisSlot, g_loadPageSlot;   // reload.inl: the slot this game was loaded from (0 = a new game); the one seen on the menu's "loading" page
static DWORD g_qlSetAt;
static bool ShowPictures();       // play.inl: San Andreas' loading pictures
static int g_coverLeft = -1;      // play.inl: frames still drawn black once the load is asked for

static bool PageIs(const Image& img, uint32_t screens, uint32_t stride, int page, const char* key)
{
    auto b = img.At(screens + stride * page, strlen(key) + 1);
    return b.size() == strlen(key) + 1 && memcmp(b.data(), key, b.size()) == 0;
}
static bool LocateQuickLoad(const Image& img, bool vc)
{
    QuickLoadAt q;
    if (vc)
    {
        uint32_t f = img.One("53 55 89 CD 8B 85 ?? ?? 00 00 8B 95 ?? ?? 00 00 83 E8 0C 0F 84");
        uint32_t l = img.One("FF B5 ?? ?? 00 00 E8 ?? ?? ?? ?? 84 C0 59 74 ?? 80 7D ?? 00 75 ?? B9");
        if (!f || !l || f + 25 + img.U32(f + 21) != l) return false;
        q.pageOff = img.U32(f + 6); q.loadPage = img.B(f + 18); q.slotOff = img.U32(l + 2); q.menu = img.U32(l + 23);
        q.activeOff = 0x38; q.mainPage = 29;
        if (!PageIs(img, 0x6D8B70, 0xE2, q.mainPage, "FEM_MM") || !PageIs(img, 0x6D8B70, 0xE2, q.loadPage, "FET_LG")) return false;
    }
    else
    {
        uint32_t m = img.One("83 BD ?? ?? 00 00 0E 0F 85 ?? ?? ?? ?? 8B 85 ?? ?? 00 00 50 E8");
        if (!m || img.B(m + 0x5F) != 0xB9) return false;
        q.pageOff = img.U32(m + 2); q.loadPage = img.B(m + 6); q.slotOff = img.U32(m + 15); q.menu = img.U32(m + 0x60);
        q.activeOff = 0x111; q.mainPage = 51;
        if (!PageIs(img, 0x611930, 0x184, q.mainPage, "FEM_MM") || !PageIs(img, 0x611930, 0x184, q.loadPage, "FET_LG")) return false;
    }
    if (q.pageOff > 0x800 || q.slotOff > 0x800) return false;
    g_ql = q;
    return true;
}
// San Andreas: CMenuManager::ProcessFileActions (FrontEndMenuManager 0xBA6748) loads when the page (byte +0x15D) is 13
// (FET_LG, "loading"): one frame to start, then CheckSlotDataValid(slot = byte +0x15F) and the load. Main menu: page 34
// (FEM_MM); menu active: +0x5C. Page and slot are bytes here.
static bool g_qlBytes;
static bool LocateQuickLoadSa(const Image& img)
{
    uint32_t f = img.One("51 53 56 8B F1 0F BE 86 ?? ?? 00 00 83 E8 0D 0F 84");
    uint32_t l = img.One("0F BE 86 ?? ?? 00 00 50 E8 ?? ?? ?? ?? 83 C4 04 84 C0 74 ?? 8A 86");
    if (!f || !l || img.Find("B9 48 67 BA 00 E8").size() < 5) return false;
    QuickLoadAt q;
    q.menu = 0xBA6748; q.pageOff = img.U32(f + 8); q.loadPage = img.B(f + 14); q.slotOff = img.U32(l + 3);
    q.activeOff = 0x5C; q.mainPage = 34;
    if (!PageIs(img, 0x8CE008, 0xE2, q.mainPage, "FEM_MM") || !PageIs(img, 0x8CE008, 0xE2, q.loadPage, "FET_LG")) return false;
    if (q.pageOff > 0x800 || q.slotOff > 0x800) return false;
    g_ql = q; g_qlBytes = true;
    return true;
}
// III and Vice City: no echo in the pause menu (Next #8). With EAX the game sets the Miles 3D provider's room type once, to 8
// (EAX's "cave"), at start (III 0x565840, VC 0x5D8E50: AIL_set_3D_room_type(provider, 8) when EAX is in use), so the menu's
// own sounds and the tail of the game's ring like in a cave. While the menu is open the room is 1 ("padded cell": almost
// no reverb); back to 8 when it closes. Called from TweaksFrame on the game's thread.
// v0.19 (owner: still heard in III's menu and loading screens): the room type is only used without EAX 3; with DSOAL's EAX 3 the
// game sets how much of each sound goes to the reverb (AIL_set_3D_sample_effects_level, through its import). That import is
// ours now: 0 while the menu is open or no game is running, and what is already playing is set to 0 when that starts.
static uint32_t g_echoFlag, g_echoProvider, g_echoMenu, g_echoActiveOff, g_echoImport, g_echoSamples;
static uint8_t* PlayerPed();   // play.inl
static bool EchoDry() { return ((uint8_t*)(uintptr_t)g_echoMenu)[g_echoActiveOff] != 0 || !PlayerPed(); }
static void (__stdcall* oEffectsLevel)(void*, float);
static void __stdcall EffectsLevel(void* sample, float level) { oEffectsLevel(sample, EchoDry() ? 0.0f : level); }
static bool g_echoArmed;
static bool LocateEcho(const Image& img, bool vc)
{
    uint32_t m = img.One("83 3D ?? ?? ?? ?? 00 74 31 A1 ?? ?? ?? ?? 6A 08 50 FF 15");
    if (!m) return false;
    QuickLoadAt keep = g_ql; bool bytes = g_qlBytes;
    bool menu = LocateQuickLoad(img, vc);
    if (menu) { g_echoMenu = g_ql.menu; g_echoActiveOff = g_ql.activeOff; }
    g_ql = keep; g_qlBytes = bytes;
    if (!menu) return false;
    g_echoFlag = img.U32(m + 2); g_echoProvider = img.U32(m + 10);
    // "mov eax, [samples + ebx*4] / push [wet or dry] / push eax / call [import]" in SetChannelReverbFlag
    uint32_t e = img.One(vc ? "8B 04 9D ?? ?? ?? ?? FF 35 ?? ?? ?? ?? 50 FF 15 ?? ?? ?? ?? 83 C4 08 5B C2 08 00" : "8B 04 9D ?? ?? ?? ?? FF 35 ?? ?? ?? ?? 50 FF 15 ?? ?? ?? ?? 83 C4 08 5B C2 08 00");
    g_echoImport = e ? img.U32(e + 16) : 0; g_echoSamples = e ? img.U32(e + 3) : 0;
    return true;
}
// v0.20 (owner: III's menu still echoes): with EAX 3 the room itself is a set of numbers the game hands to Miles ("EAX all parameters":
// 28 of them, the 4th is the room's level), and III's stays on in the menu. That call is ours: dry = the same room at no level at all;
// what the game last asked for comes back with the game.
static int (__stdcall* oProviderPref)(void*, const char*, const void*);
static int32_t g_room[28];
static bool g_roomKnown;
static const char RoomKey[] = "EAX all parameters";
static void SetRoom(void* provider, bool dry)
{
    if (!oProviderPref || !provider || (!dry && !g_roomKnown)) return;
    static const int32_t plain[28] = { 0, 0x40F00000, 0x3F800000, -10000, -100, 0, 0x3FBEB852, 0x3F547AE1, 0x3F800000, -10000, 0x3BE56042, 0, 0, 0, -10000, 0x3C343958, 0, 0, 0, 0x3E800000, 0, 0x3E800000, 0, (int32_t)0xC0A00000, 0x459C4000, 0x437A0000, 0, 0x3F };
    int32_t r[28];
    memcpy(r, g_roomKnown ? g_room : plain, sizeof r);
    if (dry) { r[3] = -10000; r[9] = -10000; r[14] = -10000; }
    oProviderPref(provider, RoomKey, r);
}
static int __stdcall ProviderPref(void* provider, const char* name, const void* value)
{
    if (!name || !value || strcmp(name, RoomKey) != 0) return oProviderPref(provider, name, value);
    memcpy(g_room, value, sizeof g_room); g_roomKnown = true;
    if (!EchoDry()) return oProviderPref(provider, name, value);
    SetRoom(provider, true);
    return 0;
}
static void HookRoom()
{
    HMODULE m = GetModuleHandleA("mss32.dll");
    void* f = m ? (void*)GetProcAddress(m, "_AIL_set_3D_provider_preference@12") : nullptr;
    MH_STATUS s = MH_Initialize();
    if (!f || (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED) || MH_CreateHook(f, (void*)&ProviderPref, (void**)&oProviderPref) != MH_OK || MH_EnableHook(f) != MH_OK)
    { oProviderPref = nullptr; Log("Pause echo: couldn't take the room's settings"); }
}
static void EchoFrame()
{
    if (!g_echoArmed) return;
    if (g_echoImport && !oEffectsLevel && *(uint32_t*)(uintptr_t)g_echoImport)
    {
        uint32_t was = *(uint32_t*)(uintptr_t)g_echoImport;
        std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)&EffectsLevel);
        oEffectsLevel = (void (__stdcall*)(void*, float))(uintptr_t)was;
        if (!WriteCode(g_echoImport, w)) { g_echoImport = 0; Log("Pause echo: couldn't take the reverb level call"); }
    }
    bool dry = EchoDry();
    void* provider = *(void**)(uintptr_t)g_echoProvider;
    bool eax = *(int*)(uintptr_t)g_echoFlag && provider;
    static bool dryWas, eaxWas;
    static void* providerWas;
    bool fresh = eax && (!eaxWas || provider != providerWas);   // the sound card's provider was opened (again): it starts with the game's room
    if (dry && (!dryWas || fresh) && oEffectsLevel)
        for (int i = 0; i < 28; i++) { void* s = *(void**)(uintptr_t)(g_echoSamples + 4 * i); if (s) oEffectsLevel(s, 0.0f); }
    bool change = eax && (dry != dryWas || (fresh && dry));
    dryWas = dry; eaxWas = eax; providerWas = provider;
    if (!change) return;
    static int logged;
    if (logged < 2) { logged++; Log("Pause echo: room %s, provider %p", dry ? "dry" : "the game's", provider); }
    // With EAX 3 the game only ever uses the numbers, never a room type. Choosing a type brings that room's own numbers, its level
    // included, over ours (until v0.23 the menu got "padded cell" and the game "cave" that way): only without EAX 3, and before the numbers.
    if (!g_roomKnown)
    {
        static void (__stdcall* setRoom)(void*, int) = nullptr;
        if (!setRoom)
        {
            HMODULE mss = GetModuleHandleA("mss32.dll");
            if (mss) setRoom = (void (__stdcall*)(void*, int))GetProcAddress(mss, "_AIL_set_3D_room_type@8");
            if (!setRoom) { g_echoArmed = false; Log("Pause echo: mss32's AIL_set_3D_room_type not found"); return; }
        }
        setRoom(provider, dry ? 1 : 8);
    }
    SetRoom(provider, dry);
}

// ------------------------------------------------------------------
// III and Vice City: no "Converting textures to optimal format for your video card" screen (owner, 2026-12-17)
// ------------------------------------------------------------------
// On the first start (CStreaming::Init, no models\txd.img yet) CreateTxdImageForVideoCard converts 850 / 1385 texture files and
// draws that screen before each one (call at III 0x592D47, VC 0x61DAAF: "push "CVT_MSG" / push count / push i / call"),
// which is also what makes it slow: a frame each. The call goes through ours: no drawing, only Windows' messages looked
// at now and then so the window doesn't count as hung. The conversion itself stays (same textures). Its errors use
// other calls and still show.
static void __cdecl QuietConversion(uint32_t i, uint32_t count, const char*)
{
    if (i % 16 == 0) { MSG m; PeekMessageA(&m, nullptr, 0, 0, PM_NOREMOVE); }
    if (i + 1 == count) Log("Textures: %u files converted", count);
}
static uint32_t LocateConversion(const Image& img)
{
    uint32_t key = img.One("43 56 54 5F 4D 53 47 00");   // "CVT_MSG"
    if (!key) return 0;
    char pat[64];
    sprintf_s(pat, "68 %02X %02X %02X %02X 68 ?? ?? 00 00 53 89 5C 24 ?? E8", key & 0xFF, (key >> 8) & 0xFF, (key >> 16) & 0xFF, key >> 24);
    uint32_t m = img.One(pat);
    return m ? m + 15 : 0;
}

// ------------------------------------------------------------------
// San Andreas: the Stats page without a player (crash on the owner's first start, 2026-12-17)
// ------------------------------------------------------------------
// "0xC0000005 at 0x55AB0F, EAX = 0": CStats::ConstructStatLine reads the player's health through CWorld::Players[0].m_pPed
// (0xB7CD98) and nobody checks it. The Stats page is page 0, so a frame drawn with the menu up and no game loaded ends there.
// Its four calls go through ours: no player, no lines.
static uint32_t g_statFn, g_statPed;
static std::vector<uint32_t> g_statAt;
static int __cdecl StatLine(int line, int page)
{
    if (!*(void**)(uintptr_t)g_statPed)
    {
        static bool told;
        if (!told) { told = true; Log("Stats page drawn with no game loaded: left empty"); }
        return 0;
    }
    return ((int (__cdecl*)(int, int))(uintptr_t)g_statFn)(line, page);
}
static bool LocateStatLine(const Image& img)
{
    auto sites = img.Find("50 68 9F 86 01 00 E8");   // ConstructStatLine(99999, page): "how many lines?"
    uint32_t ped = img.One("3B F5 0F 85 ?? ?? ?? ?? A1 ?? ?? ?? ?? D9 80 48 05 00 00 E8");
    if (sites.empty() || !ped) return false;
    g_statFn = CallTo(img, sites[0] + 6); g_statPed = img.U32(ped + 9);
    if (!img.Has(g_statFn, 8) || !img.Has(g_statPed, 4)) return false;
    g_statAt.clear();
    for (uint32_t a : img.Find("E8 ?? ?? ?? ??")) if (CallTo(img, a) == g_statFn) g_statAt.push_back(a);
    return g_statAt.size() >= 2 && g_statAt.size() <= 8;
}
static bool ApplyStatLine()
{
    bool ok = true;
    for (uint32_t a : g_statAt) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, a, (uint32_t)(uintptr_t)&StatLine); ok = WriteCode(a, w) && ok; }
    return ok;
}

// Called on every Present (the game's own thread)
static void PlayFrame();   // play.inl
static void FillStart();
static void OldShadowsFrame();
void TweaksFrame()
{
    FillStart();
    OldShadowsFrame();
    PlayFrame();
    EchoFrame();
    if (!g_qlArmed) return;
    uint8_t* menu = (uint8_t*)(uintptr_t)g_ql.menu;
    if (g_qlSet && GetTickCount() - g_qlSetAt > 30000) { g_qlArmed = false; return; }
    if (!menu[g_ql.activeOff]) return;
    int page = g_qlBytes ? (int)(int8_t)menu[g_ql.pageOff] : *(int*)(menu + g_ql.pageOff);
    if (g_qlSet) { if (page != g_ql.mainPage && page != g_ql.loadPage) g_qlArmed = false; return; }
    if (page != g_ql.mainPage) return;
    if (g_qlBytes) { menu[g_ql.slotOff] = (uint8_t)(g_quickSlot - 1); menu[g_ql.pageOff] = (uint8_t)g_ql.loadPage; }
    else { *(int*)(menu + g_ql.slotOff) = g_quickSlot - 1; *(int*)(menu + g_ql.pageOff) = g_ql.loadPage; }
    g_thisSlot = g_loadPageSlot = g_quickSlot;
    if (g_qlBytes) ShowPictures();
    g_qlSet = true; g_qlSetAt = GetTickCount(); g_coverLeft = g_qlBytes ? 2 : 3;   // the menu's own frames before the load
    if (g_qlBytes) SaTuneUp();
    Log("Quick load: loading slot %d", g_quickSlot);
}

// ------------------------------------------------------------------
// III and Vice City: autosave after each story mission, into a free save slot (never over one of the player's saves)
// ------------------------------------------------------------------
// REGISTER_MISSION_PASSED (strncpy into CStats::LastMissionPassedName, then MissionsPassed++) marks an autosave as due.
// CTheScripts::Process's call in CGame::Process (the only call with calls right before and after it) goes through ours:
// after the scripts, once the player is off the mission (IsPlayerOnAMission), on foot (the games don't save a player
// sitting in a vehicle), not wasted or busted, for 3 s in a row, the game's own C_PcSave::SaveSlot writes the save. Slot:
// the one already holding our autosave, else the highest empty one; slots with the player's saves are never touched
// (status 0 = save, 1 = empty, 2 = corrupt, read by C_PcSave::PopulateSlotInfo). Our save is named "Autosave": the
// header name comes from TheText.Get(LastMissionPassedName) in GenericSave, and that call goes through ours. The safehouse
// save's "pass 6 hours" step (DoGameSpecificStuffBeforeSave: CGameLogic::PassTime(360), stamina, TidyUpMemory) is
// skipped for an autosave. The script's other calls (game start, loading a save) cancel a due autosave, so loading an older
// game never overwrites the autosave.
struct AutoSaveAt
{
    uint32_t passSite, strncpyFn, scriptsFn, replay, onMission, focus, players, stride, wb, inVeh;
    uint32_t saveSlot, helper, populate, beforeSite, beforeFn, nameSite, textGet, slots, names;
    std::vector<uint32_t> otherSites; uint32_t frameSite;
    bool iiiReturns = false;                    // III's SaveSlot: 1 = saved
    uint32_t missions = 0;                      // III/VC: CStats::MissionsPassed
    uint32_t area = 0;                          // VC: CGame::currArea, 1 = the hotel
    bool sa = false; uint32_t findVeh = 0;
    uint32_t helpState = 0, helpNew = 0, helpLast = 0;   // CHud: 0 = nothing in the help box; the message set last; the one shown last
    uint32_t help = 0;                          // CHud::SetHelpMessage: "Autosaved" in the help box (0 = not found)      // San Andreas: char names 0x104 apart, FindPlayerVehicle(-1, false), health
};
static AutoSaveAt g_as;
static bool g_asPending, g_asSaving, g_asFullLogged;
// A moment kept as a number, 0 = none. Never "now | 1": that can lie a millisecond ahead, "now - then" is then 49 days, and what should wait a minute
// is over at once: "Autosaved" was dropped about every other time (found 2026-12-31).
static DWORD Stamp(DWORD now) { return now ? now : 1; }
static DWORD g_asSince, g_asSaid;

static char* __cdecl AsPassed(char* d, const char* s, size_t n)
{
    g_asPending = true; g_asSince = 0;
    return ((char* (__cdecl*)(char*, const char*, size_t))(uintptr_t)g_as.strncpyFn)(d, s, n);
}
static void StateLoaded();                      // state.inl, below
static void KeepMoment(uint8_t* me);
static void MomentBack();
// Vice City, a new game: the first autosave comes after Sonny's phone call at the hotel, not outside Ken's office (owner, 2026-12-31: whoever presses
// New game by accident and gets as far as Ken's office keeps his autosave). No mission counts as passed yet at either place. So: since this game
// began he has been in the hotel, and a mission or a cutscene has just ended. III has no such autosave: its first one is Luigi's Girls.
static bool g_hotel, g_hotelBusy;
static bool OpeningOver(bool busy, int area)
{
    if (area == 1) g_hotel = true;
    bool ended = g_hotelBusy && !busy;
    g_hotelBusy = busy;
    return g_hotel && ended;
}
static void __cdecl AsScriptsOther() { g_hotel = g_hotelBusy = false; g_asPending = false; StateLoaded(); ((void (__cdecl*)())(uintptr_t)g_as.scriptsFn)(); }
static void __cdecl AsBeforeSave() { if (!g_asSaving) ((void (__cdecl*)())(uintptr_t)g_as.beforeFn)(); }
static const wchar_t* __fastcall AsSaveName(void* text, void*, const char* key)
{
    if (g_asSaving) return L"Autosave";
    return ((const wchar_t* (__fastcall*)(void*, void*, const char*))(uintptr_t)g_as.textGet)(text, nullptr, key);
}
static const char* __fastcall AsSaveNameSa(void* text, void*, const char* key)   // SA's text is 8-bit
{
    if (g_asSaving) return "Autosave";
    return ((const char* (__fastcall*)(void*, void*, const char*))(uintptr_t)g_as.textGet)(text, nullptr, key);
}
// Vice City's opening ends its mission a while before its script does; a save made in between holds a mission script whose code isn't in
// the save, and loading it crashes (the owner's VC, 2026-12-17: 0x00638341 on every quick load). So: no autosave while one runs.
// CTheScripts::pActiveScripts (III 0x8E2BF4, VC 0x975338), next at +0, its place in the script at +0x10. A mission's code lies behind the main
// script (III 0x20000 bytes, VC 0x370E8), and only that part isn't in the save. Not the game's "is a mission script" mark: III starts seven
// scripts that never end with it (init.sc: rampages, stunts, gates...), so III never autosaved from v0.20 to v0.25 (owner, 2026-12-31).
static uint32_t g_scripts;
static bool MissionScriptRuns()
{
    if (!g_scripts) return false;
    uint32_t s = 0;
    Peek(g_scripts, &s, 4);
    for (int i = 0; s && i < 128; i++)
    {
        uint8_t b[0x88];
        if (!Peek(s, b, sizeof b)) return true;
        uint32_t ip; memcpy(&ip, b + 0x10, 4);
        if (g_as.sa) { memcpy(&ip, b + 0x14, 4); ip -= 0xA49960; }   // SA: an address, not a place; its main script is 200000 bytes
        if (ip >= (g_as.sa ? 200000u : g_as.iiiReturns ? 0x20000u : 0x370E8u) && ip < 0x100000) return true;
        memcpy(&s, b, 4);
    }
    return false;
}
static void AsPopulate() { ((void (__fastcall*)(void*, void*))(uintptr_t)g_as.populate)((void*)(uintptr_t)g_as.helper, nullptr); }
static bool AsOurs(int i)
{
    if (*(int*)(uintptr_t)(g_as.slots + 4 * i) != 0) return false;
    if (g_as.sa) return strcmp((const char*)(uintptr_t)(g_as.names + 0x104 * i), "Autosave") == 0;
    return wcscmp((const wchar_t*)(uintptr_t)(g_as.names + 0x208 * i), L"Autosave") == 0;
}
// In a vehicle (owner, 2026-12-17: no getting out just for the autosave): fine once it stands still on its wheels. Not in boats,
// trains, helicopters and planes: the save puts the player on foot where he is.
static uint8_t* PlayerCar(uint8_t* ped);   // play.inl
static float CarSpeed(uint8_t* car);
static uint32_t SpeedOff();
static bool OnWheels(uint8_t* car)
{
    if (g_as.sa) { int t = *(int*)(car + 0x594); return t == 0 || t == 1 || t == 2 || t == 9 || t == 10; }
    int t = *(int*)(car + (g_as.iiiReturns ? 0x284 : 0x29C));
    return t == 0 || t == 5;
}
// The autosave comes at once, also at full speed (owner, 2026-12-31): not while the car falls, boats and aircraft not at all: without the
// file beside the save he would start in the water or in the air
static bool AsDriving(uint8_t* car) { return OnWheels(car) && fabsf(((float*)(car + SpeedOff()))[2]) < 0.1f; }
static bool AsReady()
{
    if (((char (__cdecl*)())(uintptr_t)g_as.onMission)() || MissionScriptRuns()) return false;
    if (g_csRunning && *(uint8_t*)(uintptr_t)g_csRunning) return false;
    uint8_t focus = *(uint8_t*)(uintptr_t)g_as.focus;
    uint8_t* info = (uint8_t*)(uintptr_t)(g_as.players + focus * g_as.stride);
    uint8_t* ped = *(uint8_t**)info;
    if (g_as.sa)
    {
        if (!ped || info[g_as.wb] != 0 || *(float*)(ped + 0x540) <= 0.0f) return false;
        uint8_t* car = (uint8_t*)((void* (__cdecl*)(int, bool))(uintptr_t)g_as.findVeh)(-1, false);
        return !car || (car == PlayerCar(ped) && AsDriving(car));
    }
    if (!ped || info[g_as.wb] != 0) return false;
    return !ped[g_as.inVeh] || (PlayerCar(ped) && AsDriving(PlayerCar(ped)));
}
static void __cdecl AsScriptsFrame()
{
    ((void (__cdecl*)())(uintptr_t)g_as.scriptsFn)();
    MomentBack();
    static bool opening;
    if (g_as.area && g_scripts && *(int*)(uintptr_t)g_as.missions == 0)
    {
        bool busy = ((char (__cdecl*)())(uintptr_t)g_as.onMission)() || (g_csRunning && *(uint8_t*)(uintptr_t)g_csRunning);
        if (OpeningOver(busy, *(int*)(uintptr_t)g_as.area)) { g_asPending = opening = true; g_asSince = 0; }
    }
    else opening = false;
    if (!g_asPending || *(uint8_t*)(uintptr_t)g_as.replay == 1) return;   // not while a replay plays (the scripts skip it too)
    if (!AsReady()) { g_asSince = 0; return; }
    DWORD now = GetTickCount();
    if (!g_asSince) { g_asSince = now ? now : 1; return; }
    if (now - g_asSince < (opening ? 1500u : 100u)) return;      // at once: what the mission still wants to say comes after a load too, its scripts are in the save
    g_asPending = false;
    AsPopulate();
    int slot = -1;
    // slot 1 first (owner, 2026-12-14: the autosave is the first slot; the launcher moves a save of the player's out of
    // slot 1 into a free one before the launch); else the one already ours, else the highest empty one
    if (AsOurs(0) || *(int*)(uintptr_t)g_as.slots == 1) slot = 0;
    for (int i = 7; i >= 0 && slot < 0; i--) if (AsOurs(i)) slot = i;
    for (int i = 7; i >= 0 && slot < 0; i--) if (*(int*)(uintptr_t)(g_as.slots + 4 * i) == 1) slot = i;
    if (slot < 0)
    {
        if (!g_asFullLogged) Log("Autosave: skipped, all 8 save slots hold your own saves (free one for autosaves)");
        g_asFullLogged = true;
        return;
    }
    g_asSaving = true;
    // The games don't write a player who sits in a vehicle (CPools::SavePedPool), and loading such a save crashes: for the moment of
    // the save he counts as on foot, a metre higher than the seat, so he stands on the ground after loading
    uint8_t* me = *(uint8_t**)(uintptr_t)(g_as.players + *(uint8_t*)(uintptr_t)g_as.focus * g_as.stride);
    uint8_t* flag = PlayerCar(me) ? me + (g_as.sa ? 0x46D : g_as.inVeh) : nullptr;
    float* z = nullptr;
    uint8_t was = 0;
    if (flag)
    {
        was = *flag; *flag = g_as.sa ? (uint8_t)(was & ~1) : 0;
        uint8_t* matrix = g_as.sa ? *(uint8_t**)(me + 0x14) : nullptr;
        z = g_as.sa ? (float*)(matrix ? matrix + 0x38 : me + 0x0C) : (float*)(me + 0x3C);
        *z += 1.0f;
    }
    ((char (__fastcall*)(void*, void*, int))(uintptr_t)g_as.saveSlot)((void*)(uintptr_t)g_as.helper, nullptr, slot);
    if (flag) { *flag = was; *z -= 1.0f; }
    g_asSaving = false;
    AsPopulate();
    if (AsOurs(slot))
    {
        Log("Autosave: saved to slot %d", slot + 1);
        if (me) KeepMoment(me);
        g_asSaid = Stamp(GetTickCount());
    }
    else Log("Autosave failed (slot %d)", slot + 1);
}

// "Autosaved" in the game's help box, top left (owner: everything visible): III (text, quick), VC (text, quick, forever), SA (text, quick,
// permanent, add to brief); cdecl, so the extra arguments are harmless. Never over another message (owner, 2026-12-31): the box has to be free for
// 0.7 s, by the games' own state, and nothing waiting to be shown; not free within a minute: not shown at all. (Up to v0.31.0 the text itself was
// looked at, which the games leave there after it's gone: always "in use", so after 12 s it was shown over anything.)
// The texts are compared up to their end only: the games copy a text without clearing what stood behind it, so after a longer message the two
// never were the same 64 bytes and "Autosaved" didn't come at all (v0.31.1 to v0.32.0; owner, 2026-12-31).
template <class C> static bool SameText(uint32_t a, uint32_t b)
{
    const C *p = (const C*)(uintptr_t)a, *q = (const C*)(uintptr_t)b;
    for (int i = 0; i < 64; i++) { if (p[i] != q[i]) return false; if (!p[i]) return true; }
    return true;
}
static bool HelpBusy()
{
    if (*(int*)(uintptr_t)g_as.helpState != 0) return true;
    return g_as.sa ? *(char*)(uintptr_t)g_as.helpNew && !SameText<char>(g_as.helpNew, g_as.helpLast)
                   : *(wchar_t*)(uintptr_t)g_as.helpNew && !SameText<wchar_t>(g_as.helpNew, g_as.helpLast);
}
bool GamePlaying();   // play.inl
static void SayAutosaved()
{
    static DWORD free;
    if (!g_asSaid || !g_as.help || !g_as.helpState) return;
    DWORD now = GetTickCount();
    if (now - g_asSaid > 60000) { g_asSaid = free = 0; return; }
    if (!GamePlaying() || HelpBusy()) { free = 0; return; }              // not behind a menu or a loading screen
    if (!free) { free = Stamp(now); return; }
    if (now - free < 700) return;
    g_asSaid = free = 0;
    if (g_as.sa) ((void (__cdecl*)(const char*, bool, bool, bool))(uintptr_t)g_as.help)("Autosaved", true, false, false);
    else ((void (__cdecl*)(const wchar_t*, bool, bool, bool))(uintptr_t)g_as.help)(L"Autosaved", true, false, false);
}

static void HelpBox(const Image& img, AutoSaveAt& a, uint32_t state, uint32_t text, uint32_t last)
{
    auto uses = [&](uint32_t v) { int n = 0; for (size_t i = 0; i + 4 <= img.Data.size(); i++) if (memcmp(&img.Data[i], &v, 4) == 0) n++; return n; };
    if (uses(state) >= 5 && uses(text) >= 3 && uses(last) >= 2) { a.helpState = state; a.helpNew = text; a.helpLast = last; }
    else a.help = 0;   // not known: no message rather than one over another
}
static bool LocateAutosave(const Image& img, bool vc)
{
    AutoSaveAt a;
    uint32_t pass = img.One("6A 08 50 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 C4 0C FF 05 ?? ?? ?? ?? E8");
    uint32_t scr = img.One("80 3D ?? ?? ?? ?? 01 75 ?? 83 C4 ?? 5D 5F 5E 5B C3 D9 05");
    uint32_t mis = img.One("83 3D ?? ?? ?? ?? 00 74 ?? B8 ?? ?? ?? ?? 03 05 ?? ?? ?? ?? 83 38 01 75 ?? B0 01");
    uint32_t ped = img.One(vc ? "0F B6 05 ?? ?? ?? ?? 6B C0 2E 8B 04 C5 ?? ?? ?? ?? C3" : "0F B6 05 ?? ?? ?? ?? 6B C0 4F 8B 04 85 ?? ?? ?? ?? C3");
    uint32_t veh = img.One("80 B8 ?? ?? 00 00 00 74 20 8B 88 ?? ?? 00 00 85 C9 74 16");
    uint32_t wb = img.One("80 B9 ?? ?? 00 00 01 75 07 B0 01 C3");
    uint32_t sav = img.One("B9 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? 88 C3 E8");
    uint32_t bef = img.One("E8 ?? ?? ?? ?? 55 E8 ?? ?? ?? ?? 84 C0");
    uint32_t nam = vc ? img.One("B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 89 44 24 04 BE ?? ?? ?? ?? 8D BC 24 34 01 00 00 A5")
                      : img.One("E8 ?? ?? ?? ?? 85 C0 89 04 24 74 ?? BE ?? ?? ?? ?? 8D BC 24 24 01 00 00 A5 A4");
    uint32_t pop = img.One("C7 04 AD ?? ?? ?? ?? 00 00 00 00 6A 30 50 FF 74 24 10 E8 ?? ?? ?? ?? 8B 44 24 10 83 C4 0C 66 C7 80 ?? ?? ?? ?? 00 00");
    if (!pass || !scr || !mis || !ped || !veh || !wb || !sav || !bef || !nam || !pop) return false;
    a.passSite = pass + 8; a.strncpyFn = CallTo(img, a.passSite);
    a.scriptsFn = scr - 7; a.replay = img.U32(scr + 2);
    if (img.B(a.scriptsFn) != 0x53 || img.B(a.scriptsFn + 4) != 0x83) return false;
    a.onMission = mis;
    a.focus = img.U32(ped + 3); a.players = img.U32(ped + 13); a.stride = vc ? 0x170 : 0x13C;
    a.inVeh = img.U32(veh + 2); a.wb = img.U32(wb + 2);
    a.helper = img.U32(sav + 1); a.saveSlot = CallTo(img, sav + 6); a.populate = CallTo(img, sav + 18);
    a.iiiReturns = !vc;
    if (img.U32(sav + 12) != a.helper) return false;
    a.missions = img.U32(pass + 18);
    if (!img.Has(a.missions, 4)) return false;
    if (vc && img.Has(0x978810, 4)) a.area = 0x978810;
    a.beforeSite = bef; a.beforeFn = CallTo(img, bef);
    if (bef < a.saveSlot || bef > a.saveSlot + 0x80) return false;          // inside SaveSlot
    a.nameSite = vc ? nam + 5 : nam; a.textGet = CallTo(img, a.nameSite);
    a.slots = img.U32(pop + 3); a.names = img.U32(pop + 33) - 0x30;
    a.frameSite = 0;
    for (size_t i = 0; i + 5 <= img.Data.size(); i++)
    {
        if (img.Data[i] != 0xE8) continue;
        uint32_t at = img.Base + (uint32_t)i;
        if (CallTo(img, at) != a.scriptsFn) continue;
        if (img.B(at - 5) == 0xE8 && img.B(at + 5) == 0xE8) { if (a.frameSite) return false; a.frameSite = at; }
        else a.otherSites.push_back(at);
    }
    if (!a.frameSite) return false;
    const Image& disk = Pristine().Data.empty() ? img : Pristine();   // the Widescreen Fix jumps over its first bytes in memory: no "Autosaved" was shown
    a.help = vc ? disk.One("80 3D ?? ?? ?? ?? 01 53 8B 5C 24 10 55 8B 6C 24 0C 75 03 5D 5B C3 31 C0")
                : disk.One("80 3D ?? ?? ?? ?? 01 75 07 C3 8D 80 00 00 00 00 8B 44 24 04 68 00 01 00 00");
    uint32_t list = vc ? 0x975338 : 0x8E2BF4;
    int uses = 0;
    for (size_t i = 0; i + 4 <= img.Data.size(); i++) if (memcmp(&img.Data[i], &list, 4) == 0) uses++;
    g_scripts = img.Has(list, 4) && uses >= 4 ? list : 0;
    if (!g_scripts) Log("Autosave: the list of scripts wasn't found, no autosave after the opening");
    HelpBox(disk, a, vc ? 0x94DBCC : 0x880E1C, vc ? 0x939028 : 0x86B888, vc ? 0x7D3E40 : 0x6E8F28);
    if (!a.help) { static bool told; if (!told) { told = true; Log("Autosave: works, but its message couldn't be found"); } }
    g_as = a;
    return true;
}
// San Andreas (read 2026-12-14 in the hoodlum 1.0 .exe): REGISTER_MISSION_PASSED's strncpy 0x480DA4 (then IncrementStat
// 0x93), CTheScripts::Process 0x46A000 (per-frame call 0x53BFC7 in CGame::Process: calls 10 and 5 bytes before and right
// after; its other calls: start-up and loading 0x618F05), IsPlayerOnAMission (hoodlum's copy 0x156AA10), FindPlayerVehicle
// 0x56E0D0 (CWorld::Players 0xB7CD98, 0x190 each; m_nPlayerState +0xDC; ped health +0x540), C_PcSave::SaveSlot 0x619060
// (ecx 0xC17034; returns 0 = saved) with DoGameSpecificStuffBeforeSave's call at 0x61907A, PopulateSlotInfo 0x619140
// (status 0xC16EBC, names char[0x104] at 0xC16368), the save name: TheText.Get(LastMissionPassedName) at 0x5D1BB2 in
// CSimpleVariablesSaveStructure::Construct. Skipping DoGameSpecificStuffBeforeSave also skips CRopes' shutdown (8 ropes of
// 0x328 at 0xB768B8: crane and magnet ropes, only in missions) and 0x455470 (deletes the entities of 0x20-byte records
// 0x9788C4..0x97D644, not identified): an autosave keeps those as they are.
static bool LocateAutosaveSa(const Image& img)
{
    AutoSaveAt a; a.sa = true;
    uint32_t pass = img.One("6A 08 8D 94 24 ?? ?? ?? ?? 52 68 ?? ?? ?? ?? E8 ?? ?? ?? ?? 68 00 00 80 3F 68 93 00 00 00");
    uint32_t scr = img.One("A0 ?? ?? ?? ?? 83 EC 10 3C 01 0F 84 ?? ?? ?? ?? D9 05");
    uint32_t mis = img.One("A1 ?? ?? ?? ?? 85 C0 74 ?? 83 B8 ?? ?? ?? ?? 01 75 ?? B0 01");
    uint32_t veh = img.One("8B 44 24 04 85 C0 7D 07 0F B6 05 ?? ?? ?? ?? 69 C0 90 01 00 00 8B 88 ?? ?? ?? ?? 85 C9 74 24 8B 91");
    uint32_t sav = img.One("0F BE 44 24 04 50 E8 ?? ?? ?? ?? C7 05 ?? ?? ?? ?? 00 00 00 00 E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 6A 00 E8");
    uint32_t cal = img.One("51 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? 88 44 24 0B E8");
    uint32_t slo = img.One("C7 04 9D ?? ?? ?? ?? 00 00 00 00 C6 41 18 00");
    uint32_t nms = img.One("BF ?? ?? ?? ?? C7 44 24 18 ?? ?? ?? ?? 89 7C 24 14");
    uint32_t nam = img.One("68 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 8A 0D ?? ?? ?? ?? 8B E8");
    if (!pass || !scr || !mis || !veh || !sav || !cal || !slo || !nms || !nam) return false;
    a.passSite = pass + 15; a.strncpyFn = CallTo(img, a.passSite);
    a.scriptsFn = scr; a.replay = img.U32(scr + 1);
    a.onMission = mis; a.findVeh = veh;
    a.focus = img.U32(veh + 11); a.players = img.U32(veh + 23); a.stride = 0x190; a.wb = 0xDC; a.inVeh = 0;
    a.saveSlot = sav; a.helper = img.U32(cal + 2); a.populate = CallTo(img, cal + 20);
    if (CallTo(img, cal + 6) != sav || img.U32(cal + 12) != a.helper || img.U32(sav + 13) != a.helper) return false;
    a.beforeSite = sav + 26; a.beforeFn = CallTo(img, a.beforeSite);
    a.nameSite = nam + 10; a.textGet = CallTo(img, a.nameSite);
    a.slots = img.U32(slo + 3); a.names = img.U32(nms + 1);
    a.frameSite = 0;
    for (size_t i = 10; i + 10 <= img.Data.size(); i++)
    {
        if (img.Data[i] != 0xE8) continue;
        uint32_t at = img.Base + (uint32_t)i;
        if (CallTo(img, at) != a.scriptsFn) continue;
        if (img.B(at - 10) == 0xE8 && img.B(at - 5) == 0xE8 && img.B(at + 5) == 0xE8) { if (a.frameSite) return false; a.frameSite = at; }
        else a.otherSites.push_back(at);
    }
    if (!a.frameSite) return false;
    const Image& disk = Pristine().Data.empty() ? img : Pristine();   // as in III and VC
    a.help = disk.One("A0 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? A0 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 01 0F 84 ?? ?? ?? ?? A0 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 56 8B 74 24 08");
    HelpBox(disk, a, 0xBAA474, 0xBAA7A0, 0xBAA610);
    g_scripts = disk.Has(0xA8B42C, 4) && disk.U32(0x46A1D3) == 0xA8B42C ? 0xA8B42C : 0;   // CTheScripts::pActiveScripts, as its loop reads it
    if (!a.help) { static bool told; if (!told) { told = true; Log("Autosave: works, but its message couldn't be found"); } }
    g_as = a;
    return true;
}
static bool ApplyAutosave()
{
    auto call = [](uint32_t at, void* to) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, at, (uint32_t)(uintptr_t)to); return WriteCode(at, w); };
    bool ok = call(g_as.beforeSite, (void*)&AsBeforeSave) && call(g_as.nameSite, g_as.sa ? (void*)&AsSaveNameSa : (void*)&AsSaveName);
    for (uint32_t at : g_as.otherSites) ok = ok && call(at, (void*)&AsScriptsOther);
    return ok && call(g_as.frameSite, (void*)&AsScriptsFrame) && call(g_as.passSite, (void*)&AsPassed);
}

// ------------------------------------------------------------------
// Vice City: V steps the on-foot camera (close / medium / far), medium by default; the distances: "On foot" in play.inl
// ------------------------------------------------------------------
// With the mouse (CCamera::m_bUseMouse3rdPerson) the on-foot camera is CCam::Process_FollowPedWithMouse, which has no
// zoom at all: V only beeps (CCamera::Process: if the active camera's mode is 4 and Cycle Camera Mode is pressed, front-
// end sound 0xB3). The Cycle Camera call there goes through ours: in mode 4 with the mouse camera, V takes the
// next step and the game's camera sound plays (v0.16.93 skipped it; owner, 2026-12-14: no sound). Owner's camera wish (Next #11): medium on foot.
static int g_pedZoom = 1;   // the middle one, San Andreas's own first step; the last pick comes back with CTE_PEDCAM
static uint32_t g_cycleAt, g_cycleFn, g_mouseCam;
static void __cdecl PedZoomStep()
{
    g_pedZoom = (g_pedZoom + 1) % 3;
    Log("Keep: pedcam=%d", g_pedZoom);   // the launcher remembers it for the next start (cte.ini)
}
static bool LocatePedZoom(const Image& img)
{
    uint32_t c = img.One("0F B6 4D 76 6B C9 73 66 8B B4 8D 94 01 00 00 0F BF C6 39 44 24 34 75 ?? 84 DB 75 ?? 66 83 FE 04 74 ?? 66 83 FE 12 75 ?? 6A 00 E8 ?? ?? ?? ?? 59 89 C1 E8");
    uint32_t m = img.One("80 3D ?? ?? ?? ?? 00 74 1F 8D 44 24 40 89 E9");
    if (!c || !m) return false;
    g_cycleAt = c + 50; g_cycleFn = c + 55 + img.U32(c + 51); g_mouseCam = img.U32(m + 2);
    return img.Has(g_mouseCam, 1);
}
static bool ApplyPedZoom()
{
    uint32_t cave = MakeCave([&](uint32_t c0) {
        std::vector<uint8_t> c;
        c.push_back(0xE8); AddRel(c, Here(c, c0), g_cycleFn);                    // call CycleCameraModeUpJustDown
        c.push_back(0x84); c.push_back(0xC0);                                    // test al, al
        c.push_back(0x74); c.push_back(0x00); size_t j1 = c.size() - 1;          // jz done
        c.push_back(0x66); c.push_back(0x83); c.push_back(0xFE); c.push_back(0x04); // cmp si, 4
        c.push_back(0x75); c.push_back(0x00); size_t j2 = c.size() - 1;          // jne done
        c.push_back(0x80); c.push_back(0x3D); Add32(c, g_mouseCam); c.push_back(0x00); // cmp byte [mouse camera], 0
        c.push_back(0x74); c.push_back(0x00); size_t j3 = c.size() - 1;          // je done
        c.push_back(0x60);                                                       // pushad
        c.push_back(0xE8); AddRel(c, Here(c, c0), (uint32_t)(uintptr_t)&PedZoomStep);
        c.push_back(0x61);                                                       // popad (al stays 1: the game plays its
                                                                                 // camera sound, front-end 0xB3; owner wants a sound)
        size_t done = c.size();
        for (size_t j : { j1, j2, j3 }) c[j] = (uint8_t)(done - (j + 1));
        c.push_back(0xC3);                                                       // ret
        return c;
    });
    if (!cave) return false;
    std::vector<uint8_t> w{ 0xE8 }; AddRel(w, g_cycleAt, cave);
    return WriteCode(g_cycleAt, w);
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

const char* volatile g_doing = "starting";   // for the line about a crash (main.cpp)
static bool g_tireless = true;   // CTE_TIRELESS (launcher: Infinite stamina)
#include "play.inl"

static void BuildTweaks(const std::string& key, int cityLife)
{
    auto& list = g_tweaks;
    g_key = key;
    g_cityLife = cityLife;
    list.reserve(96);   // Locate lambdas refer to their own entry by index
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
            float mult = cityLife == 1 ? 1.5f : 2.0f;   // x8 up to v0.18, x5 up to v0.23.3 (owner, 2026-12-30: "the traffic is crazy")
            const char* label = cityLife == 1 ? "x1.5" : "x2";
            // CPopulation::PedDensityMultiplier and CCarCtrl::CarDensityMultiplier, both reset to 1.0 together
            const char* reset = "3A C3 C7 05 ?? ?? ?? ?? 00 00 80 3F C7 05 ?? ?? ?? ?? 00 00 80 3F 74";
            const uint32_t offs[2] = { 4, 14 };
            const char* names[2] = { "Pedestrians ", "Traffic " };
            for (int n = 0; n < 2; n++)
            {
                list.push_back(Tweak()); Tweak& t = list.back();
                float by = n == 0 ? (cityLife == 1 ? 1.5f : 2.0f) : mult;   // people: fewer since v0.20
                t.Name = std::string(names[n]) + (n == 0 ? cityLife == 1 ? "x1.5" : "x2" : label); t.Density = by;
                t.Write.resize(4); memcpy(t.Write.data(), &by, 4);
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
        float mult = cityLife == 1 ? 2.0f : 8.0f;   // v0.17.11: x2 / x8 (owner: "10x more, push it to the max")
        list.push_back(Tweak()); Tweak& t = list.back();
        t.Name = std::string("Traffic ") + (cityLife == 1 ? "x2" : "x8"); t.Density = mult;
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
        // CPopulation::PedDensityMultiplier, from AddToPopulation: "fmul [zone density] / fmul [PedDensityMultiplier] / fmul ..."
        // (III: then PedNumberMultiplier; VC: locals); kept while the game runs, like the traffic one
        list.push_back(Tweak()); Tweak& pd = list.back();
        float walkers = cityLife == 1 ? 1.5f : 3.0f;   // x2 / x8 up to v0.19 (owner, 2026-12-17: fewer people, farther apart; more cars)
        pd.Name = std::string("Pedestrians ") + (cityLife == 1 ? "x1.5" : "x3"); pd.Density = walkers;
        pd.Write.resize(4); memcpy(pd.Write.data(), &walkers, 4);
        size_t pi = idx();
        pd.Locate = [pi](const Image& img) {
            uint32_t m = img.One("D8 8B ?? 01 00 00 D8 0D ?? ?? ?? ?? D8");
            if (!m) return false;
            uint32_t a = img.U32(m + 8);
            return img.Has(a, 4) && img.F32(a) == 1.0f && Set(g_tweaks[pi], a);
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
        struct Res { uint32_t original = 0, ctor = 0, setColor = 0; bool byValue = false; std::vector<uint8_t> lea; };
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
            // "push eax / call SetColor" (CRGBA by pointer) or, in the owner's gta_sa.exe, "mov ecx,[eax] / push ecx /
            // call SetColor" (by value); v0.16.85 and before only knew the first, so this row was never greyed
            if (img.B(p) == 0x50 && img.B(p + 1) == 0xE8) { res->byValue = false; res->setColor = p + 6 + img.U32(p + 2); p += 6; }
            else if (img.B(p) == 0x8B && img.B(p + 1) == 0x08 && img.B(p + 2) == 0x51 && img.B(p + 3) == 0xE8) { res->byValue = true; res->setColor = p + 8 + img.U32(p + 4); p += 8; }
            else return false;
            if (img.B(p) != 0x83 || img.B(p + 1) != 0xC4 || img.B(p + 2) != 0x04) return false;
            if (!img.Has(res->ctor, 1) || !img.Has(res->setColor, 1)) return false;

            // the switch: "... ja default / [movzx eax, byte [eax+index]] / jmp [table+eax*4]"
            uint32_t entry = 0;
            for (uint32_t d : img.Find("0F 87 ?? ?? ?? ?? FF 24 85"))
            {
                uint32_t table = img.U32(d + 9);
                if (img.Has(table, 0x2A * 4) && img.U32(table) == r) { if (entry) return false; entry = table + 0x20 * 4; }
            }
            auto indexed = img.Find("0F 87 ?? ?? ?? ?? 0F B6 80 ?? ?? ?? ?? FF 24 85");
            for (uint32_t d : img.Find("0F 87 ?? ?? ?? ?? 0F B6 90 ?? ?? ?? ?? FF 24 95")) indexed.push_back(d);   // through edx
            for (uint32_t d : indexed)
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
            if (res->byValue) { c.push_back(0x8B); c.push_back(0x08); c.push_back(0x51); }   // mov ecx,[eax] / push ecx
            else c.push_back(0x50);                                                         // push eax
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
            uint32_t name = img.One("89 1D ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 3C E8");
            g_radioName = name && img.Has(img.U32(name + 2), 4) ? img.U32(name + 2) : 0;
            if (!g_radioName) Log("Radio: the station's name not found, its text stays as the game has it");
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
    if (cityLife > 0)
    {
        bool sa = key == "gtasa";
        list.push_back(Tweak()); list.back().Name = sa ? (cityLife >= 2 ? "City fills up faster, up to 60 random cars" : "City fills up faster") : cityLife >= 2 ? "City fills up 4-6x faster, up to 120 random cars" : "City fills up 3x faster, up to 60 random cars"; list.back().Late = true;
        size_t fl = idx();
        list[fl].Locate = [fl, sa](const Image& img) { return (sa ? LocateFillSa(img) : LocateFill(img)) && Set(g_tweaks[fl], g_genCarAt); };
        list[fl].Apply = [](const Tweak&) { return ApplyFill(); };
    }
    if (key == "gta3" || key == "gtavc")
    {
        list.push_back(Tweak()); list.back().Name = "Walk key (Left Alt)"; list.back().Late = true;
        size_t wk = idx();
        list[wk].Locate = [wk](const Image& img) { return LocateWalk(img) && Set(g_tweaks[wk], g_walkSites[0]); };
        list[wk].Apply = [](const Tweak&) { return ApplyWalk(); };
    }
    if ((key == "gta3" || key == "gtavc") && cityLife >= 1)
    {
        list.push_back(Tweak()); list.back().Name = "Up to 4x the people and cars of gta3.ini";
        size_t im4 = idx();
        list[im4].Locate = [im4](const Image& img) { return LocateIniMax(img) && Set(g_tweaks[im4], g_iniMaxAt[0]); };
        list[im4].Apply = [](const Tweak&) { return ApplyIniMax(); };

        list.push_back(Tweak()); list.back().Name = "Traffic out of view kept (no 5-second cleanup)"; list.back().Write = { 0x90, 0xE9 };
        size_t oc = idx();
        list[oc].Locate = [oc](const Image& img) { uint32_t m = LocateOffscreenCleanup(img); return m && Set(g_tweaks[oc], m + 16); };

        list.push_back(Tweak()); list.back().Name = cityLife >= 2 ? "Metropolis: up to 140 people and 200 cars" : "Lively: up to 70 people and 70 cars";
        // (Metropolis without Detailed distance: 125 / 95, inside the games' own pools)
        size_t mx = idx();
        list[mx].Locate = [mx](const Image& img) { return LocateMaxInUse(img) && Set(g_tweaks[mx], g_maxCarsAt); };
        list[mx].Apply = [](const Tweak&) {
            g_maxHeld = true; return true;
        };
    }
    if ((key == "gta3" || key == "gtavc") && cityLife >= 2)
    {
        // Metropolis: the streets as full at night as by day. CTheZones::GetZoneInfoForTimeOfDay (III 0x4B6FB0, VC 0x4DC500)
        // reads the zone's day info (GetZoneInfo(pos, 1)) and night info (GetZoneInfo(pos, 0)) and blends them by the hour
        // (day 8-19, night 22-5); the night lookup now also reads the day info, so car, ped, cop and gang densities stay at
        // their day values (owner, 2026-12-14: traffic too light, his test was at night).
        list.push_back(Tweak()); list.back().Name = "Metropolis: day traffic at night too"; list.back().Write = { 0x01 };
        size_t nd = idx();
        list[nd].Locate = [nd](const Image& img) {
            uint32_t m = img.One("6A 01 57 8B 5C 24 2C E8 ?? ?? ?? ?? 59 59 6A 00 57 89 C6 E8");
            return m && Set(g_tweaks[nd], m + 15);
        };
    }
    if (key == "gtasa" && cityLife > 0)
    {
        list.push_back(Tweak()); list.back().Name = "People and cars stay when the camera turns"; list.back().Late = true;
        size_t ss = idx();
        list[ss].Locate = [ss](const Image& img) { return LocateStaySa(img) && Set(g_tweaks[ss], g_saPed); };
        list[ss].Apply = [](const Tweak&) { return ApplyStaySa(); };
    }
    if ((key == "gta3" || key == "gtavc") && cityLife > 0)
    {
        list.push_back(Tweak()); list.back().Name = "People and cars stay when the camera turns";
        size_t st = idx(); bool vcs = key == "gtavc";
        list[st].Locate = [st, vcs](const Image& img) { return (vcs ? LocateStayVc(img) : LocateStayIii(img)) && Set(g_tweaks[st], vcs ? g_vcPed[0] : g_stayPed); };
        list[st].Apply = [vcs](const Tweak&) { return vcs ? ApplyStayVc() : ApplyStayIii(); };
    }
    if ((key == "gta3" || key == "gtavc") && g_handling > 0)
    {
        list.push_back(Tweak()); list.back().Name = g_handling >= 2 ? "Car handling: heaviest" : "Car handling: heavy";
        size_t hc = idx(); bool vch = key == "gtavc";
        list[hc].Locate = [hc, vch](const Image& img) {
            uint32_t m = vch ? img.One("8B 4C 24 2C 53 E8") : img.One("0F 85 ?? ?? ?? ?? 8B 4C 24 0C 55 E8");
            if (!m) return false;
            uint32_t at = vch ? m + 5 : m + 11, fn = CallTo(img, at);
            auto head = img.At(fn, 11);
            static const uint8_t want[11] = { 0x83, 0xEC, 0x10, 0x8B, 0x54, 0x24, 0x14, 0x89, 0x4C, 0x24, 0x0C };
            if (head.size() != 11 || memcmp(head.data(), want, 11) != 0) return false;
            g_convertFn = fn;
            return Set(g_tweaks[hc], at);
        };
        list[hc].Apply = [](const Tweak& t) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, t.Address, (uint32_t)(uintptr_t)&HeavierCar); return WriteCode(t.Address, w); };
    }
    if (key != "gtasa")
    {
        list.push_back(Tweak()); list.back().Name = "No converting textures screen";
        size_t cv = idx();
        list[cv].Locate = [cv](const Image& img) { uint32_t a = LocateConversion(img); return a && Set(g_tweaks[cv], a); };
        list[cv].Apply = [](const Tweak& t) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, t.Address, (uint32_t)(uintptr_t)&QuietConversion); return WriteCode(t.Address, w); };
    }
    else
    {
        list.push_back(Tweak()); list.back().Name = "Stats page safe without a game"; list.back().Late = true;
        size_t sp = idx();
        list[sp].Locate = [sp](const Image& img) { return LocateStatLine(img) && Set(g_tweaks[sp], g_statAt[0]); };
        list[sp].Apply = [](const Tweak&) { return ApplyStatLine(); };
    }
    if (key == "gtasa" && g_handling > 0)
    {
        list.push_back(Tweak()); list.back().Name = g_handling >= 2 ? "Car handling: heaviest" : "Car handling: heavy"; list.back().Late = true;
        size_t hs = idx();
        list[hs].Locate = [hs](const Image& img) {
            uint32_t site; bool ok = LocateHeavierSa(img, site);
            g_tweaks[hs].Address = site;
            static int told = -1;
            if (!ok && g_saHeavyWhy != told) { told = g_saHeavyWhy; Log("Heavier cars: still looking for %s", g_saHeavyWhy == 1 ? "LoadHandlingData" : g_saHeavyWhy == 2 ? "the handling count" : g_saHeavyWhy == 3 ? "two loader calls" : "the handling array"); }
            return ok;
        };
        list[hs].Apply = [](const Tweak& t) { return ApplyHeavierSa(t.Address); };
        list[hs].Keep = []() {
            // only once the loader is done: the same number of entries filled for half a second
            static DWORD since = GetTickCount(), stable;
            static int last = -1;
            if (g_saHeavyDone || GetTickCount() - since > 60000) return;
            int n = 0;
            for (uint32_t i = 0; i < g_saHandlingCount; i++) if (*(float*)(uintptr_t)(g_saHandling + i * 0xE0 + 4) != 0.0f) n++;
            if (n != last) { last = n; stable = GetTickCount(); return; }
            if (n == 0 || GetTickCount() - stable < 500) return;
            int done = HeavierSaInPlace();
            g_saHeavyDone = true; Log("Heavier cars: %d loaded, changed in place", done);
        };
    }
    if (key == "gta3" || key == "gtavc")
    {
        list.push_back(Tweak()); list.back().Name = "No echo in the pause menu";
        size_t ec = idx(); bool vce = key == "gtavc";
        list[ec].Locate = [ec, vce](const Image& img) { return LocateEcho(img, vce) && Set(g_tweaks[ec], g_echoProvider); };
        list[ec].Apply = [](const Tweak&) { HookRoom(); g_echoArmed = true; return true; };
    }
    if (key == "gtasa" && g_quickSlot > 0)
    {
        // (v0.17.10's Late jump-table patch for the films is gone: never applied in the owner's game, and the watcher
        // below does it)
        list.push_back(Tweak()); list.back().Name = "Quick load: films skipped (as a key press)";
        size_t qw = idx();
        list[qw].Locate = [qw](const Image& img) {
            uint32_t m = img.One("39 1D ?? ?? ?? ?? 0F 84 ?? ?? ?? ?? A1 ?? ?? ?? ?? 83 F8 09 0F 87 ?? ?? ?? ?? FF 24 85");
            if (!m) return false;
            g_saState = (volatile int*)(uintptr_t)img.U32(m + 13);
            if (!img.Has((uint32_t)(uintptr_t)g_saState, 4)) return false;
            if (!LocateSaCopyright(img)) { g_saFadeInSite = 0; Log("Quick load: copyright screen not found, it stays"); }
            if (!LocateSaTune(img)) { g_saTuneFn = 0; Log("Quick load: loading tune not found"); }
            return Set(g_tweaks[qw], (uint32_t)(uintptr_t)g_saState);
        };
        list[qw].Apply = [](const Tweak&) { HANDLE h = CreateThread(nullptr, 0, SaFilmWatch, nullptr, 0, nullptr); if (h) CloseHandle(h); return h != nullptr; };
        list.push_back(Tweak()); list.back().Name = "Quick load: straight into the latest save";
        size_t qs = idx();
        list[qs].Locate = [qs](const Image& img) { return LocateQuickLoadSa(img) && Set(g_tweaks[qs], g_ql.menu); };
        list[qs].Apply = [](const Tweak&) { g_qlArmed = true; return true; };
    }
    if ((key == "gta3" || key == "gtavc") && g_quickSlot > 0)
    {
        list.push_back(Tweak()); list.back().Name = "Quick load: intro films skipped"; list.back().Write = { 5 };
        size_t qi = idx();
        list[qi].Locate = [qi](const Image& img) {
            uint32_t m = img.One("C7 05 ?? ?? ?? ?? 01 00 00 00 E9 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 75 0D 68");
            return m && Set(g_tweaks[qi], m + 6);
        };
        list.push_back(Tweak()); list.back().Name = "Quick load: straight into the latest save";
        size_t ql = idx(); bool vcq = key == "gtavc";
        list[ql].Locate = [ql, vcq](const Image& img) { return LocateQuickLoad(img, vcq) && Set(g_tweaks[ql], g_ql.menu); };
        list[ql].Apply = [](const Tweak&) { g_qlArmed = true; return true; };
    }
    {
        list.push_back(Tweak()); list.back().Name = "Autosave after each mission (to a free slot)"; list.back().Late = true;
        size_t as = idx(); bool vc = key == "gtavc", sa = key == "gtasa";
        list[as].Locate = [as, vc, sa](const Image& img) { return (sa ? LocateAutosaveSa(img) : LocateAutosave(img, vc)) && Set(g_tweaks[as], g_as.frameSite); };
        list[as].Apply = [](const Tweak&) { return ApplyAutosave(); };
    }
    if (key == "gtavc")
    {
        list.push_back(Tweak()); list.back().Name = "V changes the on-foot camera"; list.back().Late = true;
        size_t pz = idx();
        list[pz].Locate = [pz](const Image& img) { return LocatePedZoom(img) && Set(g_tweaks[pz], g_cycleAt); };
        list[pz].Apply = [](const Tweak&) { return ApplyPedZoom(); };
    }
    if (key == "gtavc")
    {
        // Trails always on with Sharptrails (it's the Classic PS2 look's colour filter; its row is locked): Sharptrails
        // takes its start value from a byte of gta_vc.set that isn't the Trails one (0x5B8, the first byte of the mouse
        // sensitivity), so it could start off and stay off. The flag is the one the menu's Trails case toggles:
        // Draw's Trails row: "cmp byte [trails],0 / jz off / jmp on / jmp" (the menu's toggle code there is changed by a mod:
        // owner's v0.16.82 and v0.16.83 logs)
        list.push_back(Tweak()); list.back().Name = "Trails kept on (Sharptrails)"; list.back().Write = { 1 }; list.back().Late = true;
        size_t tr = idx();
        // (looked up in the .exe as on disk: in memory this code was changed by a mod too, owner's v0.16.84 log)
        list[tr].Locate = [tr](const Image& img) {
            static int said;
            if (!GetModuleHandleA("sharptrails.asi")) { if (!said) { said = 1; Log("Trails: sharptrails.asi isn't loaded (Classic PS2 look off?), not held"); } return false; }
            const Image& disk = Pristine();
            uint32_t m = disk.One("80 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? E9 ?? ?? ?? ?? E9");
            if (!m) m = img.One("80 3D ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? E9 ?? ?? ?? ?? E9");
            if (!m) { if (said < 2) { said = 2; Log("Trails: the menu's Trails row code wasn't found (%s)", disk.Data.empty() ? "the .exe couldn't be read" : "not in the .exe"); } return false; }
            uint32_t a = (disk.Has(m, 6) ? disk : img).U32(m + 2);
            if (!img.Has(a, 1)) return false;
            g_tweaks[tr].Hold = a;
            return Set(g_tweaks[tr], a);
        };
    }
    if (key == "gtavc")
    {
        // The green highlight bar slides to the row under the mouse quicker (owner: instant was jarring, a short slide is
        // smoother): VC blends it from the old row to the new one, 0..255 in steps of 50 per frame (6 frames, 0.2 s at 30
        // fps), and a click waited for it; steps of 85 make it 3 frames (0.1 s). Draw: "add dword [menu+10Ch], 32h".
        list.push_back(Tweak()); list.back().Name = "Menu highlight quicker"; list.back().Write = { 0x55 };
        size_t hl = idx();
        list[hl].Locate = [hl](const Image& img) {
            uint32_t m = img.One("83 85 0C 01 00 00 32 A1");
            return m && Set(g_tweaks[hl], m + 6);
        };
        // Page changes: VC blends from one page to the next over 0.4 s (menu+108h counts 0..255): the old page's text
        // fading out, the background panel moving to the new page's shape, both panels drawn, which shows as a flash and
        // a ghost edge (owner's videos, 2026-12-13; skipping only the old page's text, v0.16.84, still left the panel
        // jump). Now a page change is a clean cut: SwitchToNewScreen's "xor eax,eax / mov [menu+108h],eax" sets 0FFh
        // (one byte: the value is never above 0FFh, so the upper bytes are already 0), so the blend is already finished.
        list.push_back(Tweak()); list.back().Name = "Menu pages switch cleanly"; list.back().Write = Hex("C68508010000FF90");
        size_t pf = idx();
        list[pf].Locate = [pf](const Image& img) {
            uint32_t m = img.One("31 C0 89 85 08 01 00 00 31 C0 89 85 0C 01 00 00 A1");
            return m && Set(g_tweaks[pf], m);
        };
        list.push_back(Tweak()); list.back().Name = "Locked menu rows greyed out"; list.back().Late = true;
        size_t lk = idx();
        list[lk].Locate = [lk](const Image& img) { return LocateLockVc(img) && Set(g_tweaks[lk], g_lockSites[0].at); };
        list[lk].Apply = [](const Tweak&) { return ApplyLockVc(); };
        list.push_back(Tweak()); list.back().Name = "Locked menu rows hidden"; list.back().Late = true;
        size_t hd = idx();
        list[hd].Locate = [hd](const Image& img) {
            uint32_t m = img.One("8D 3C 08 0F BF 9F ?? ?? ?? ?? 83 EB 02 83 FB 02 0F 86");
            MenuRows t; t.first = m ? img.U32(m + 6) : 0; t.page = 0xE2; t.rows = 12; t.size = 18; t.actSize = 2; t.key = 2; t.y = 0x0E;
            return m && LocateHide(t, { { 8, "FEM_FRM" }, { 43, "FED_RES" }, { 9, nullptr } }) && Set(g_tweaks[hd], g_hidePages[0]);
        };
        list[hd].Apply = [](const Tweak&) { return ApplyHide(); };
    }
    if (key == "gtavc" || key == "gtasa")
    {
        // Vice City and San Andreas, Esc pauses cutscenes (owner, 2026-12-14: works in III, not in VC and SA). Three gates:
        // CGame::Process skips the menu's Process while CCutsceneMgr::ms_cutsceneProcessing is set (VC 0x4A441C, SA
        // 0x53BF2D: that jne goes, as in III); VC's CMenuManager::Process returns while the camera fades (0x49A024: the
        // III wrapper, "no fade" during a cutscene); and SwitchMenuOnAndOff (VC 0x498E5F) / CheckForMenuClosing (SA
        // 0x576BBA) refuse while the camera's wide-screen borders are on, which cutscenes always are: that check reads our
        // byte instead, the camera's own except while a cutscene runs. SA code: Late.
        bool vcx = key == "gtavc";
        list.push_back(Tweak()); list.back().Name = "Esc pauses cutscenes (menu runs in cutscenes)"; list.back().Write = { 0x90, 0x90 }; list.back().Late = !vcx;
        size_t c1 = idx();
        list[c1].Locate = [c1, vcx](const Image& img) {
            uint32_t m = vcx ? img.One("80 3D ?? ?? ?? ?? 00 75 13 80 3D ?? ?? ?? ?? 00 75 0A B9") : img.One("A0 ?? ?? ?? ?? 84 C0 75 13 A0 ?? ?? ?? ?? 84 C0 75 0A B9 ?? ?? ?? ?? E8");
            if (!m) return false;
            g_csRunning = img.U32(m + (vcx ? 2 : 1));
            return Set(g_tweaks[c1], m + 7);
        };
        list.push_back(Tweak()); list.back().Name = "Esc pauses cutscenes (wide screen)"; list.back().Late = !vcx;
        size_t c2 = idx();
        list[c2].Locate = [c2, vcx](const Image& img) {
            uint32_t m = vcx ? img.One("80 3D ?? ?? ?? ?? 00 53 89 CB 0F 85 ?? ?? 00 00 80 7B 38 00") : img.One("38 1D ?? ?? ?? ?? 74 13 38 5E 34 75 0E");
            if (!m || !g_csRunning) return false;
            g_wideReal = img.U32(m + 2);
            return Set(g_tweaks[c2], m + 2);
        };
        list[c2].Apply = [](const Tweak& t) { std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)&g_wideForMenu); return WriteCode(t.Address, w); };
        // v0.19: always "no borders" (g_wideForMenu stays 0): scripted scenes outside CCutsceneMgr have them too (owner: Esc
        // must always pause)
        if (vcx)
        {
            list.push_back(Tweak()); list.back().Name = "Esc pauses cutscenes";
            size_t c3 = idx();
            list[c3].Locate = [c3](const Image& img) {
                uint32_t m = img.One("53 89 CB B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 75 3C 89 D9 E8");
                if (!m) return false;
                g_fadeFn = CallTo(img, m + 8);
                return Set(g_tweaks[c3], m + 8);
            };
            list[c3].Apply = [](const Tweak& t) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, t.Address, (uint32_t)(uintptr_t)&FadeForMenu); return WriteCode(t.Address, w); };
        }
    }
    if (key == "gta3")
    {
        list.push_back(Tweak()); list.back().Name = "Esc pauses cutscenes";
        size_t ep = idx();
        list[ep].Locate = [ep](const Image& img) {
            uint32_t m = img.One("80 BD 53 04 00 00 00 75 17 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 85 C0 74 09");
            uint32_t f = img.One("80 3D ?? ?? ?? ?? 00 75 3A 84 DB 75 36 80");
            if (!m || !f) return false;
            g_fadeFn = CallTo(img, m + 14); g_csRunning = img.U32(f + 2);
            return Set(g_tweaks[ep], m + 14);
        };
        list[ep].Apply = [](const Tweak& t) { std::vector<uint8_t> w{ 0xE8 }; AddRel(w, t.Address, (uint32_t)(uintptr_t)&FadeForMenu); return WriteCode(t.Address, w); };
        // ... and CGame::Process (0x48C88D) doesn't even call the menu's Process while CCutsceneMgr::ms_cutsceneProcessing is
        // set ("if (!IsCutsceneProcessing() && !CTimer::GetIsCodePaused()) FrontEndMenuManager.Process()"): that check goes
        // (v0.17.10; the fade one alone, v0.17.9, didn't help: owner)
        list.push_back(Tweak()); list.back().Name = "Esc pauses cutscenes (menu runs in cutscenes)"; list.back().Write = { 0x90, 0x90 };
        size_t ep2 = idx();
        list[ep2].Locate = [ep2](const Image& img) {
            uint32_t m = img.One("80 3D ?? ?? ?? ?? 00 75 13 80 3D ?? ?? ?? ?? 00 75 0A B9");
            return m && Set(g_tweaks[ep2], m + 7);
        };
        // In game the Resolution row's value is drawn in the game's own "can't change now" colour, dark yellow (155,117,6:
        // Draw, when the row is FED_RES and a game is loaded); the owner wants it grey like the other locked rows (2026-12-14)
        list.push_back(Tweak()); list.back().Name = "Resolution value grey in game"; list.back().Late = true;
        list.back().Write = { 0x6A, 0x78, 0x6A, 0x78, 0x68, 0x78, 0x00, 0x00, 0x00 };
        size_t rg = idx();
        list[rg].Locate = [rg](const Image& img) {
            uint32_t m = img.One("6A 06 6A 75 68 9B 00 00 00 E8 ?? ?? ?? ?? 8D 84 24 74 03 00 00 50 E8");
            return m && Set(g_tweaks[rg], m);
        };
        // Pause page (aScreens page 52): its rows start at y 117, 24 apart (Draw's per-page layout switch: column 320,
        // scale 0.9 x 0.75, start 0x75, step 0x18). The Interactive Menu Map adds a 7th row (Map), which pushed "Quit game"
        // down onto the yellow title bar (owner, 2026-12-12). v0.16.94 started one row higher (93): the first row then sat on
        // the GTA III logo (owner's screenshot, 2026-12-14). Measured on that screenshot (1 unit = 2.41 px): the logo ends at
        // ~101, the bar starts at ~267, a row's text is ~17 high. v0.17.10 (owner: still looks wrong, "Resume game" right under the
        // logo): start 114, step 21. v0.19 (owner: a little lower, halfway between the logo and the "Pause menu" text): start 117,
        // rows 117..243: the same distance to the logo above and to the title's letters below. v0.20 (owner: still lower): start 124,
        // step 20, rows 124..244. v0.21 (owner: still too high): start 132, step 19, rows 132..246, the last one's letters end at ~263,
        // right above the bar (267). v0.22 (owner: rows too close together): start 125, step 21, rows 125..251, the last one's letters end
        // at ~268, on the bar's edge. v0.23 (owner: "more spaced still"; the bar can't be seen with the transparent menu, so it no longer
        // matters): start 125, step 25, rows 125..275. v0.26.1 (owner's screenshot, 2026-12-31: the green highlight on "Quit game" covers the
        // "Pause menu" text): that bar went from 347 to 371 of 448, the letters start at 361. Start 122, step 23, rows 122..260: it ends at 356.
        list.push_back(Tweak()); list.back().Name = "Pause menu rows fit with the Map row"; list.back().Write = { 0x7A, 0, 0, 0, 0xC7, 0x44, 0x24, 0x30, 0x17 }; list.back().Late = true;
        size_t pr = idx();
        list[pr].Locate = [pr](const Image& img) {
            uint32_t m = img.One("BB 40 01 00 00 C7 05 ?? ?? ?? ?? 00 00 40 3F C7 44 24 34 75 00 00 00 C7 44 24 30 18 00 00 00");
            return m && Set(g_tweaks[pr], m + 19);
        };
        list.push_back(Tweak()); list.back().Name = "Locked menu rows greyed out"; list.back().Late = true;
        size_t lk = idx();
        list[lk].Locate = [lk](const Image& img) { return LocateLockIii(img) && Set(g_tweaks[lk], g_greyAt); };
        list[lk].Apply = [](const Tweak&) { return ApplyLockIii(); };
        list.push_back(Tweak()); list.back().Name = "Locked menu rows hidden"; list.back().Late = true;
        size_t hd = idx();
        list[hd].Locate = [hd](const Image& img) {
            uint32_t m = img.One("8B 8D 48 05 00 00 8B 85 4C 05 00 00 6B C9 61 8D 04 80 01 C1 8B 04 8D ?? ?? ?? ?? 8B 34 8D ?? ?? ?? ?? 83 E8 0B 83 F8 01");
            MenuRows t; t.first = m ? img.U32(m + 23) : 0; t.page = 0x184; t.rows = 18; t.size = 20; t.actSize = 4; t.key = 4;
            return m && LocateHide(t, { { 6, "FEM_VSC" }, { 7, "FEM_FRM" }, { 8, "FED_TRA" }, { 94, "FED_RES" } }) && Set(g_tweaks[hd], g_hidePages[0]);
        };
        list[hd].Apply = [](const Tweak&) { return ApplyHide(); };
    }
    if (key == "gtasa")
    {
        list.push_back(Tweak()); list.back().Name = "Locked menu rows hidden"; list.back().Late = true;
        size_t hd = idx();
        list[hd].Locate = [hd](const Image& img) {   // aScreens + 10 (first row's action), read by 30 places in v1.0
            MenuRows t; t.first = Var(img, 0x8CE012, 20); t.page = 0xE2; t.rows = 12; t.size = 18; t.actSize = 1; t.key = 1;
            return t.first && LocateHide(t, { { 24, "FEM_FRM" }, { 56, "FED_RES" } }) && Set(g_tweaks[hd], g_hidePages[0]);
        };
        list[hd].Apply = [](const Tweak&) { return ApplyHide(); };
        // The Resolution row (locked, greyed) flickered to another mode for a moment on the mouse wheel / arrows: the
        // wheel steps the picked mode (menu+0D8h) before "Resolution locked" puts it back. The row's text and its
        // "changed, press Enter" colour now come from the mode in use (menu+0D4h), like VC since v0.16.79.
        // Draw: "call GetVideoModeList / mov edx, [ebp+0D8h] / mov eax, [eax+edx*4]" and "mov eax, [ebp+0D8h] / cmp eax, [ebp+0D4h]".
        struct ResText { uint32_t a = 0, b = 0; };
        auto rt = std::make_shared<ResText>();
        // Pause-menu map zoom on the mouse wheel 4x quicker (owner: SA's map zoom much faster/more responsive): a wheel
        // notch adds 7 + 21 to the zoom (300..1100, so ~29 notches end to end); the 21 (a constant only these two
        // lines use: "test bl,bl / je / fld [menu+64h] / fadd|fsub [21.0] / fstp [menu+64h]") becomes 93: 100 per notch.
        list.push_back(Tweak()); list.back().Name = "Map zoom on the wheel faster"; list.back().Late = true;
        { float z = 93.0f; list.back().Write.resize(4); memcpy(list.back().Write.data(), &z, 4); }
        size_t mz = idx();
        list[mz].Locate = [mz](const Image& img) {
            uint32_t in = img.One("84 DB 74 0C D9 46 64 D8 05 ?? ?? ?? ?? D9 5E 64");
            uint32_t out = img.One("84 DB 74 0C D9 46 64 D8 25 ?? ?? ?? ?? D9 5E 64");
            if (!in || !out || img.U32(in + 9) != img.U32(out + 9)) return false;
            uint32_t c = img.U32(in + 9);
            return img.Has(c, 4) && img.F32(c) == 21.0f && Set(g_tweaks[mz], c);
        };
        list.push_back(Tweak()); list.back().Name = "Resolution row shows the mode in use"; list.back().Late = true;
        size_t rr = idx();
        list[rr].Locate = [rr, rt](const Image& img) {
            rt->a = img.One("E8 ?? ?? ?? ?? 8B 95 D8 00 00 00 8B 04 90 8D 8C 24");
            rt->b = img.One("8B 85 D8 00 00 00 3B 85 D4 00 00 00 74 ?? 0F BE 8D 5D 01 00 00");
            return rt->a && rt->b && Set(g_tweaks[rr], rt->a + 7);
        };
        list[rr].Apply = [rt](const Tweak&) { return WriteCode(rt->a + 7, { 0xD4 }) && WriteCode(rt->b + 2, { 0xD4 }); };
        list.push_back(Tweak()); list.back().Name = "Restore defaults = ours"; list.back().Late = true;
        size_t rs = idx();
        list[rs].Locate = [rs](const Image& img) { return LocateRestoreSa(img) && Set(g_tweaks[rs], g_saAct); };
        list[rs].Apply = [](const Tweak&) { return ApplyRestoreSa(); };
    }

    BuildPlay(list);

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

// The keys (see Keyed), from the .exe on disk: "F7 D0+r / 33 05+8r <address in the .exe>"
static void FindKeys(const Image& img)
{
    for (size_t i = 2; i + 6 <= img.Data.size(); i++)
    {
        const uint8_t* p = &img.Data[i];
        if (p[0] != 0x33 || (p[1] & 0xC7) != 0x05 || p[-2] != 0xF7 || (p[-1] & 0xF8) != 0xD0) continue;
        uint32_t a = img.U32(img.Base + (uint32_t)i + 2);
        if (img.Has(a, 4)) g_keys.push_back(a);
    }
    if (!g_keys.empty()) Log("Keys: %u places in the .exe's code are never changed", (unsigned)g_keys.size());
}

// Find and apply every tweak not applied yet. live = the game's own code is already running.
static void ApplyAll(bool live, bool lastTry)
{
    bool any = false;
    for (auto& t : g_tweaks) if (!t.Applied && !t.GaveUp && (live || !t.Late)) any = true;
    if (!any) return;
    Image img;
    if (!Snapshot(img)) { Log("Tweaks: couldn't read the game's .exe in memory"); return; }
    static bool keys;
    if (!keys) { keys = true; FindKeys(Pristine().Data.empty() ? img : Pristine()); }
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
// Saves and settings in the launcher's folder instead of Documents (owner, 2026-12-17: nothing spread over the system)
// ------------------------------------------------------------------
// The games ask Windows for the Documents folder and add "\GTA3 User Files" and the like: III/VC read "Personal" from
// the registry's Shell Folders (RegQueryValueExA), SilentPatch and San Andreas call SHGetFolderPath. Both answers are the
// launcher's "Saves" folder here (CTE_SAVES; started without the launcher: "Saves" beside the game's folder, if it is there).
typedef HRESULT(WINAPI* FolderPathAFn)(HWND, int, HANDLE, DWORD, LPSTR);
typedef HRESULT(WINAPI* FolderPathWFn)(HWND, int, HANDLE, DWORD, LPWSTR);
typedef LSTATUS(WINAPI* RegQueryAFn)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static FolderPathAFn oFolderPathA;
static FolderPathWFn oFolderPathW;
static RegQueryAFn oRegQueryA;
static char g_savesA[MAX_PATH];
static volatile LONG g_savesTold;
static void SavesAsked() { if (InterlockedExchange(&g_savesTold, 1) == 0) Log("Saves: kept in %s", g_savesA); }
static bool IsDocuments(int csidl) { return (csidl & 0xFF) == 0x05 || (csidl & 0xFF) == 0x0C; }   // CSIDL_PERSONAL, CSIDL_MYDOCUMENTS

static HRESULT WINAPI HookFolderPathA(HWND w, int csidl, HANDLE token, DWORD flags, LPSTR path)
{
    if (!IsDocuments(csidl) || !path) return oFolderPathA(w, csidl, token, flags, path);
    SavesAsked();
    strcpy_s(path, MAX_PATH, g_savesA);
    return S_OK;
}
static HRESULT WINAPI HookFolderPathW(HWND w, int csidl, HANDLE token, DWORD flags, LPWSTR path)
{
    if (!IsDocuments(csidl) || !path) return oFolderPathW(w, csidl, token, flags, path);
    SavesAsked();
    wcscpy_s(path, MAX_PATH, g_savesW);
    return S_OK;
}
static LSTATUS WINAPI HookRegQueryA(HKEY key, LPCSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size)
{
    if (!name || _stricmp(name, "Personal") != 0) return oRegQueryA(key, name, reserved, type, data, size);
    DWORD need = (DWORD)strlen(g_savesA) + 1;
    if (type) *type = REG_SZ;
    if (!size) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    DWORD room = *size;
    *size = need;
    if (!data) return ERROR_SUCCESS;
    if (room < need) return ERROR_MORE_DATA;
    SavesAsked();
    memcpy(data, g_savesA, need);
    return ERROR_SUCCESS;
}

static void RedirectSaves(const std::wstring& gameDir)
{
    DWORD n = GetEnvironmentVariableW(L"CTE_SAVES", g_savesW, MAX_PATH);
    if (!n || n >= MAX_PATH)
    {
        std::wstring beside = gameDir.substr(0, gameDir.find_last_of(L"\\/")) + L"\\Saves";
        if (beside.size() >= MAX_PATH || GetFileAttributesW(beside.c_str()) == INVALID_FILE_ATTRIBUTES) return;
        wcscpy_s(g_savesW, beside.c_str());
    }
    CreateDirectoryW(g_savesW, nullptr);
    // The games use 8-bit paths: a folder name they can't spell goes by its short (8.3) name
    BOOL lost = FALSE;
    int got = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, g_savesW, -1, g_savesA, MAX_PATH, nullptr, &lost);
    if (!got || lost)
    {
        wchar_t s[MAX_PATH];
        DWORD k = GetShortPathNameW(g_savesW, s, MAX_PATH);
        lost = FALSE;
        if (!k || k >= MAX_PATH || !WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, s, -1, g_savesA, MAX_PATH, nullptr, &lost) || lost)
        { Log("Saves: in Documents (the game can't use the folder name %ls)", g_savesW); return; }
    }
    if (strlen(g_savesA) > 200) { Log("Saves: in Documents (the launcher's folder path is too long for the game)"); return; }

    HMODULE shell = LoadLibraryW(L"shell32.dll"), adv = LoadLibraryW(L"advapi32.dll");
    void* a = shell ? (void*)GetProcAddress(shell, "SHGetFolderPathA") : nullptr;
    void* w = shell ? (void*)GetProcAddress(shell, "SHGetFolderPathW") : nullptr;
    void* r = adv ? (void*)GetProcAddress(adv, "RegQueryValueExA") : nullptr;
    MH_STATUS s = MH_Initialize();
    if (!a || !w || !r || (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED)
        || MH_CreateHook(a, (void*)&HookFolderPathA, (void**)&oFolderPathA) != MH_OK || MH_EnableHook(a) != MH_OK
        || MH_CreateHook(w, (void*)&HookFolderPathW, (void**)&oFolderPathW) != MH_OK || MH_EnableHook(w) != MH_OK
        || MH_CreateHook(r, (void*)&HookRegQueryA, (void**)&oRegQueryA) != MH_OK || MH_EnableHook(r) != MH_OK)
        Log("Saves: in Documents (couldn't hook the folder lookup)");
}

// ------------------------------------------------------------------
// Running it
// ------------------------------------------------------------------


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
    MapKey(m, wp, lp);
    bool focus = m == WM_ACTIVATEAPP || m == WM_ACTIVATE || m == WM_NCACTIVATE || m == WM_SETFOCUS || m == WM_KILLFOCUS
              || (m == WM_SIZE && wp == SIZE_MINIMIZED) || (m == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_MINIMIZE);
    bool hide = g_deviceWindowed == 1 && ((m == WM_ACTIVATEAPP && !wp) || (m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE)
                                          || m == WM_KILLFOCUS || (m == WM_NCACTIVATE && !wp));
    (void)focus;
    KeyMessage(m, wp, lp);
    if (m == WM_KEYDOWN && MenuKey(wp, (lp & 0x40000000) != 0)) return 0;
    // walk key: Alt alone would open the (empty) window menu, which holds the game in a modal loop
    if (g_walkKey && (((m == WM_SYSKEYDOWN || m == WM_SYSKEYUP) && wp == VK_MENU) || (m == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_KEYMENU && lp == 0)))
        return 0;
    bool back = g_away && ((m == WM_ACTIVATEAPP && wp) || (m == WM_ACTIVATE && LOWORD(wp) != WA_INACTIVE) || (m == WM_NCACTIVATE && wp) || m == WM_SETFOCUS);
    if (back)
    {
        if (m == WM_SETFOCUS) g_away = false;   // the last one of coming back

        return g_unicode ? DefWindowProcW(w, m, wp, lp) : DefWindowProcA(w, m, wp, lp);
    }
    if (hide)
    {
        if (!g_away)
        {
            // keys still down go up for the game, and it pauses (owner, 2026-12-17: alt-tab or someone walking in loses nothing)
            for (int k = 0; k < 256; k++)
                if (g_keyDown[k])
                {
                    LPARAM up = g_keyDown[k] | 0xC0000000; g_keyDown[k] = 0;
                    if (g_unicode) CallWindowProcW(g_gameProc, w, WM_KEYUP, k, up); else CallWindowProcA(g_gameProc, w, WM_KEYUP, k, up);
                }
            OpenMenu(false);
        }
        g_away = true;
        if (InterlockedIncrement(&g_hidden) == 1) Log("Alt-tab: the game keeps running (its focus loss was hidden from it), in its pause menu");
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
    if (g_radioWanted || g_key == "gtasa") HookDirectInput();   // III/VC radio, the pause map zoom in all three (LoadLibrary/COM: not under the loader lock of DllMain)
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
            if (g_maxHeld)
            {
                HoldMaxInUse();
                static bool told;
                if (!told && window && now - window > 5000) { told = true; Log("City life: up to %d people and %d cars (%s)", g_maxPeds, g_maxCars, GetModuleHandleA("III.VC.SA.LimitAdjuster.asi") ? "Limit Adjuster pools" : "the game's own pools"); }
            }
            // The three .exe files can use 2 GB each: near the end of that, models and textures can't be loaded any more
            static DWORD nextRoom; static bool roomTold;
            if (!roomTold && (LONG)(now - nextRoom) >= 0)
            {
                nextRoom = now + 2000;
                MEMORYSTATUSEX room = {}; room.dwLength = sizeof room;
                if (GlobalMemoryStatusEx(&room) && room.ullAvailVirtual < 150ull << 20)
                { roomTold = true; Log("Memory almost full (%u MB left): the game may not load every model and texture", (unsigned)(room.ullAvailVirtual >> 20)); }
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
    char quick[8] = "";
    GetEnvironmentVariableA("CTE_QUICKLOAD", quick, sizeof quick);
    g_quickSlot = atoi(quick);
    char hand[8] = "";
    GetEnvironmentVariableA("CTE_HANDLING", hand, sizeof hand);
    g_handling = hand[0] ? atoi(hand) : 0;
    if (g_handling < 0 || g_handling > 2) g_handling = 0;
    if (g_quickSlot < 1 || g_quickSlot > 8) g_quickSlot = 0;
    char more[8] = "";
    GetEnvironmentVariableA("CTE_TIRELESS", more, sizeof more);
    g_tireless = strcmp(more, "0") != 0;
    more[0] = 0;
    GetEnvironmentVariableA("CTE_RETRY", more, sizeof more);
    g_retry = strcmp(more, "0") != 0;
    more[0] = 0;
    GetEnvironmentVariableA("CTE_RELOAD", more, sizeof more);
    g_reload = strcmp(more, "0") != 0;
    more[0] = 0;
    GetEnvironmentVariableA("CTE_FRESH", more, sizeof more);
    g_fresh = strcmp(more, "0") != 0;
    more[0] = 0;
    GetEnvironmentVariableA("CTE_PLAIN", more, sizeof more);
    g_plain = strcmp(more, "1") == 0;
    g_thisSince = FileNow();
    more[0] = 0;
    GetEnvironmentVariableA("CTE_PEDCAM", more, sizeof more);
    if (more[0] >= '0' && more[0] <= '2') g_pedZoom = more[0] - '0';
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash);
    RedirectSaves(dir);

    std::string k = key;
    if (k != "gta3" && k != "gtavc" && k != "gtasa") { Log("Tweaks: not started by the launcher, no in-game changes"); return; }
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
