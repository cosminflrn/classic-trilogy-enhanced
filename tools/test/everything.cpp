// Test: everything at once, as the owner plays (his rule, 2026-12-31): every option on, every mod loaded over the game, the jumps the Widescreen Fix
// adds once the game runs, then all our changes, early and late. What the launcher would show as "not applied" and isn't expected here is a
// failure. Then a mission fails, through the game's own script engine, with all of that in place.
// Built and run like loader.cpp: everything.exe gta3|gtavc|gtasa <path of the .exe> <path of each mod's .asi>...
#include <windows.h>
static wchar_t g_exe[MAX_PATH];
static DWORD TestName(HMODULE m, wchar_t* to, DWORD n) { if (m) return GetModuleFileNameW(m, to, n); wcscpy(to, g_exe); return (DWORD)wcslen(to); }
#define GetModuleFileNameW TestName   // the running program's .exe on disk is the game's, as in a real start
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
static std::vector<std::string> skipped;
void Log(const char* f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); if (!strncmp(b, "Tweak skipped: ", 15)) skipped.push_back(b + 15); else if (strncmp(b, "Tweak applied", 13)) printf("   log: %s\n", b); }
static uint32_t& At(uint32_t a) { return *(uint32_t*)(uintptr_t)a; }
int main(int c, char** v)
{ SetEnvironmentVariableA("CTE_REAL", "1");
    setvbuf(stdout, nullptr, _IONBF, 0);
    MultiByteToWideChar(CP_ACP, 0, v[2], -1, g_exe, MAX_PATH);
    g_key = v[1]; bool vc = g_key == "gtavc", sa = g_key == "gtasa";
    Image img = Pristine();
    if (img.Data.empty()) { printf("can't read the .exe\n"); return 1; }
    DWORD old; if (!VirtualProtect((void*)(uintptr_t)img.Base, img.Data.size(), PAGE_EXECUTE_READWRITE, &old)) return 1;
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    memcpy((void*)(uintptr_t)img.Base, img.Data.data(), 0x1000);          // the headers: that's how mods find the game
    for (int i = 3; i < c; i++) { HMODULE h = LoadLibraryA(v[i]); if (auto in = h ? (void (*)())GetProcAddress(h, "InitializeASI") : nullptr) in(); printf("   mod %s: %s\n", strrchr(v[i], '\\') + 1, h ? "loaded" : "NOT LOADED"); if (!h) skipped.push_back(v[i]); }

    g_handling = 2; g_quickSlot = 1; g_tireless = true; g_retry = true;
    MH_Initialize(); BuildTweaks(g_key, 2);
    ApplyAll(false, false);
    static uint8_t ret = 0xC3; VirtualProtect(&ret, 1, PAGE_EXECUTE_READWRITE, &old);
    std::vector<uint32_t> jumps = { img.One(sa ? "A0 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? A0 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 80 3D ?? ?? ?? ?? 01 0F 84 ?? ?? ?? ?? A0 ?? ?? ?? ?? 84 C0 0F 85 ?? ?? ?? ?? 56 8B 74 24 08"
        : vc ? "80 3D ?? ?? ?? ?? 01 53 8B 5C 24 10 55 8B 6C 24 0C 75 03 5D 5B C3 31 C0" : "80 3D ?? ?? ?? ?? 01 75 07 C3 8D 80 00 00 00 00 8B 44 24 04 68 00 01 00 00") };   // CHud::SetHelpMessage
    if (!sa && !vc) jumps.push_back(0x40B900);                           // CCollision::SortOutCollisionAfterLoad
    for (uint32_t j : jumps) if (j) { *(uint8_t*)(uintptr_t)j = 0xE9; At(j + 1) = (uint32_t)(uintptr_t)&ret - j - 5; }
    ApplyAll(true, true);
    // need the running game (its menu tables, its memory) or a mod that is downloaded
    static const char* fine[] = { "Frame limiter locked", "Trails kept on", "Locked menu rows", "Quicker behind a retry's", "Quick load: no menu click", "No blinking hint", "Cars and people from farther away" };
    int bad = 0;
    for (auto& s : skipped) { bool ok = false; for (auto f : fine) if (s.find(f) == 0) ok = true; if (!ok) { bad++; printf("BAD not applied: %s\n", s.c_str()); } }
    printf("%s %s: %u changes, %u left out, help box %s\n", bad ? "BAD" : "ok ", v[1], (unsigned)g_tweaks.size(), (unsigned)skipped.size(), g_as.help && g_as.helpState ? "found" : "NOT FOUND");
    if (!g_as.help || !g_as.helpState || !g_retryOn || !g_step) bad++;

    // a mission that says it failed: print_big M_FAIL, ONMISSION = 0
    static uint8_t ped[0x1000]; At(g_as.players) = (uint32_t)(uintptr_t)ped; *(uint8_t*)(uintptr_t)g_as.focus = 0;
    uint32_t space = sa ? 0xA49960 : g_space, flagVar = img.U32(g_as.onMission + (sa ? 1 : 2)); At(flagVar) = 0x300; At(space + 0x300) = 0;
    static char text[] = "failed"; struct T { static void* __fastcall Get(void*, void*, const char* k) { return strcmp(k, "M_FAIL") ? nullptr : text; } };
    *(uint8_t*)(uintptr_t)g_rt.get = 0xE9; At(g_rt.get + 1) = (uint32_t)(uintptr_t)&T::Get - g_rt.get - 5;   // the texts aren't loaded here
    static uint8_t wanted[0x400], data[0x100];                           // his wanted level: III, VC in the ped, SA in the player's data
    if (sa) { *(uint8_t**)data = wanted; *(uint8_t**)(ped + 0x480) = data; } else *(uint8_t**)(ped + (vc ? 0x5F4 : 0x53C)) = wanted;
    float* p = (float*)(ped + (sa ? 4 : 0x34)); p[0] = 500; p[1] = 520; p[2] = 11;
    auto frames = [&](int n) { while (n--) { At(g_rt.time) += 33; RetryFrame(); Sleep(33); } };
    frames(3); At(space + 0x300) = 1; frames(3);
    alignas(16) static uint8_t script[0x100]; std::vector<uint8_t> line = { 0xBA,0x00 };
    if (sa) line.push_back(9);                                           // SA: "a short text follows"
    for (uint8_t b : { 'M','_','F','A','I','L','\0','\0' }) line.push_back(b);
    for (uint8_t b : { 5,0x88,0x13, 4,1,  0x04,0x00, 2,0x00,0x03, 4,0 }) line.push_back(b);
    static uint8_t code[64]; memcpy(code, line.data(), line.size());
    if (sa) { *(uint8_t**)(script + 0x10) = code; *(uint8_t**)(script + 0x14) = code; } else At((uint32_t)(uintptr_t)script + 0x10) = (uint32_t)(uintptr_t)code - space;
    for (int i = 0; i < 2; i++) ((char (__fastcall*)(void*, void*))(uintptr_t)g_step)(script, nullptr);
    frames(45);
    bool going = g_failSaid && g_rtStep == RetryGo && Info()[g_as.wb] == 3; if (!going) bad++;
    printf("%s %s: the script says the mission failed, he's on the way back (%d %d %d)\n", going ? "ok " : "BAD", v[1], g_failSaid, g_rtStep, Info()[g_as.wb]);
    printf(bad ? "%d WRONG\n" : "all right\n", bad);
    TerminateProcess(GetCurrentProcess(), bad != 0);
}
