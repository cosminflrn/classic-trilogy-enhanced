// Test, on the games' own code: the loading screens. The game's own function draws its picture and its bar (everything else in it is cut out); what
// reaches the sprite's drawing is measured at 3440x1440, before and after, with the Widescreen Fix's rule (a picture covering the whole screen gets
// black sides) applied to it. SA: its bar, from where the Widescreen Fix puts it. Built and run like loader.cpp: fill.exe gta3|gtavc|gtasa <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
#include <array>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
template <class T> static T& At(uint32_t a) { return *(T*)(uintptr_t)a; }
static int bad;
static void Say(const char* what, bool ok, const char* f, ...) { va_list a; va_start(a, f); printf("%s %-58s ", ok ? "ok " : "BAD", what); vprintf(f, a); printf("\n"); va_end(a); if (!ok) bad++; }
static const int W = 3440, H = 1440;
static std::vector<std::array<float, 4>> pics, rects; static std::vector<void*> who;
static bool Whole(const std::array<float, 4>& r) { return std::min(r[0], r[2]) <= 0.5f && std::max(r[0], r[2]) >= W - 0.5f && std::min(r[1], r[3]) <= 0.5f && std::max(r[1], r[3]) >= H - 0.5f; }
static bool Fills(const std::array<float, 4>& r) { return !Whole(r) && std::min(r[0], r[2]) == 0 && std::max(r[0], r[2]) > W - 0.6f && std::min(r[1], r[3]) == 0 && std::max(r[1], r[3]) == H; }
static void Keep(std::vector<std::array<float, 4>>& l, const float* r) { l.push_back({ r[0], r[1], r[2], r[3] }); }
static void __fastcall Draw(void* s, void*, const float* r, const void*) { who.push_back(s); Keep(pics, r); }
static void __fastcall Fade(void* s, void*, const float* r, const void*, const void*, const void*, const void*) { who.push_back(s); Keep(pics, r); }
static void __cdecl Rect(const float* r, const void*) { Keep(rects, r); }
static float bar[5]; static void __cdecl Bar(float x, float y, int w, int h, float d, int, int, int, uint32_t, uint32_t) { bar[0] = x; bar[1] = y; bar[2] = (float)(w & 0xFFFF); bar[3] = (float)(h & 0xFF); bar[4] = d; }
static void Jump(uint32_t from, void* to) { At<uint8_t>(from) = 0xE9; At<uint32_t>(from + 1) = (uint32_t)(uintptr_t)to - from - 5; }
int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old; if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) return 1;
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1];
    bool vc = g_key == "gtavc", sa = g_key == "gtasa";
    SetEnvironmentVariableA("CTE_REAL", "1"); MH_Initialize(); BuildTweaks(g_key, 2); (void)(sa ? LocateAutosaveSa(img) : LocateAutosave(img, vc));
    bool there = false; for (auto& t : g_tweaks) if (t.Name == "Loading screens fill the screen") there = t.Locate(img) && t.Apply(t);
    if (!there) { printf("not found\n"); return 1; }
    At<int>(g_fill.width) = W; At<int>(g_fill.height) = H;
    printf("   %d places draw a loading picture\n", (int)g_fill.sites.size());
    Jump(g_fill.draw, (void*)&Draw); if (g_fill.fade) Jump(g_fill.fade, (void*)&Fade);
    {   // a load during a cutscene: the game's own loop that empties the players; ending the scene and emptying are stand-ins that look at the player
        auto run = [&](volatile uint32_t* players) {
            uint32_t from = g_endScene.site - 2, out = g_endScene.site + (sa ? 14 : 18); uint8_t was = At<uint8_t>(out); At<uint8_t>(out) = 0xC3;   // one past the loop
            uint32_t a = from, b = (uint32_t)(uintptr_t)players, c = 2;
            if (sa) __asm__ volatile("call *%%eax" : "+a"(a), "+S"(b), "+D"(c) : : "ecx", "edx", "memory", "cc");
            else __asm__ volatile("pushl %%ebp\n pushl %%ebx\n movl %%edx, %%ebp\n xorl %%ebx, %%ebx\n call *%%eax\n popl %%ebx\n popl %%ebp" : "+a"(a), "+d"(b) : : "ecx", "memory", "cc");
            At<uint8_t>(out) = was;
        };
        static volatile uint32_t two[200]; static volatile int ended, late, cleared; bool found = false; uint8_t keepEnd[5], keepClear[5];
        Tweak* mine = nullptr; for (auto& t : g_tweaks) if (t.Name == "Load or new game during a cutscene") { mine = &t; found = t.Locate(img); }
        if (!found) { printf("not found\n"); return 1; }
        memcpy(keepEnd, (void*)(uintptr_t)g_endScene.end, 5); memcpy(keepClear, (void*)(uintptr_t)g_endScene.clear, 5);
        Jump(g_endScene.end, (void*)+[]() { ended++; if (!two[0]) late++; At<int>(g_endScene.loaded) = 0; });
        Jump(g_endScene.clear, (void*)+[](uint32_t* p, void*) __attribute__((fastcall)) { *p = 0; cleared++; });
        int on = sa ? 2 : 1; two[0] = 5; At<int>(g_endScene.loaded) = on; run(two); bool before = ended == 0 && At<int>(g_endScene.loaded) == on;   // so ClearForRestart ends it with nobody there
        bool set = mine->Apply(*mine); cleared = 0; two[0] = 5; run(two); bool after = ended == 1 && !late && cleared == (sa ? 2 : 1) && !two[0];
        two[0] = 5; run(two); bool none = ended == 1; two[0] = 0; At<int>(g_endScene.loaded) = on; run(two); bool nobody = ended == 1; At<int>(g_endScene.loaded) = 0;
        Say("a load during a cutscene", before && set && after && none && nobody, "the scene ends while the player is still there (%d%d%d%d%d)", before, set, after, none, nobody);
        memcpy((void*)(uintptr_t)g_endScene.end, keepEnd, 5); memcpy((void*)(uintptr_t)g_endScene.clear, keepClear, 5);
    }
    {   // shadows: the game's own sun (its time cycle's sums are checked by eye in cte.log) and lamps
        bool found = false; for (auto& t : g_tweaks) if (t.Name == "Shadows from the sun and lamps") found = t.Locate(img) && t.Apply(t);
        if (!found) { printf("not found\n"); return 1; }
        float o[33][5]; At<int>(g_castAt.now) = 3; float* s = &At<float>(g_castAt.sun + 36); s[0] = 0.5f; s[1] = 0.5f; s[2] = 0.7f; At<int16_t>(g_castAt.strength) = 204; At<int16_t>(g_castAt.count) = 2;
        static uint8_t moved[200]; At<uint32_t>(g_castAt.code + 2) = (uint32_t)(uintptr_t)moved + g_castAt.off; uint8_t* l = moved;   // as the Limit Adjuster does
        memset(l, 0, g_castAt.size * 2); float a[] = { 10, 20, 30, 0, 0, 0, 12, 0.5f, 0.9f, 0.2f }; memcpy(l, a, sizeof a); memcpy(l + g_castAt.size, a, sizeof a); l[g_castAt.size + g_castAt.kind] = 1;   // the second: a headlight
        int n = ShadowLights(o, 33); bool day = n == 2 && o[0][2] == 0.7f && fabsf(o[0][4] - 0.8f) < 0.01f && o[1][0] == 10 && o[1][2] == 30 && o[1][3] == 12 && o[1][4] == 0.9f;
        s[2] = -0.3f; ShadowLights(o, 33); Say("shadows: the sun by day, lamps, no headlights, no sun at night", day && o[0][4] == 0, "%d lights", n); At<int16_t>(g_castAt.count) = 0; At<int16_t>(g_castAt.strength) = 0;
    }
    {   // wet roads: the game's own weather code makes them wet (III, VC); none under a roof
        bool found = false; for (auto& t : g_tweaks) if (t.Name == "Wet roads") found = t.Locate(img) && t.Apply(t);
        if (!found) { printf("not found\n"); return 1; }
        float& wet = At<float>(g_wetAt.wet); int& cam = At<int>(g_wetAt.cam); int& player = At<int>(g_wetAt.player); int none = 0; int& area = g_wetAt.area ? At<int>(g_wetAt.area) : none;
        cam = player = area = 0; wet = 1; Sleep(1100); float rain = RoadsWet(); cam = 8; Sleep(100); float soon = RoadsWet(); Sleep(600); RoadsWet(); Sleep(600); float roof = RoadsWet();
        cam = 0; player = 8 | 1; Sleep(1100); float him = RoadsWet(); player = 1; Sleep(1100); float other = RoadsWet(); float inside = 0; if (g_wetAt.area) { area = 3; Sleep(1100); inside = RoadsWet(); area = 0; }
        wet = 0; Sleep(1100); float dry = RoadsWet(); uint32_t expect[] = { 0x8F5FF8, 0x9B6A9C, 0xC81308 };
        Say("wet roads: rain, a tunnel, indoors, dry", g_wetAt.wet == expect[vc ? 1 : sa ? 2 : 0] && rain == 1 && soon > 0.7f && soon < 1 && roof == 0 && him == 0 && other == 1 && inside == 0 && dry == 0, "%.0f, %.2f and %.0f, %.0f, %.0f", rain, soon, roof, inside, dry);
        player = 0;
    }
    {   // cars and people as boxes, the ground's map, the games' own shadows
        bool a = false, b = false, c = !sa; for (auto& t : g_tweaks) { if (t.Name == "Shadows of cars and people") a = t.Locate(img) && t.Apply(t); if (t.Name == "The game's own shadows away") b = t.Locate(img) && t.Apply(t); if (t.Name == "Colour filter without the orange") c = t.Locate(img) && t.Apply(t); }
        if (!a || !b || !c) { printf("not found %d %d %d\n", a, b, c); return 1; }
        static uint8_t cars[3][0xA18], peds[2][0x7C4], flag[3] = { 1, 0x81, 1 }, two[2] = { 1, 1 }, info[0x40], col[0x40]; static void* pc[3] = { cars, flag, (void*)2 }; static void* pp[3] = { peds, two, (void*)2 };
        uint8_t* car = cars[0]; uint8_t* man = peds[0]; static float mats[2][16]; float* m = sa ? mats[0] : (float*)(car + 4); float* p = sa ? mats[1] : (float*)(man + 4); for (float* q : { m, p }) { q[0] = q[5] = q[10] = 1; q[12] = 5; q[13] = 6; q[14] = 7; } p[12] = 9;
        if (sa) { *(float**)(car + 0x14) = mats[0]; *(float**)(man + 0x14) = mats[1]; car[0x1C] = man[0x1C] = 0x80; *(uint16_t*)(car + 0x22) = 110; } else { car[0x52] = man[0x52] = 4; *(int16_t*)(car + 0x5C) = 110; }
        memcpy(peds[1], peds[0], sizeof peds[0]); if (sa) peds[1][0x1C] = 0; else { *(uint8_t*)(cars[0] + g_carSize) = 0; memcpy((uint8_t*)peds + g_pedSize, peds, g_pedSize); ((uint8_t*)peds + g_pedSize)[0x52] = 0; }   // the second man: hidden
        *(float*)(man + (sa ? 0x540 : vc ? 0x354 : 0x2C0)) = 100; float* bb = (float*)(col + (sa ? 0 : vc ? 0x10 : 0x14)); float size[] = { -1, -2.9f, -0.7f, 1, 2.9f, 0.85f }; memcpy(bb, size, sizeof size);
        *(void**)(info + (sa ? 0x14 : 0x1C)) = col; At<void*>((sa ? 0xA9B0C8 : vc ? 0x92D4C8 : 0x83D408) + 440) = info; uint32_t keepC = At<uint32_t>(g_carPool), keepP = At<uint32_t>(g_pedPool); At<void*>(g_carPool) = pc; At<void*>(g_pedPool) = pp;
        float o[48][12], eye[3] = { 0, 0, 9 }; int n = ShadowBoxes(o, 48, eye); Say("a car and a man are boxes; free places and the hidden aren't", n == 4 && fabsf(o[0][0] - 5) < 0.01f && o[0][3] > 0.9f && o[0][7] == 2.9f && o[1][2] > o[0][2] && fabsf(o[2][0] - 9) < 0.01f && o[3][2] > 7, "%d boxes", n);
        At<uint32_t>(g_carPool) = keepC; At<uint32_t>(g_pedPool) = keepP;
        uint8_t code[5]; memcpy(code, (void*)(uintptr_t)g_downLine, 5); static int line; line = 0; static uint32_t player[200]; uint32_t keepPl = At<uint32_t>(g_as.players);
        Jump(g_downLine, (void*)+[](const float* from, const float*, uint8_t* point, void**, int buildings) __attribute__((cdecl)) -> char { line++; int s = from[0] > 0 ? g_key == "gtasa" ? 9 : 2 : 1; point[g_key == "gtasa" ? 0x23 : 0x22] = (uint8_t)s; return buildings == 1; });
        *(void**)(uintptr_t)(g_as.players + At<uint8_t>(g_as.focus) * g_as.stride) = man; (void)player; (void)keepPl; const uint8_t* g = nullptr; for (int i = 0; i < 200; i++) g = WetGround(eye);
        int asked = line; WetGround(eye); bool good = g != nullptr; for (int x = -48; x < 48 && g; x++) good = good && g[5 * 96 + (x + 96) % 96] == (x >= 0 ? 0 : 255); Say("the ground: grass doesn't mirror, tarmac does", good && asked == 96 * 96 && line == asked, "%d asked once", asked);
        At<uint32_t>(g_as.players + At<uint8_t>(g_as.focus) * g_as.stride) = 0; memcpy((void*)(uintptr_t)g_downLine, code, 5);
        if (!sa)
        {
            for (int i = 0; i < 3; i++) At<int16_t>(g_old[i].was) = 200; g_ownShadows = 0; OldShadowsFrame(); bool theirs = g_old[0].now == 200; ShadowsDrawn(); OldShadowsFrame(); bool ours = !g_old[0].now && !g_old[2].now && At<uint32_t>(g_old[1].at) == (uint32_t)(uintptr_t)&g_old[1].now; Sleep(600); OldShadowsFrame();
            Say("the game's own shadows: gone while ours are drawn", theirs && ours && g_old[1].now == 200, "%d %d, %X %X %X", theirs, ours, At<uint32_t>(g_old[0].at), At<uint32_t>(g_old[1].at), (uint32_t)(uintptr_t)&g_old[1].now); At<int16_t>(g_old[0].was) = 0;
        }
        else { static int drawn; drawn = 0; auto was = oCarShadow; oCarShadow = +[](void*, int) __attribute__((cdecl)) { drawn++; }; g_ownShadows = 0; CarShadow(nullptr, 0); ShadowsDrawn(); CarShadow(nullptr, 0); Say("the game's own shadows: gone while ours are drawn", drawn == 1, ""); oCarShadow = was;
            uint32_t k = Greyer(0x80205090); Say("SA's orange filter: a quarter of its colour", (k >> 24) == 0x80 && (k & 255) < 0x70 && ((k >> 16) & 255) > 0x40, "90 50 20 -> %02X %02X %02X", k & 255, (k >> 8) & 255, (k >> 16) & 255); }
    }
    if (sa)
    {
        static void* engine[16]; for (auto& e : engine) e = (void*)+[](int, void*) -> int { return 1; };
        At<void*>(0xC97B24) = engine; At<uint8_t>(0x727350) = 0xC3; At<uint8_t>(0x727B60) = 0xC3;
        auto splash = (void(*)())0x58FF60; uint8_t& fading = At<uint8_t>(0xBAB31C); uint8_t& gone = At<uint8_t>(0xBAB33D); At<int>(0x8D093C) = 1;
        fading = gone = 0; splash(); bool was = pics.size() == 1 && Whole(pics[0]); pics.clear();
        static uint8_t chart[8]; (void)chart; Jump(g_fill.bar, (void*)&Bar);
        // MinHook needs the function's own first bytes: the stand-in goes behind it
        uint32_t own = g_fill.bar; g_fill.bar = 0; FillStart(); g_fill.bar = own; oBarChart = Bar;
        splash(); Say("SA: one picture", was && pics.size() == 1 && Fills(pics[0]), "%.2f x %.0f", pics[0][2], pics[0][1]); pics.clear();
        fading = 1; splash(); Say("SA: one picture into the next", pics.size() == 2 && Fills(pics[0]) && Fills(pics[1]), ""); pics.clear(); fading = 0;
        float s = H * 4 / 3.0f, x = (W - s) / 2 + s * 50 / 640; splash();
        BarChart(x, H * 408 / 448.0f, (int)(s * 180 / 640), 32, 40, 0, 0, 1, 0, 0);
        Say("SA: the bar", fabsf(bar[0] - W * 50 / 640.0f) < 0.01f && bar[2] == (int)(W * 180 / 640.0f) && fabsf(bar[1] - H * 408 / 448.0f) < 0.1f && bar[3] == 32 && bar[4] == 40, "from %.0f, %.0f wide (was %.0f, %.0f)", bar[0], bar[2], x, s * 180 / 640);
        s = H * 16 / 9.0f; x = (W - s) / 2 + s * 111 / 1920; splash(); BarChart(roundf(x), 1312, (int)(s * 410 / 1920), 32, 40, 0, 0, 1, 0, 0);
        Say("SA: the bar on a 16:9 picture", fabsf(bar[0] - W * 111 / 1920.0f) < 0.01f && bar[2] == (int)(W * 410 / 1920.0f), "from %.0f, %.0f wide", bar[0], bar[2]);
        BarChart(x, 1312, 500, 32, 40, 0, 0, 1, 0, 0); Say("SA: any other bar (health, clothes)", bar[0] == x && bar[2] == 500, "as it was");
        printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
    }
    // LoadingScreen: no file read, no Direct3D; the picture, the bars and their sums are the game's
    uint32_t fn = vc ? 0x4A69D0 : 0x48D770, splash = vc ? 0x4A6E80 : 0x48D550, start = vc ? 0x4A72C0 : 0x48CF10, rect = vc ? 0x577B00 : CallTo(img, 0x48D8E0);
    if (!vc) { rect = 0; for (uint32_t a = 0x48D8D7; a < 0x48D960 && !rect; a++) if (img.B(a) == 0xE8 && img.Has(CallTo(img, a), 1)) rect = CallTo(img, a) == 0x4BA330 ? 0 : CallTo(img, a); }
    At<uint8_t>(splash) = 0xB8; At<uint32_t>(splash + 1) = g_fill.sprite; At<uint8_t>(splash + 5) = 0xC3;
    Jump(start, (void*)+[](int, int, int, int, int, int, int) -> int { return 1; }); Jump(rect, (void*)&Rect);
    for (uint32_t a = fn; a < fn + (vc ? 0x3A2 : 0x2AE); a++)
    {
        if (img.B(a) != 0xE8) continue;
        uint32_t to = CallTo(img, a);
        if (!img.Has(to, 1) || to >= img.Base + 0x300000 || to < 0x401000) continue;
        uint32_t keep[] = { splash, start, rect, g_fill.draw, 0x4F8C20, 0x4BA330, 0x541570 };   // CRGBA's and CRect's own are the game's
        if (std::find(std::begin(keep), std::end(keep), to) == std::end(keep)) for (int i = 0; i < 5; i++) At<uint8_t>(a + i) = 0x90;
    }
    auto screen = (void(__cdecl*)(const char*, const char*, const char*))(uintptr_t)fn;
    At<int>(vc ? 0x9B48F0 : 0x8F4378) = 0;
    screen("a", "b", "c"); auto bars = rects; bool first = pics.size() == 1 && Fills(pics[0]); pics.clear(); rects.clear(); FillStart();
    screen("a", "b", "c");
    Say("the picture", first && pics.size() == 1 && Fills(pics[0]) && who.back() == (void*)(uintptr_t)g_fill.sprite, "%.2f x %.0f", std::max(pics[0][0], pics[0][2]), std::max(pics[0][1], pics[0][3]));
    float a = 1e9f, b = 0; for (auto& r : rects) { a = std::min(a, std::min(r[0], r[2])); b = std::max(b, std::max(r[0], r[2])); }
    Say("its bar is the game's, made for the whole width", rects.size() >= 2 && rects.size() == bars.size() && a > 0.03f * W && a < 0.09f * W && b > 0.7f * W && b < 0.97f * W, "%d pieces, from %.0f to %.0f of %d", (int)rects.size(), a, b, W);
    pics.clear(); float whole[4] = { 0, (float)H, (float)W, 0 }; FillDraw((void*)0x1234, nullptr, whole, nullptr); Say("any other picture over the whole screen", Whole(pics[0]), "as it was");
    pics.clear(); float part[4] = { 10, 500, 400, 20 }; FillDraw((void*)(uintptr_t)g_fill.sprite, nullptr, part, nullptr); Say("a small one", pics[0][0] == 10 && pics[0][2] == 400, "as it was");
    pics.clear(); FillFade((void*)(uintptr_t)g_fill.sprite, nullptr, whole, nullptr, nullptr, nullptr, nullptr); Say("fading in", Fills(pics[0]), "");
    {   // in a menu the Widescreen Fix's screen is 16:9 (2560 of 3440) and everything is moved by 440 afterwards
        uint8_t* open = nullptr; static uint8_t menu[0x2000]; MenuAt keep = g_menu; bool known = g_menuKnown; g_menuKnown = true; g_menu.menu = (uint32_t)(uintptr_t)menu; open = menu + g_menu.activeOff; *open = 1;
        At<int>(g_fill.width) = 2560; pics.clear(); float all[4] = { 0, (float)H, 2560, 0 }; FillDraw((void*)(uintptr_t)g_fill.sprite, nullptr, all, nullptr); auto r = pics[0]; bool covers = r[3] <= 0.5f && r[2] >= 2559.5f && r[1] >= H - 0.5f;
        Say("the picture on quitting, in the menu", std::min(r[0], r[2]) == -440 && std::max(r[0], r[2]) == 3000 && !covers, "from %.0f to %.0f", std::min(r[0], r[2]) + 440, std::max(r[0], r[2]) + 440);
        At<int>(g_fill.width) = W; g_menu = keep; g_menuKnown = known;
    }
    if (vc)
    {
        static std::string got; oLoadSplash = +[](const char* n) __attribute__((cdecl)) -> void* { got = n ? n : "(none)"; return nullptr; }; At<uint8_t>(g_as.focus) = 0; static uint32_t nobody[2]; if (g_as.players) { }
        LoadSplash("loadsc0"); std::string a1 = got; LoadSplash("LOADSC7"); std::string a2 = got; LoadSplash("OUTRO"); Say("VC: one picture from the start on, never its title", a1 == a2 && a1 != "loadsc0" && got == "OUTRO", "%s", a1.c_str()); (void)nobody;
    }
    printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
}
