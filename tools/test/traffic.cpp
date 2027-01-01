// Test: traffic.inl and the louder voices, on the games' own code. (1) Calm drivers (all three): made-up cars in the vehicle pool. (2) III, VC: the
// game's own "which car next" and, III, its ChooseModel: what the first 1000 cars after a load are, before and after. (3) III, VC: the volume a
// mission's voice gets. Built and run like loader.cpp: traffic.exe gta3|gtavc|gtasa <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
#include <map>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
template <class T> static T& At(uint32_t a) { return *(T*)(uintptr_t)a; }
static int bad; static bool sa, vc;
static void Say(const char* what, bool ok, const char* f, ...) { va_list a; va_start(a, f); printf("%s %-58s ", ok ? "ok " : "BAD", what); vprintf(f, a); printf("\n"); va_end(a); if (!ok) bad++; }
static void Jump(uint32_t from, void* to) { At<uint8_t>(from) = 0xE9; At<uint32_t>(from + 1) = (uint32_t)(uintptr_t)to - from - 5; }
static int __cdecl Rand() { return rand() & 0x7FFF; }
static std::vector<std::pair<int, int>> asked; static int loads;
static void __cdecl Request(int id, int flags) { asked.push_back({ id, flags }); At<uint8_t>(g_stock.state + id * 20) = 2; }
static void __cdecl Load(int) { loads++; for (auto& a : asked) At<uint8_t>(g_stock.state + a.first * 20) = 1; }

int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0); srand(7);
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old; if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) return 1;
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1]; vc = g_key == "gtavc"; sa = g_key == "gtasa";
    if (!(sa ? LocateAutosaveSa(img) : LocateAutosave(img, vc)) || !LocateCalm(img) || (!sa && !LocateStock(img))) { printf("not found\n"); return 1; }

    // (1) calm drivers
    enum { N = 12 }; int stride = sa ? 0xA18 : vc ? 0x5DC : 0x5A8; std::vector<uint8_t> cars(stride * N, 0); static uint8_t ids[N]; static uint32_t pool[8]; static int someone;
    pool[0] = (uint32_t)(uintptr_t)cars.data(); pool[1] = (uint32_t)(uintptr_t)ids; pool[2] = N; At<uint32_t>(g_calm.pool) = (uint32_t)(uintptr_t)pool;
    const char* who[N] = { "calm, waits at a light", "shot at: ploughs through at top speed", "avoids cars after a jam", "stuck in a jam", "police", "on duty", "a mission's car", "after the player", "locked by a script", "reversing out of a jam", "parked, nobody in it", "a boat" };
    auto car = [&](int i) { return cars.data() + stride * i; };
    auto speed = [&](int i, float to) { ((float*)(car(i) + SpeedOff()))[0] = to; };
    auto set = [&](int i, int style, int cruise, float sp) { car(i)[g_calm.style] = (uint8_t)style; car(i)[g_calm.cruise] = (uint8_t)cruise; speed(i, sp); };
    for (int i = 0; i < N; i++) { car(i)[g_calm.by] = 1; car(i)[g_calm.style + 1] = 1; car(i)[g_calm.status] = 3 << 3; *(void**)(car(i) + g_calm.driver) = &someone; set(i, 0, 12, i ? 0.2f : 0); }
    car(4)[g_calm.flags] = 1; car(5)[g_calm.flags] = 2; car(6)[g_calm.by] = 2; car(7)[g_calm.style + 1] = 2; car(8)[g_calm.flags] = 8; car(9)[g_calm.style + 2] = 3;
    *(void**)(car(10) + g_calm.driver) = nullptr; *(int*)(car(11) + (sa ? 0x594 : vc ? 0x29C : 0x284)) = sa ? 5 : 1;
    CalmTraffic(0.033f);
    for (int i = 1; i < N; i++) set(i, i == 1 ? 3 : 2, 60, i == 3 ? 0.0f : 0.2f);
    CalmTraffic(0.033f);
    Say(who[1], car(1)[g_calm.style] == 2 && car(1)[g_calm.cruise] == 12, "at once: style %d, speed %d (was 3, 60)", car(1)[g_calm.style], car(1)[g_calm.cruise]);
    int when[N] = {};
    for (int n = 1; n < 300; n++) { CalmTraffic(0.033f); for (int i = 0; i < N; i++) if (!when[i] && !car(i)[g_calm.style]) when[i] = n; }
    for (int i : { 1, 2 }) Say(who[i], when[i] > 80 && when[i] < 100, "follows the rules again after %.1f s", when[i] * 0.033f);
    for (int i : { 3, 4, 5, 6, 7, 8, 9, 10, 11 }) Say(who[i], car(i)[g_calm.style] == 2, "still getting out / left alone (style %d, speed %d)", car(i)[g_calm.style], car(i)[g_calm.cruise]);
    Say("only the jammed one's speed is touched", car(3)[g_calm.cruise] == 12 && car(4)[g_calm.cruise] == 60 && car(6)[g_calm.cruise] == 60, "%d %d %d", car(3)[g_calm.cruise], car(4)[g_calm.cruise], car(6)[g_calm.cruise]);
    speed(3, 0.2f); for (int n = 0; n < 100; n++) CalmTraffic(0.033f);
    Say("the jammed one, once it drives", car(3)[g_calm.style] == 0, "style %d", car(3)[g_calm.style]);
    set(1, 2, 60, 0.2f); for (int n = 0; n < 60; n++) CalmTraffic(0.033f); ids[1]++; CalmTraffic(0.033f); for (int n = 0; n < 60; n++) CalmTraffic(0.033f);
    Say("a new car in an old one's place starts from nothing", car(1)[g_calm.style] == 2, "style %d after 2 s", car(1)[g_calm.style]);
    // his last car, once he's out of it: pushed, blown up, burning, taken away
    {
        static uint32_t poolWas = At<uint32_t>(sa ? 0xB74494 : g_ask[4].pool); (void)poolWas; At<uint32_t>(sa ? 0xB74494 : g_ask[4].pool) = (uint32_t)(uintptr_t)pool;
        int status = sa ? 0x36 : 0x50, life = sa ? 0x4C0 : vc ? 0x204 : 0x200; uint8_t* c = car(2); float* at = (float*)PlaceOf(c); auto health = [&](float h) { *(float*)(c + life) = h; };
        auto leave = [&]() { health(1000); c[status] = 3 << 3; at[0] = 100; WatchCar(c); WatchCar(nullptr); return g_car.known == 1; };
        bool a = leave(); at[0] = 103; WatchCar(nullptr); a = a && g_car.known && g_car.x == 103; Say("his car, pushed 3 m", a, "remembered at %.0f", g_car.x);
        leave(); c[status] = 5 << 3; WatchCar(nullptr); Say("his car, blown up after he got out", !g_car.known, "forgotten"); 
        leave(); health(200); WatchCar(nullptr); Say("his car, on fire", !g_car.known, "forgotten");
        leave(); ids[2]++; c[status] = 5 << 3; WatchCar(nullptr); Say("another car in its place", g_car.known == 1, "where he left it"); g_carIs = nullptr; g_car.known = 0;
    }
    if (!sa)   // a knot: two cars across each other's way, a third behind the first, all polite; a fourth at a red light
    {
        static uint8_t lights[4], me[0x1000]; static uint8_t* red; red = car(3); At<uint8_t>(g_as.focus) = 0; At<uint32_t>(g_as.players) = (uint32_t)(uintptr_t)me; (void)lights;
        struct S { static char __cdecl Light(void* c, int) { return c == red; } static char __cdecl Bridge(void*) { return 0; } };
        Jump(g_calm.light, (void*)&S::Light); Jump(g_calm.bridge, (void*)&S::Bridge);
        for (int i = 0; i < N; i++) { ids[i] = i < 4 ? 40 : 0x80; }
        auto put = [&](int i, float x, float y, float fx, float fy) { uint8_t* c = car(i); set(i, 0, 12, 0); c[g_calm.by] = 1; c[g_calm.flags] = 0; c[g_calm.style + 1] = 1; c[g_calm.style + 2] = 0; c[g_calm.status] = 2 << 3; float* m = (float*)(c + 0x14); m[0] = fx; m[1] = fy; float* p = (float*)PlaceOf(c); p[0] = x; p[1] = y; p[2] = 0; };
        auto knot = [&]() { memset(g_letGo, 0, sizeof g_letGo); memset(g_drivers, 0, sizeof g_drivers); put(0, 0, 0, 0, 1); put(1, 2, 5, -1, 0); put(2, 0, -6, 0, 1); put(3, 20, 0, 0, 1); };
        float* mine = (float*)PlaceOf(me); mine[0] = 500; knot(); int first[4] = {};
        for (int n = 1; n <= 300; n++) { CalmTraffic(0.033f); for (int i = 0; i < 4; i++) if (!first[i] && car(i)[g_calm.style] == 2) first[i] = n; if (first[0] && first[1]) break; }
        float a = std::min(first[0], first[1]) * 0.033f, b = std::max(first[0], first[1]) * 0.033f;
        Say("a knot at a junction: one is let go, then the other", first[0] && first[1] && a > 4.5f && a < 5.5f && b > a + 2.5f, "after %.1f s and %.1f s", a, b);
        Say("the one behind and the one at the red light wait", !first[2] && !first[3], "");
        int l = first[0] < first[1] ? 0 : 1; Say("off its rails, like the games do it", car(l)[g_calm.status] >> 3 == 3, "status %d", car(l)[g_calm.status] >> 3);
        for (int n = 0; n < 200 && !car(l)[g_calm.style + 2]; n++) CalmTraffic(0.033f);
        Say("still stuck: backs up a little", car(l)[g_calm.style + 2] == 2, "manoeuvre %d", car(l)[g_calm.style + 2]);
        knot(); mine[0] = 3; mine[1] = 2; for (int n = 0; n < 400; n++) CalmTraffic(0.033f);
        Say("next to the player nobody is let go", !car(0)[g_calm.style] && !car(1)[g_calm.style], "");
        // springs
        static uint8_t h[0x200]; struct C { static void __fastcall Convert(void*, void*, uint8_t*) {} }; g_convertFn = (uint32_t)(uintptr_t)&C::Convert; g_handling = 2;
        auto low = [&](float f, float up, float down, float load) { return -(down + (up - down) * std::min(1.0f, load / (4 * f))); };   // how far the body is above the wheels
        for (float f : { 0.8f, 1.0f, 1.4f, 2.0f })
        {
            auto F = [&](int o) -> float& { return *(float*)(h + o); }; memset(h, 0, sizeof h); *(int*)h = 1; F(0xB0) = f; F(0xB8) = 0.3f; F(0xBC) = -0.2f;
            float still = low(f, 0.3f, -0.2f, 1), turn = low(f, 0.3f, -0.2f, 2); HeavierCar(nullptr, nullptr, h);
            float still2 = low(F(0xB0), F(0xB8), F(0xBC), 1), turn2 = low(F(0xB0), F(0xB8), F(0xBC), 2), old = low(f * 0.7f, 0.3f, -0.2f, 2);
            float k = F(0xB0) / f; (void)old;    // the brakes push 1.6 times as hard: the nose goes down by 1.6 / k of Rockstar's
            char what[64]; sprintf(what, "springs of %.1f", f); Say(what, turn2 > turn && fabsf(still2 - still) < 0.0105f && 1.6f / k < 1.2f, "a hard turn %+.1f cm, standing %+.1f, x%.1f", (turn2 - turn) * 100, (still2 - still) * 100, k);
        }
        *(int*)h = vc ? 85 : 51; *(float*)(h + 0xBC) = -0.2f; HeavierCar(nullptr, nullptr, h); Say("bikes and boats aren't lifted", *(float*)(h + 0xBC) == -0.2f, "");
        for (int i = 0; i < N; i++) ids[i] = 0x80;
    }
    ids[1] |= 0x80; At<uint32_t>(g_calm.pool) = 0; CalmTraffic(0.033f);      // no pool yet: nothing happens
    if (sa)
    {
        static uint8_t hw[0x1000]; static bool talks; static float seen[3];
        g_saDone = (uint32_t)(uintptr_t)+[](void*, void*, int i) __attribute__((fastcall)) -> int { return i || !talks; }; g_saEvent = (uint32_t)(uintptr_t)+[](void*, void*, int) __attribute__((fastcall)) -> int { return 5; };
        oRescale = +[](uint8_t* h, void*) __attribute__((fastcall)) { memcpy(seen, h + 0x110, 12); seen[2] = *(float*)(h + 0x42C); };
        auto mix = [&]() { *(uint16_t*)(hw + 0x8E) = 2; float* l = (float*)(hw + 0x110); l[0] = 12; l[1] = -10; *(float*)(hw + 0x42C) = 12; Rescale(hw, nullptr); };
        mix(); bool game = seen[0] == 12 && seen[2] == 12; talks = true; mix(); Say("SA: a voice of +12 dB, an engine of -10", game && seen[0] == 0 && seen[1] == -10 && seen[2] == 0, "the engine keeps %.0f (was %.0f)", seen[1], -10.0f - 12);
        int p = 1, most = 1; bool step = true; for (int c = 1; c <= 140; c++) { int n = NextPicture(p, c, 1000); if (n > p + 1) step = false; p = n; most = std::max(most, p); }
        Say("SA: six loading pictures over the bar", p == 6 && most == 6 && step && NextPicture(1, 139, 100) == 1, "ends at %d", p);
        // a fast disk: 140 pieces at once
        static uint8_t active = 1; static int chunks, picture = 1, drawn[8]; static float last; g_show.active = (uint32_t)(uintptr_t)&active; g_show.chunks = (uint32_t)(uintptr_t)&chunks; g_show.picture = (uint32_t)(uintptr_t)&picture; g_show.last = (uint32_t)(uintptr_t)&last;
        g_show.clock = (uint32_t)(uintptr_t)+[]() -> uint32_t { return 5000; }; g_show.draw = (uint32_t)(uintptr_t)+[]() { drawn[picture]++; }; oChunk = +[]() { chunks++; drawn[picture]++; }; g_qlSet = true; At<uint32_t>(g_as.players) = 0;
        static int served; g_saTuneFn = (uint32_t)(uintptr_t)+[](void*, void*, float) __attribute__((fastcall)) { served++; };
        DWORD t = GetTickCount(); for (int c = 0; c < 140; c++) Chunk(); t = GetTickCount() - t; bool all = true; for (int i = 1; i <= 6; i++) if (!drawn[i]) all = false;
        Say("SA: all six also with a very fast disk", all && picture == 6 && t < 2600 && last == 5.0f, "in %.1f s", t / 1000.0f);
        Say("SA: the loading tune is kept going", served >= 140, "%d times", served); g_saTuneFn = 0;
    }
    if (sa) { printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad; }

    // (2) the first cars after a load
    uint32_t random = vc ? CallTo(img, g_stock.pick + 0x10) : CallTo(img, 0x417ED0); Jump(random, (void*)&Rand); Jump(g_stock.request, (void*)&Request); Jump(g_stock.load, (void*)&Load);
    static uint8_t infos[256][0x200]; int kinds = vc ? 9 : 7, taxi = vc ? 210 : 110, police = vc ? 156 : 116, first = 0;
    uint32_t arrays = vc ? img.U32(g_stock.pick + 0x66) : img.U32(g_stock.pick + 0x54), next = vc ? 0 : img.U32(g_stock.pick + 0x4D);
    for (int id = 0; id < 256; id++) { At<uint32_t>(g_stock.infos + id * 4) = (uint32_t)(uintptr_t)infos[id]; At<uint8_t>(g_stock.state + id * 20) = 0; }
    std::map<int, int> kindOf; int id = vc ? 160 : 120;
    for (int k = 0; k < kinds; k++)
    {
        int n = k == 6 ? 1 : 6; if (!first) first = id;
        for (int i = 0; i < n; i++, id++)
        {
            int m = k == 6 ? taxi : id; kindOf[m] = k; At<uint32_t>(arrays + (k * (vc ? 25 : 256) + i) * 4) = m;
            uint32_t where = i == 5 ? 2 : 1;                                 // the last of each kind lives on the second island
            if (vc) infos[m][0x4A] = (uint8_t)where; else *(uint32_t*)(infos[m] + 0x70) = where;
        }
        At<int>(g_stock.count + k * 4) = n; if (next) At<int>(next + k * 4) = 0;
    }
    if (vc) infos[taxi][0x4A] = 1; else *(uint32_t*)(infos[taxi] + 0x70) = 1;
    At<uint8_t>(g_stock.state + taxi * 20) = At<uint8_t>(g_stock.state + police * 20) = 1; At<int>(g_stock.level) = 1;
    int share[2] = {};
    alignas(8) short zone[64] = {}; for (int k = 0; k < 6; k++) zone[1 + k] = (short)(150 * (k + 1)); 
    // III's CZoneInfo: +2 the six kinds' limits out of 1000, then police and gangs; taxis are the rest
    int cop = vc ? 0 : 1 + 6; for (int k = 0; k < 10 && cop; k++) zone[cop + k] = 930;
    auto taxis = [&]() { int n = 0; for (int i = 0; i < 1000 && !vc; i++) { int cls = 0; float at[3] = {}; int m = ((int (__cdecl*)(void*, void*, int*))(uintptr_t)0x417EC0)(zone, at, &cls); if (m == taxi || m == police) n++; } return n; };
    static uint8_t ped[0x1000], wanted[0x400]; *(uint8_t**)(ped + (vc ? 0x5F4 : 0x53C)) = wanted; At<uint8_t>(g_as.focus) = 0; At<uint32_t>(g_as.players) = (uint32_t)(uintptr_t)ped;   // the police ask how wanted he is
    share[0] = taxis();
    g_stockOn = true; int n = StockUp(); std::map<int, int> per; bool ok = loads == 1, one = true;
    for (auto& a : asked) { per[kindOf[a.first]]++; if (a.second != 4) ok = false; int w = vc ? infos[a.first][0x4A] : *(int*)(infos[a.first] + 0x70); if (!(w & 1)) one = false; }
    Say("models loaded before the first car", ok && n == (int)asked.size() && n >= 10 && n <= 14 && (int)per.size() == kinds - 1, "%d models of %d kinds, loaded once", n, (int)per.size());
    Say("only this island's cars", one, "");
    share[1] = taxis();
    if (!vc)
    {
        int only = share[1]; if (!HookFn(0x417EC0, (void*)&Car3, (void**)&oCar3)) { printf("BAD the picker isn't hooked\n"); return 1; }
        auto ours = [&]() { int n = 0; for (int i = 0; i < 1000; i++) { int cls = 0; float at[3] = {}; int m = Car3(zone, at, &cls); if (m == taxi || m == police) n++; } return n; };
        share[1] = ours();
        Say("taxis and police among 1000 cars", share[0] == 1000 && share[1] > 60 && share[1] < 145, "%d before, %d with the models alone, %d now (the zone asks for 100)", share[0], only, share[1]);
        std::vector<uint8_t> was(256); for (int i = 0; i < 256; i++) { was[i] = At<uint8_t>(g_stock.state + i * 20); if (i != taxi && i != police) At<uint8_t>(g_stock.state + i * 20) = 0; }
        Say("nothing else loaded: goes on with what there is", ours() == 1000, ""); for (int i = 0; i < 256; i++) At<uint8_t>(g_stock.state + i * 20) = was[i];
    }
    int again = (int)asked.size(); StockUp(); Say("a second time only what's missing", (int)asked.size() - again <= 12, "%d more", (int)asked.size() - again);
    At<int>(g_stock.level) = 0; Say("no island yet: nothing", StockUp() == 0, ""); At<int>(g_stock.level) = 1;
    At<int>(g_stock.count) = 0; StockUp(); Say("a kind without cars: goes on", true, "");

    // (3) the voices
    BuildTweaks(g_key, 2); uint32_t fn = 0; for (auto& t : g_tweaks) if (t.Name == "Voices louder" && t.Locate(img)) fn = t.Address;
    static uint8_t manager[0x100]; manager[0x56] = 1; manager[0] = manager[2] = 127;
    uint32_t kept = 0; for (uint32_t a = fn; a < fn + 0x120 && !kept; a++) if ((img.B(a) == 0x88 || img.B(a) == 0x8A) && (img.B(a + 1) & 0xC7) == 0x83 && img.Has(img.U32(a + 2), 4)) kept = img.U32(a + 2);
    if (!fn || !kept) { printf("BAD the volume function %X %X\n", fn, kept); return 1; }
    if (vc) for (uint32_t c : { 0x5FC7E0u, 0x5FA390u }) { At<uint8_t>(c) = 0x31; At<uint8_t>(c + 1) = 0xC0; At<uint8_t>(c + 2) = 0xC3; }   // which radio plays: none
    auto call = [&](int volume, int effect, int stream) { ((void (__fastcall*)(void*, void*, int, int, int, int))(uintptr_t)fn)(manager, nullptr, volume, 63, effect, stream); return (int)At<uint8_t>(kept + stream); };
    int before = call(80, 1, 1); if (!HookFn(fn, (void*)&StreamVolume, (void**)&oStreamVolume)) { printf("BAD not hooked\n"); return 1; }
    Say("a mission's voice", before == 80 && call(80, 1, 1) == 127 && call(40, 1, 1) == 64 && call(0, 1, 1) == 0, "%d, was %d; far away 40 -> %d, silence stays %d", call(80, 1, 1), before, call(40, 1, 1), call(0, 1, 1));
    {
        static void* streams[3] = { nullptr, streams, nullptr }; static int state; g_voiceStreams = (uint32_t)(uintptr_t)streams; g_streamStatus = [](void*) __stdcall { return state; };
        state = 2; int alone = call(100, 0, 0); state = 4; int during = call(25, 0, 0), off = call(0, 0, 0); state = 2; int after = call(40, 0, 0); Sleep(2100); int later = call(25, 0, 0);
        Say("the radio while somebody talks", alone == 100 && during == 100 && off == 0 && after == 100 && later == 25, "%d, then %d, then %d; off stays %d; much later the game decides (%d)", alone, during, after, off, later); g_radioLevel = 100;
    }
    Say("the radio and the cutscenes as they were", call(80, 0, 0) == 80 && call(80, 1, 0) == 80 && call(25, 0, 0) == 25, "%d %d", call(80, 0, 0), call(80, 1, 0));
    printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
}
