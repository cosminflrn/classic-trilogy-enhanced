// Test: "Retry mission" and what comes back with it, on the games' own code (all three): a player fails a mission in every way there is; the games'
// own functions say where he wakes up and give the weapons, and their own command engine reads and sets time and money. Commands that need a loaded
// city (create a car...) are written down instead. Then: the file beside the autosave, and which running scripts keep the autosave waiting.
// Built and run like loader.cpp: retry.exe gta3|gtavc|gtasa <path of the .exe>.
#include <windows.h>
static short g_testKeys[256]; static HWND TestFront(); static short TestKey(int k) { return g_testKeys[k & 255]; }
static DWORD g_testTick = 1000000; static DWORD TestTick() { return g_testTick; }
#define GetAsyncKeyState TestKey
#define GetForegroundWindow TestFront
#define GetTickCount TestTick
static wchar_t g_exe[MAX_PATH];
static DWORD TestName(HMODULE m, wchar_t* to, DWORD n) { if (m) return GetModuleFileNameW(m, to, n); wcscpy(to, g_exe); return (DWORD)wcslen(to); }
#define GetModuleFileNameW TestName   // the running program's .exe on disk is the game's, as in a real start
#include "../../plugin/src/tweaks.cpp"
static HWND TestFront() { return g_window; }
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
template <class T> static T& At(uint32_t a) { return *(T*)(uintptr_t)a; }
static uint8_t ped[0x1000], car[0x1000]; static int bad; static uint32_t flagVar, flagAt;
static void Mission(bool on) { At<uint32_t>(flagAt) = on; }
static std::vector<std::pair<int, std::vector<uint32_t>>> said;
static bool Did(int op) { for (auto& c : said) if (c.first == op) return true; return false; }
static uint32_t Arg(int op, int i) { for (auto& c : said) if (c.first == op) return c.second[i]; return 0; }
static uint32_t realStep;
static char __fastcall Step(void* script, void*)   // time and money: the game's own; the rest is written down
{
    uint8_t* sc = (uint8_t*)script; uint8_t* code = g_as.sa ? *(uint8_t**)(sc + 0x14) : (uint8_t*)(uintptr_t)(*(uint32_t*)(sc + 0x10) + g_space);
    int op = code[0] | code[1] << 8; uint32_t* local = (uint32_t*)(sc + (g_as.sa ? 0x3C : 0x30));
    if (op == 0xBF || op == 0xC0 || op == 0x109 || op == 0x10B || op == 0x1B8) return ((char (__fastcall*)(void*, void*))(uintptr_t)realStep)(script, nullptr);
    said.push_back({ op, std::vector<uint32_t>(local, local + 8) });
    if (op == 0xA5) local[4] = 0x101; if (op == 0x1F5) local[1] = 0x55; if (op == 0x1C0) local[1] = 2; if (op == 0x51E) local[0] = 7;
    return 0;
}
static void Paint(int model, int a, int b) { *(short*)(car + (g_as.sa ? 0x22 : 0x5C)) = (short)model; uint8_t* c = car + (g_as.sa ? 0x434 : g_as.iiiReturns ? 0x19C : 0x1A0); c[0] = (uint8_t)a; c[1] = (uint8_t)b; *(float*)(car + (g_as.sa ? 0x4C0 : g_as.iiiReturns ? 0x200 : 0x204)) = 850; memset(car + 0x43A, 0xFF, g_as.sa ? 30 : 0); }
static int Money() { uint32_t v = 0; Run(0x10B, { 0 }, &v); return (int)v; }
static uint8_t& State() { return At<uint8_t>(g_as.players + g_as.wb); }
static void Place(uint8_t* e, float x, float y, float z) { float* p = (float*)PlaceOf(e); p[0] = x; p[1] = y; p[2] = z; }
static void Sit(bool in) { if (g_as.sa) { ped[0x46D] = in; *(uint8_t**)(ped + 0x58C) = car; } else { ped[g_as.inVeh] = in; *(uint8_t**)(ped + g_as.inVeh - 4) = car; } }
static void Kind(int t) { At<int>((uint32_t)(uintptr_t)car + (g_as.sa ? 0x594 : g_as.iiiReturns ? 0x284 : 0x29C)) = t; }
static bool g_cover; static int g_covered;
static void Frame(int n = 1) { while (n--) { g_testTick += 33; At<uint32_t>(g_rt.time) += 33; WatchCar(PlayerCar(ped)); WatchHand(ped); RetryFrame(); ReloadFrame(); g_cover = CoverFrame(); if (g_cover) g_covered++; } }
static void Walk(float x0, float y0, float x1, float y1, float step, bool drive = false)
{
    float d = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0)); int n = (int)(d / step) + 1;
    for (int i = 0; i <= n; i++) { float t = (float)i / n; Place(drive ? car : ped, x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, 11); Frame(); }
}
static char failText[] = "failed", otherText[] = "other";
static void* __fastcall FakeGet(void*, void*, const char* key) { return strcmp(key, "M_FAIL") ? otherText : failText; }
static int darkels, sorts; static void __cdecl FakeDarkel() { darkels++; } static void __cdecl FakeSort() { sorts++; }
static void __cdecl Nothing() {}
static void Jump(uint32_t at, void* to) { uint8_t* p = (uint8_t*)(uintptr_t)at; p[0] = 0xE9; *(uint32_t*)(p + 1) = (uint32_t)(uintptr_t)to - at - 5; }
static void SayFailed() { ((void (__cdecl*)(void*, uint32_t, int))(uintptr_t)g_rt.big)(failText, 5000, 1); }
static void Fresh()
{
    Mission(false); State() = 0; Sit(false); Kind(0); memset(g_testKeys, 0, sizeof g_testKeys);
    ForgetWay(); g_haveStart = g_wasOnMission = g_failSaid = false; g_rtStep = RetryNone; At<uint8_t>(g_rt.overridden) = 0; g_car.known = 0; said.clear();
    if (g_rt.area) At<int>(g_rt.area) = 0;
    if (g_rt.level) At<int>(g_rt.level) = 1;
    sorts = 0;
    for (int i = 0; i < g_rt.slots; i++) memset(Gun(ped, i), 0, g_rt.size);
    int* g = Gun(ped, 2); g[0] = 2; g[2] = 12; g[3] = 90; g = Gun(ped, 5); g[0] = 5; g[2] = 8; g[3] = 8;   // a pistol with 90, 8 of something else
    *(float*)(ped + g_rt.armour) = 75;
    Place(ped, 500, 500, 11); Frame(2);
}
static float to[3], heading;
// What the game does with a player who is down or failed: at the end of the wait it asks where to wake him, with its own function
static bool Game(int frames)
{
    for (int i = 0; i < frames; i++)
    {
        Frame();
        if (!State()) continue;
        uint32_t limit = g_as.sa ? 3000 : 4096;
        if (At<uint32_t>(g_rt.time) - DownSince() < limit) continue;
        bool police = State() == 3;
        float at[3] = { 900, 900, 11 }; to[0] = 777; to[1] = 888; to[2] = 5; heading = -1;
        if (police) { if (g_as.sa) ((void (__cdecl*)(float, float, float, float*, float*))(uintptr_t)g_rt.police)(at[0], at[1], at[2], to, &heading); else ((void (__cdecl*)(const float*, float*, float*))(uintptr_t)g_rt.police)(at, to, &heading); }
        else for (int k = 0; k < g_rt.slots; k++) memset(Gun(ped, k), 0, g_rt.size);   // hospital, police station: the weapons are gone
        *(float*)(ped + g_rt.armour) = 0; State() = 0; Place(ped, to[0], to[1], to[2] + 1); Frame();
        return true;
    }
    return false;
}
static void Down(uint8_t how) { Place(ped, 900, 900, 11); State() = how; if (g_as.sa) At<uint8_t>(g_rt.saState) = how; DownSince() = At<uint32_t>(g_rt.time); int* g = Gun(ped, 2); g[2] = g[3] = 3; memset(Gun(ped, 5), 0, g_rt.size); *(float*)(ped + g_rt.armour) = 0; }
static bool Kept() { return Gun(ped, 2)[0] == 2 && Gun(ped, 2)[3] == 90 && Gun(ped, 5)[0] == 5 && Gun(ped, 5)[3] == 8 && *(float*)(ped + g_rt.armour) == 100 && *(float*)(ped + g_rt.armour - (g_as.sa ? 8 : 4)) == 100; }   // more than he had: whole again (owner, 2026-12-31)
static void Say(const char* what, bool ok) { if (!ok) bad++; printf("%s %-70s at %.1f %.1f, weapons %s, car %s\n", ok ? "ok " : "BAD", what, to[0], to[1], Kept() ? "kept" : "gone", Did(0xA5) ? Did(0x36A) ? "back, in it" : "back" : "-"); }
static bool At2(float x, float y) { return fabsf(to[0] - x) < 1.7f && fabsf(to[1] - y) < 1.7f && fabsf(to[2] - 10.2f) < 0.5f; }
static void Begin(bool walk = true) { Fresh(); to[0] = to[1] = 0; if (walk) Walk(500, 500, 500, 520, 0.2f); Mission(true); Frame(3); }
int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    MultiByteToWideChar(CP_ACP, 0, v[2], -1, g_exe, MAX_PATH);
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old; if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) return 1;
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1]; bool vc = g_key == "gtavc", sa = g_key == "gtasa";
    if (!(sa ? LocateAutosaveSa(img) : LocateAutosave(img, vc)) || !LocateRetry(img) || !ApplyRetry()) { printf("%s: not found\n", v[1]); return 1; }
    printf("%s: police 0x%X, message 0x%X, time 0x%X, give 0x%X\n", v[1], g_rt.police, g_rt.big, g_rt.time, g_rt.give);
    // the game's own "on a mission" variable: the offset it reads, and the script's memory it points into
    flagVar = sa ? img.U32(g_as.onMission + 1) : img.U32(g_as.onMission + 2);
    uint32_t space = sa ? img.U32(g_as.onMission + 11) : img.U32(g_as.onMission + 10);
    At<uint32_t>(flagVar) = 0x200; flagAt = space + 0x200;
    At<uint8_t>(g_as.focus) = 0; At<uint32_t>(g_as.players) = (uint32_t)(uintptr_t)ped;
    // the texts aren't loaded here, nor the zones, the models and the rampage: those calls end in ours
    Jump(g_rt.get, (void*)&FakeGet); Jump(g_rt.darkel, (void*)&FakeDarkel); if (g_rt.sort) Jump(g_rt.sort, (void*)&FakeSort);
    Jump(g_rt.request, (void*)&Nothing); Jump(g_rt.load, (void*)&Nothing); oBig = (decltype(oBig))&Nothing;
    if (!sa) { static const uint8_t none[] = { 0x31, 0xC0, 0xC3 }; memcpy((void*)(uintptr_t)CallTo(img, g_rt.police + 12), none, 3); }
    { float home[3] = { 777, 888, 5 };   // one police station
      if (sa) ((void (__cdecl*)(const float*, float, int))0x460780)(home, 0, 0);
      else { memcpy((void*)(uintptr_t)(vc ? 0x933B00 : 0x846228), home, 12); At<uint16_t>(vc ? 0xA10970 : 0x95CC44) = 1; } }
    for (int t : { 2, 5 })   // the slot of a weapon and its model, as weapon.dat would say
        if (sa) { uint8_t* w = ((uint8_t* (__cdecl*)(int, int))(uintptr_t)g_rt.info)(t, 1); *(int*)(w + 0x14) = t; *(int*)(w + 0x0C) = 346; }
        else { uint8_t* w = ((uint8_t* (__cdecl*)(int))(uintptr_t)g_rt.info)(t); if (vc) { *(int*)(w + 0x60) = t; *(int*)(w + 0x54) = 274; } }
    if (vc) *(uint8_t*)(uintptr_t)0x53F1B0 = 0xC3;   // one more user of the weapon's model: none is loaded here
    if (sa) { static uint8_t model[0x100]; At<uint32_t>(0xA9B0C8 + 4 * 346) = (uint32_t)(uintptr_t)model; *(uint8_t*)(uintptr_t)0x4C4BA0 = 0xC3; }
    g_window = (HWND)1;

    if (!LocateScript(img)) { printf("the command engine wasn't found\n"); return 1; }
    realStep = g_step; g_step = (uint32_t)(uintptr_t)&Step;
    { uint32_t t[2] = {}; Run(0xC0, { 14, 37 }); Run(0xBF, {}, t); int was = Money(); Run(0x109, { 0, 1234 }); bool ok = t[0] == 14 && t[1] == 37 && Money() == was + 1234;
      if (!ok) bad++; printf("%s the game's own commands: time %u:%02u, money %d + 1234 = %d\n", ok ? "ok " : "BAD", t[0], t[1], was, Money()); }

    if (g_as.missions) At<int>(g_as.missions) = 5;   // not a new game (that comes further down)
    for (int how = 1; how <= 2; how++)
    {
        const char* n = how == 1 ? "wasted" : "busted"; char t[90];
        Begin(); Down(how); Frame(); Mission(false); bool back = Game(300); sprintf(t, "%s: back in the marker, everything kept", n); Say(t, back && At2(500, 520) && Kept() && !Did(0xA5));
    }
    Begin(); Walk(500, 520, 700, 700, 2); Gun(ped, 2)[3] = 10; SayFailed(); Frame(); Mission(false); { int d = darkels; bool back = Game(300); Say("failed alive: back in the marker", back && At2(500, 520) && Gun(ped, 2)[3] == 90 && darkels == d + 1); }
    Begin(); SayFailed(); Frame(); Mission(false); Frame(5); Down(1); { bool back = Game(300); Say("failed, then killed: the same", back && At2(500, 520) && Kept()); }
    Fresh(); Paint(410, 7, 3); Sit(true); Walk(500, 460, 500, 512, 0.9f, true); Frame(); Sit(false); Walk(501, 512, 500, 520, 0.2f); Run(0xC0, { 9, 30 }); Mission(true); Frame(3);
    { int had = Money(); Run(0x109, { 0, (uint32_t)-500 }); Run(0xC0, { 17, 0 }); Down(1); Frame(); Mission(false); bool back = Game(300); uint32_t t[2]; Run(0xBF, {}, t);
      float y; uint32_t b = Arg(0xA5, 2); memcpy(&y, &b, 4);
      Say("came by car: it's back where he left it, not under him", back && At2(500, 520) && Did(0xA5) && !Did(0x36A) && Arg(0xA5, 0) == 410 && fabsf(y - 512) < 1 && Arg(0x229, 1) == 7 && Arg(0x229, 2) == 3 && Arg(0x224, 1) == 1000);
      bool ok = Money() == had && t[0] == 9 && t[1] == 30; if (!ok) bad++; printf("%s money and time as they were (%d, %u:%02u)\n", ok ? "ok " : "BAD", Money(), t[0], t[1]); }
    Fresh(); Paint(410, 1, 1); Sit(true); Walk(500, 300, 500, 420, 0.9f, true); Sit(false); Walk(500, 420, 500, 520, 0.4f); Mission(true); Frame(3); Down(1); Frame(); Mission(false); { bool back = Game(300); Say("his car is far away: stays out of it", back && !Did(0xA5)); }
    Fresh(); Paint(420, 2, 2); Sit(true); Walk(500, 500, 500, 520, 0.5f, true); Mission(true); Frame(3); SayFailed(); Frame(); Mission(false); { bool back = Game(300); Say("begun in a car, failed alive: back, sitting in it", back && At2(500, 520) && Did(0x36A)); }
    Begin(); Mission(false); { bool back = Game(200); Say("passed: nothing happens", !back); }
    Mission(false); Down(1); { bool back = Game(300); Say("killed later, no mission: as the game has it", back && !Kept() && !At2(500, 520)); }
    Fresh(); Sit(true); Walk(500, 500, 500, 520, 0.5f, true); Mission(true); Frame(3); Down(1); Frame(); Mission(false); { bool back = Game(300); Say("taxi and the like: as the game has it", back && !Kept() && !At2(500, 520)); }
    Begin(); State() = 3; if (sa) At<uint8_t>(g_rt.saState) = 3; DownSince() = At<uint32_t>(g_rt.time); Gun(ped, 2)[3] = 1; SayFailed(); Frame(); Mission(false); { bool back = Game(300); Frame(); Say("the script sends him back itself: its place, weapons kept", back && Kept() && !At2(500, 520)); }
    Fresh(); ForgetWay(); Place(ped, 500, 520, 11); Mission(true); Frame(3); SayFailed(); Frame(); Mission(false); { bool back = Game(300); Say("begun in the first moment after a load", back && At2(500, 520)); }
    Begin(); Down(1); { bool back = Game(900); Say("a mission that never ends: no hanging", back); }
    // the weapon in his hand: the one he had when the mission started, by the scripts' own command (SA's needs a real player: written down)
    { uint8_t& slot = ped[sa ? 0x718 : vc ? 0x504 : 0x498];
      auto held = [&]() { if (sa) return Did(0x1B9) ? (int)Arg(0x1B9, 1) : -1; for (int o = 0x500; o < 0x700; o++) if (ped[o] == 2 && o != 0x504) return 2; return -1; };
      Fresh(); slot = 2; Frame(2); Walk(500, 500, 500, 520, 0.2f); Mission(true); Frame(3); slot = 5; Frame(100); Down(1); slot = 0; Frame(); Mission(false); said.clear(); memset(ped + 0x505, 0, 0x50); bool back = Game(300); Frame(3);
      bool ok = back && held() == 2; if (!ok) bad++; printf("%s the weapon that was in his hand: %d\n", ok ? "ok " : "BAD", held());
      Fresh(); slot = 2; Frame(100); Paint(410, 1, 1); slot = 5; Sit(true); Frame(5); bool kept = g_hand == 2; HandBack(2); Frame(50); bool waits = g_handTo == 2; slot = 0; Sit(false); Frame(10); waits = waits && g_handTo == 2; Frame(20);
      ok = kept && waits && g_handTo == -1; if (!ok) bad++; printf("%s ... begun in a car: what he held before he got in, once he's out of it\n", ok ? "ok " : "BAD"); slot = 0; }
    // the middle of the marker, not the edge he came in at: the script's question as the "stopped in markers" hook sees it
    { static float ask[8]; g_params = (uint32_t)(uintptr_t)ask; ask[1] = 500; ask[2] = 521.4f; ask[3] = 11; ask[4] = ask[5] = 1.5f; ask[6] = 2;
      Begin(); if (!sa) { Mission(false); Frame(); AskedPlace(g_ask[0], 0xF6); Mission(true); Frame(3); }
      Down(1); Frame(); Mission(false); bool back = Game(300); Say("back in the middle of its marker", back && fabsf(to[1] - (sa ? 520 : 521.4f)) < 0.3f);
      g_asked.at = 0; Begin(); ask[1] = 700; AskedPlace(g_ask[0], 0xF6); if (g_asked.at) { bad++; printf("BAD a place he isn't in was kept\n"); } ask[1] = 500; ask[4] = 40; AskedPlace(g_ask[0], 0xF6); if (g_asked.at) { bad++; printf("BAD a whole district was taken for a marker\n"); } }
    if (g_as.missions)
    {
        int& passed = At<int>(g_as.missions); passed = 0; g_early = false;
        Fresh(); Mission(true); Frame(3); Place(ped, 300, 300, 11); Frame(); Mission(false); Frame(2); Walk(300, 300, 400, 300, 1); Down(2);
        { bool back = Game(300); Say("new game, before the first mission: where the opening ended", back && At2(300, 300) && Kept()); }
        Walk(300, 300, 350, 300, 1); Down(1); { bool back = Game(300); Say("and once more", back && At2(300, 300) && Kept()); }
        Mission(false); g_early = false; ForgetWay(); g_wasOnMission = false; Paint(410, 1, 1); Sit(true); Walk(600, 300, 640, 300, 0.9f, true); Down(1);
        { bool back = Game(300); Say("a load before the first mission, in a car", back && fabsf(to[0] - 600) < 2 && Did(0x36A)); }
        Fresh(); g_early = false; passed = 1; Frame(3); Down(2); { bool back = Game(300); Say("after the first mission: as the game has it", back && !Kept()); }
    }
    if (g_rt.area) { Fresh(); Walk(500, 500, 500, 520, 0.2f); At<int>(g_rt.area) = 3; Place(ped, 2000, 2000, 1000); Frame(); Mission(true); Frame(3); Down(1); Frame(); Mission(false); bool back = Game(300); Say("begun indoors: at the door", back && At2(500, 520) && Kept()); }
    if (g_rt.level) { Begin(); At<int>(g_rt.level) = 2; Down(1); Frame(); Mission(false); bool back = Game(300); Say("wasted on another island: back, its ground loaded", back && At2(500, 520) && sorts == 1 && At<int>(g_rt.level) == 1); }

    // the way back into the mission is black, at double speed, in III and VC
    if (!sa)
    {
        static float scale = 1; g_timeScale = (uint32_t)(uintptr_t)&scale; g_covered = 0;
        Begin(); Down(1); Frame(); Mission(false); Game(300); bool black = g_cover && scale == 2; Frame(30); black = black && g_cover; Mission(true); Frame(2); bool still = g_cover; Frame(5);
        bool ok = black && still && !g_cover && scale == 1; if (!ok) bad++; printf("%s back in the marker: black until the mission runs (%d frames)\n", ok ? "ok " : "BAD", g_covered);
        Begin(); Down(1); Frame(); Mission(false); Game(300); Frame(130); ok = !g_cover && scale == 1; if (!ok) bad++; printf("%s ... and not for ever if it doesn't start\n", ok ? "ok " : "BAD"); g_timeScale = 0;
    }
    if (!sa)
    {   // ... with the games' own faded-out picture (III: its loading picture) instead of black
        static uint8_t fade; uint32_t keep = g_fade; bool found = keep != 0; g_fade = (uint32_t)(uintptr_t)&fade; g_preHud = true; g_covered = 0;
        Begin(); Down(1); Frame(); Mission(false); Game(300); fade = 200; int low = 255; bool own = true;
        for (int i = 0; i < 20; i++) { HoldFade(); low = std::min<int>(low, fade); FadeBack(); own = own && fade == 200; Frame(); }
        Mission(true); fade = 255; Frame(8); fade = 0; HoldFade(); int first = fade; FadeBack(); Frame(20); HoldFade(); int last = fade; FadeBack();
        bool ok = found && low == 255 && own && !g_covered && first > 100 && last == 0 && fade == 0; if (!ok) bad++;
        printf("%s ... on the games' own fade: held at %d, then %d, then %d; never black over it (%d)\n", ok ? "ok " : "BAD", low, first, last, g_covered); g_fade = keep; g_preHud = false;
        static uint32_t name = 5, count = 0; g_radioName = (uint32_t)(uintptr_t)&name; g_radio.counter = (uint32_t)(uintptr_t)&count; g_radioBack = 0; RadioCount(0); uint32_t at = img.One("89 1D ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 3C E8");
        ok = name == 0 && count == 1 && at; if (!ok) bad++; printf("%s radio: a press shows the station's name afresh (0x%X)\n", ok ? "ok " : "BAD", at ? img.U32(at + 2) : 0); g_radioName = 0;
    }
    if (vc)
    {   // a new game: no autosave at Ken's office, one after the hotel
        g_hotel = g_hotelBusy = false; auto scene = [](int area) { bool any = false; for (bool busy : { true, true, false, false }) any |= OpeningOver(busy, area); return any; };
        bool ken = scene(0), way = scene(0), arrive = OpeningOver(false, 1), hotel = scene(1), ok = !ken && !way && !arrive && hotel && g_as.area == 0x978810; if (!ok) bad++;
        printf("%s new game: autosave at Ken's office %d, on the way %d, after the hotel's scene %d\n", ok ? "ok " : "BAD", ken, way, hotel);
    }
    {
        static int row; int middle = g_key == "gta3" ? 256 : 192; row = middle; g_brightOn = true; g_brightAt = (uint32_t)(uintptr_t)&row;
        bool ok = PictureGamma() == 1; row = middle * 5 / 4; ok = ok && PictureGamma() < 0.9f; row = middle * 3 / 4; ok = ok && PictureGamma() > 1.1f; if (!ok) bad++;
        printf("%s colours: the PS2's, nothing of ours in the middle of the Brightness row\n", ok ? "ok " : "BAD"); g_brightOn = false; g_brightAt = 0;
    }
    // "Autosaved": the games' own help box, never over another message
    {
        static int state; static char now[64], last[64]; static int shown; uint32_t keep[4] = { g_as.help, g_as.helpState, g_as.helpNew, g_as.helpLast }; bool found = keep[0] && keep[1];
        g_as.help = (uint32_t)(uintptr_t)(void (__cdecl*)(const void*, bool, bool, bool))[](const void*, bool, bool, bool) { shown++; };
        g_as.helpState = (uint32_t)(uintptr_t)&state; g_as.helpNew = (uint32_t)(uintptr_t)now; g_as.helpLast = (uint32_t)(uintptr_t)last;
        auto run = [&](int ms) { for (int t = 0; t < ms; t += 33) { g_testTick += 33; SayAutosaved(); } return shown; };
        g_asSaid = GetTickCount() | 1; state = 2; strcpy(now, "a tip"); strcpy(last, "a tip"); int over = run(20000);          // a long tip
        state = 0; run(300); strcpy(now, "the next tip"); int waiting = run(3000); strcpy(last, now); state = 1; run(8000); int during = shown;   // the next one, set but not on the screen yet
        state = 0; int after = run(1500); g_asSaid = GetTickCount() | 1; state = 1; int never = run(70000); state = 0; int late = run(5000);
        // a short text over a longer one, as the games copy it: what stood behind it is still there
        wchar_t* w = (wchar_t*)now; wchar_t* l = (wchar_t*)last; memset(now, 0, 64); memset(last, 0, 64);
        if (g_as.sa) { strcpy(now, "Press the button to go"); strcpy(now, "Ok"); strcpy(last, "Ok"); } else { wcscpy(w, L"Press the button to go"); wcscpy(w, L"Ok"); wcscpy(l, L"Ok"); }
        g_asSaid = GetTickCount() | 1; int rest = run(1500);
        bool ok = found && !over && !waiting && !during && after == 1 && never == 1 && late == 1 && rest == 2; if (!ok) bad++;
        printf("%s \"Autosaved\" also after a longer message (%d)\n", rest == 2 ? "ok " : "BAD", rest - late);
        printf("%s \"Autosaved\" waits for tips (%d %d %d), then shows once (%d), or not at all (%d)\n", ok ? "ok " : "BAD", over, waiting, during, after, late - after);
        g_as.help = keep[0]; g_as.helpState = keep[1]; g_as.helpNew = keep[2]; g_as.helpLast = keep[3];
    }
    // Reload when wasted or busted
    {
        static uint8_t menu[0x2000]; static uint8_t open, close; wchar_t dir[MAX_PATH], file[MAX_PATH];
        GetTempPathW(MAX_PATH, g_savesW); size_t l = wcslen(g_savesW); if (l && g_savesW[l - 1] == L'\\') g_savesW[l - 1] = 0; wcscat(g_savesW, L"\\reload"); CreateDirectoryW(g_savesW, nullptr);
        swprintf(dir, MAX_PATH, L"%ls\\%ls", g_savesW, sa ? L"GTA San Andreas User Files" : vc ? L"GTA Vice City User Files" : L"GTA3 User Files"); CreateDirectoryW(dir, nullptr);
        auto save = [&](int n, int ago) { swprintf(file, MAX_PATH, L"%ls\\%ls%d.b", dir, sa ? L"GTASAsf" : vc ? L"GTAVCsf" : L"GTA3sf", n); HANDLE h = CreateFileW(file, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); char b[2000] = {}; DWORD w; WriteFile(h, b, 2000, &w, nullptr);
            ULONGLONG t = FileNow() - ago * 10000000ull; FILETIME ft = { (DWORD)t, (DWORD)(t >> 32) }; SetFileTime(h, nullptr, nullptr, &ft); CloseHandle(h); };
        auto gone = [&]() { for (int n = 1; n <= 8; n++) { swprintf(file, MAX_PATH, L"%ls\\%ls%d.b", dir, sa ? L"GTASAsf" : vc ? L"GTAVCsf" : L"GTA3sf", n); DeleteFileW(file); } };
        MenuAt keep = g_menu; g_menu.menu = (uint32_t)(uintptr_t)menu; g_menu.activeOff = 0x10; g_menu.pageOff = 0x20; g_menu.slotOff = 0x30; g_menu.bytePage = sa; g_menu.loadPage = 12; g_menu.mapPage = 6; g_menu.open = (uint32_t)(uintptr_t)&open; g_menu.close = (uint32_t)(uintptr_t)&close; g_menuKnown = true;
        { static const uint8_t ret[] = { 0xC3 }; memcpy((void*)(uintptr_t)g_as.populate, ret, 1); for (int i = 0; i < 8; i++) At<int>(g_as.slots + 4 * i) = 0; }
        g_reloadOn = true; if (g_as.missions) At<int>(g_as.missions) = 5;
        // the menu as the games have it: opens when asked, loads on its page: 0 = nothing, else the slot
        auto die = [&](bool mission) { Fresh(); open = 0; menu[0x10] = 0; memset(menu + 0x20, 0, 32); g_rlNot = 0; g_rlStep = ReloadNone; if (mission) { Mission(true); Frame(3); } Down(1); g_covered = 0; int opened = 0, slot = 0;
            for (int i = 0; i < 300 && !slot && State(); i++) { Game(1); if (open) { open = 0; menu[0x10] = 1; opened++; } if (menu[0x10] && MenuPage() == 12) { slot = MenuSlot(); menu[0x10] = 0; } }
            for (int i = 0; i < 10 && slot; i++) { Frame(); if (open) opened = 99; } return opened > 1 ? -opened : slot; };
        auto say = [&](const char* what, int got, int want) { bool ok = got == want; if (!ok) bad++; printf("%s reload: %-60s slot %d\n", ok ? "ok " : "BAD", what, got); };
        gone(); save(1, 5000); save(4, 100); g_thisSlot = 0; g_thisSince = FileNow() - 50 * 10000000ull;
        say("new game, only other playthroughs' saves: hospital", die(false), 0);
        save(1, 10); say("the autosave made since", die(false), 1);
        save(3, 5); say("his own, newer", die(false), 3);
        gone(); save(1, 5000); save(4, 100); g_thisSlot = 1; say("loaded from the autosave, nothing saved since", die(false), 1);
        if (!g_cover) { bad++; printf("BAD the menu could be seen\n"); }
        say("in a mission: Retry mission has it", die(true), 0);
        g_retryOn = false; say("in a mission, Retry mission off", die(true), 1); g_retryOn = true;
        At<int>(g_as.slots) = 2; say("the save can't be read: hospital", die(false), 0); At<int>(g_as.slots) = 0;
        g_reloadOn = false; say("switched off: hospital", die(false), 0);
        gone(); g_menu = keep; g_menuKnown = false; Fresh();
    }
    // Fresh start: after every load, not for a new game, and not when it's switched off
    {
        wchar_t keep[MAX_PATH]; wcscpy(keep, g_savesW); g_savesW[0] = 0; float* armour = (float*)(ped + g_rt.armour); float* health = armour - (sa ? 2 : 1); if (sa) health[1] = 100;
        auto load = [&](int slot, bool on) { Fresh(); *health = 40; *armour = 0; g_fresh = on; g_loadPageSlot = slot; StateLoaded(); said.clear(); for (int i = 0; i < 5; i++) { Frame(); MomentBack(); } return *health > 99 && *armour > 99 && Did(0x110); };
        bool own = load(3, true), fresh = load(0, true), off = load(3, false); int ammo = Gun(ped, 2)[3]; g_fresh = true;
        bool ok = own && !fresh && !off && *health == 40 && ammo == 90; if (!ok) bad++; printf("%s fresh start: after a load %d, a new game %d, switched off %d\n", ok ? "ok " : "BAD", own, fresh, off); wcscpy(g_savesW, keep);
        // the picture goes dark before the reload
        g_rlStep = ReloadWaits; g_rlSince = g_testTick - 1000; float a = EaseDark(); g_testTick += 400; float b = EaseDark(); g_testTick += 260; float c = EaseDark(); g_rlStep = ReloadNone;
        ok = a == 0 && b > 0.3f && b < 0.7f && c == 1 && EaseDark() == 0; if (!ok) bad++; printf("%s into black before the save comes back: %.2f %.2f %.2f\n", ok ? "ok " : "BAD", a, b, c);
    }
    // VC's opening: his car stands there, the radio was tuned by the script
    if (vc)
    {
        static uint32_t pool[4]; static uint8_t flags[4] = { 0x80, 1, 0x80, 0x80 }, cars[4][0x1000]; static int station, second;
        static const uint8_t none[] = { 0 }; (void)none; pool[0] = (uint32_t)(uintptr_t)cars; pool[1] = (uint32_t)(uintptr_t)flags; pool[2] = 4; static uint32_t poolAt = (uint32_t)(uintptr_t)pool;
        g_ask[4].pool = (uint32_t)(uintptr_t)&poolAt; auto get = +[](void*, void*, int h) __attribute__((fastcall)) -> uint8_t* { return h == 0x101 ? cars[1] : nullptr; }; g_ask[4].get = (uint32_t)(uintptr_t)get;
        oTune = +[](void*, void*, int s, int at) __attribute__((fastcall)) { station = s; second = at; };
        At<int>(g_as.missions) = 0; g_early = false; Fresh(); g_early = false; Mission(true); Frame(3); Tune(cars, nullptr, 3, 61000);
        memcpy(cars[1], car, 0x1000); Paint(410, 9, 8); memcpy(cars[1] + 0x5C, car + 0x5C, 2); memcpy(cars[1] + 0x1A0, car + 0x1A0, 2); *(int*)(cars[1] + 0x29C) = 0; *(void**)(cars[1] + 0x1A8) = nullptr; Place(cars[1], 507, 503, 11); *(float*)(cars[1] + 0x204) = 1000;
        Mission(false); Frame(3); station = second = 0; Walk(500, 500, 700, 500, 1); flags[1] = 0x80; said.clear(); Down(2); bool back = Game(300);
        bool ok = back && At2(500, 500) && Did(0xA5) && Arg(0xA5, 0) == 410 && Arg(0x229, 1) == 9 && !Did(0x36A) && station == 3 && second == 61000; if (!ok) bad++;
        printf("%s VC's opening: his car (%d) and the radio (%d, %d) are back\n", ok ? "ok " : "BAD", Did(0xA5), station, second);
        flags[1] = 1; said.clear(); Walk(500, 500, 700, 500, 1); Down(2); back = Game(300); ok = back && !Did(0xA5); if (!ok) bad++; printf("%s ... no second one while it still stands there\n", ok ? "ok " : "BAD");
        flags[1] = 0x80; At<int>(g_as.missions) = 5; g_early = false; g_tuned.known = false;
    }

    // beside the autosave: written at once while driving, read after a load only when it's that save
    {
        GetTempPathW(MAX_PATH, g_savesW); size_t l = wcslen(g_savesW); if (l && g_savesW[l - 1] == L'\\') g_savesW[l - 1] = 0;
        wchar_t path[MAX_PATH]; MomentFile(path); *wcsrchr(path, L'\\') = 0; CreateDirectoryW(path, nullptr);
        Fresh(); Paint(430, 5, 6); Sit(true); Walk(500, 500, 540, 500, 0.9f, true); Place(ped, 540, 500, 11); if (!sa) car[g_as.iiiReturns ? 0x229 : 0x23C] = 4; Frame(); Run(0xC0, { 20, 15 }); KeepMoment(ped);
        CarState was0 = g_car;
        auto load = [&]() { said.clear(); g_car.known = 0; Sit(false); g_loaded = true; for (int i = 0; i < 5; i++) MomentBack(); };
        g_fresh = false; load(); bool same = Did(0xA5) && Did(0x36A) && Arg(0xA5, 0) == 430 && Arg(0x229, 1) == 5 && Arg(0x10D, 1) == 2 && Arg(0x224, 1) == 850 && !Did(0x110);
        if (sa) { g_testTick += 2000; MomentBack(); }   // the radio only plays in the car
        {   // fresh start: whole again, no police, the car repaired; and nothing said about it
            g_fresh = true; g_thisSlot = 1; float* health = (float*)(ped + g_rt.armour) - (sa ? 2 : 1); g_asSaid = 0;
            *health = 20; *(float*)(ped + g_rt.armour) = 0; if (sa) health[1] = 140; load();
            bool fine = *health == (sa ? 140 : 100) && *(float*)(ped + g_rt.armour) == 100 && Did(0x110) && !Did(0x10D) && Did(0xA5) && Arg(0x224, 1) == 1000 && !g_asSaid; if (!fine) bad++;
            printf("%s the autosave, fresh: health %.0f, armour %.0f, no police (%d), car %d\n", fine ? "ok " : "BAD", *health, *(float*)(ped + g_rt.armour), Did(0x110), (int)Arg(0x224, 1));
        }
        {   // the weapon in his hand is in the file; a file from before that still brings the car
            uint8_t& slot = ped[sa ? 0x718 : vc ? 0x504 : 0x498]; slot = 5; g_handTo = -1; bool on = PlayerCar(ped) != nullptr; KeepMoment(ped); slot = 0; g_handTo = -1; load(); int to5 = g_handTo;
            wchar_t p[MAX_PATH]; MomentFile(p); Moment m; HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr); DWORD n; ReadFile(h, &m, sizeof m, &n, nullptr);
            m.size = offsetof(Moment, hand); m.inCar = 1; m.car = was0; SetFilePointer(h, 0, nullptr, FILE_BEGIN); WriteFile(h, &m, m.size, &n, nullptr); SetEndOfFile(h); CloseHandle(h);
            load(); bool fine = !on && to5 == 5 && Did(0xA5) && g_handTo == -1; if (!fine) bad++; printf("%s the autosave keeps the weapon in his hand (%d); an older file still counts (%d)\n", fine ? "ok " : "BAD", to5, Did(0xA5));
        }
        Place(ped, 560, 500, 11); load(); bool other = Did(0xA5);
        Place(ped, 540, 500, 11); Run(0x109, { 0, 5 }); load(); bool money = Did(0xA5);
        bool ok = same && !other && !money; if (!ok) bad++;
        printf("%s autosave: back in his car (%d), wanted level too; not in another save (%d, %d)\n", ok ? "ok " : "BAD", same, other, money);
    }
    {
        static uint8_t runs[3][0x100]; uint32_t size = sa ? 200000 : vc ? 0x370E8 : 0x20000; int mark = sa ? 0xDC : vc ? 0x7A : 0x79, place = sa ? 0x14 : 0x10; uint32_t from = sa ? 0xA49960 : 0;
        for (int i = 0; i < 3; i++) { *(uint32_t*)runs[i] = i < 2 ? (uint32_t)(uintptr_t)runs[i + 1] : 0; *(uint32_t*)(runs[i] + place) = from + 0x1000 * (i + 1); runs[i][mark] = 1; }
        At<uint32_t>(g_scripts) = (uint32_t)(uintptr_t)runs[0];
        bool a = MissionScriptRuns(); *(uint32_t*)(runs[1] + place) = from + size + 500; bool b = MissionScriptRuns();
        bool ok = !a && b; if (!ok) bad++;
        printf("%s autosave: background scripts don't stop it, a running mission does\n", ok ? "ok " : "BAD");
    }
    printf(bad ? "%d WRONG\n" : "all right\n", bad);
    return bad != 0;
}
