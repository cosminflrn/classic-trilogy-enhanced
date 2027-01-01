// Test: we only listen to the scripts' questions about places (III, VC; up to v0.32.1 cars were stopped in markers): everything goes as in the game itself. A made-up car with a passenger drives into a marker
// with the accelerator held, and the script asks what III's Luigi's Girls asks every frame: "passenger stopped here" (with the marker) or not,
// "player stopped here" (without one). Built and run like loader.cpp: markers.exe gta3|gtavc <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
static uint32_t& At(uint32_t a) { return *(uint32_t*)(uintptr_t)a; }
static uint8_t peds[2][0x1000], cars[2][0x1000], flags[4], focus; static uint32_t pedPool[8], carPool[8];
static bool vc; static uint32_t space, yes;
static uint8_t script[0x100];
static uint32_t fns[6];
struct Q { int which, cmd, who; bool marker; float a[6]; };   // which of the six, the command, the handle's kind, the marker, the area
static bool Say(const Q& q, bool high)
{
    uint8_t* w = (uint8_t*)(uintptr_t)(space + 0x100); uint32_t v[8]; int n = 0;
    v[n++] = 0;                                                     // player 0 / the first passenger / the first car
    for (int i = 0; i < 6; i++) if (high || (i != 2 && i != 5)) memcpy(&v[n++], &q.a[i], 4);
    v[n++] = q.marker;
    for (int i = 0; i < n; i++) { *w++ = 1; memcpy(w, &v[i], 4); w += 4; }
    memset(script, 0, sizeof script); At((uint32_t)(uintptr_t)script + 0x10) = 0x100;
    ((AskFn)(uintptr_t)fns[q.which])(script, nullptr, q.cmd, (uint32_t*)(script + 0x10));
    if (At((uint32_t)(uintptr_t)script + 0x10) != 0x100 + n * 5u) printf("SCRIPT LOST ITS PLACE ");
    return script[yes] != 0;
}
static int bad; static std::vector<std::string> before; static size_t which;
static void Drive(const char* what, std::vector<Q> qs, bool high, bool aboard, float speed, const char* want, float push = 0.004f)
{
    memset(peds, 0, sizeof peds); memset(cars, 0, sizeof cars);
    uint8_t *car = cars[0], *me = peds[1], *one = peds[0]; int in = g_as.inVeh, way = vc ? 0x100 : 0x108;
    auto sit = [&](uint8_t* p, uint8_t* c) { p[in] = 1; *(uint8_t**)(p + in - 4) = c; };
    sit(me, car); sit(one, aboard ? car : cars[1]);
    float* at = (float*)(car + 0x34); at[0] = 5; at[1] = -30; at[2] = 1; float* v = (float*)(car + SpeedOff()); v[1] = speed;
    float* other = (float*)(cars[1] + 0x34); other[0] = 5; other[1] = 0; other[2] = 1; *(float*)(cars[1] + way) = aboard ? 0 : 1;
    int frame = 0, first = -1; float where = 0, slow = 9;
    for (; frame < 400 && at[1] < 60; frame++)
    {
        bool all = true; for (const Q& q : qs) if (!Say(q, high)) all = false;
        if (all) { first = frame; where = at[1]; break; }
        float step = 1.6667f; v[1] = std::min(v[1] + push * step, speed);        // the accelerator
        at[1] += v[1] * step; *(float*)(car + way) = v[1] * step; slow = std::min(slow, v[1]); GetTickCount(); Sleep(1);
    }
    char got[64]; if (first < 0) sprintf(got, "drove through%s", slow < speed * 0.9f ? ", slowed" : ""); else sprintf(got, "stopped");
    printf("  %-58s %s", what, got); if (first >= 0) printf(" %.1f m into it", where + 5);
    char where5[80]; sprintf(where5, "%s %.2f %.4f", got, where, slow);
    if (!want) before.push_back(where5); else { bool ok = which < before.size() && before[which] == where5; which++; printf("%s", ok ? "   the same" : "   WRONG"); if (!ok) bad++; }
    printf("\n");
}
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
    g_key = v[1]; vc = g_key == "gtavc";
    if (!LocateMarkers(img)) { printf("not found\n"); return 1; }
    printf("%s:", v[1]); for (int i = 0; i < 6; i++) { fns[i] = g_ask[i].fn; printf(" 0x%X", fns[i]); } printf(" get 0x%X 0x%X\n", g_ask[2].get, g_ask[4].get);
    space = vc ? 0x821280 : 0x74B248; yes = vc ? 0x79 : 0x78;
    uint32_t set = CallTo(img, vc ? 0x46338D : 0x4526A0); for (uint32_t a = set; a < set + 0x40; a++) if (img.B(a) == 0x88 && img.B(a + 1) == 0x41) { yes = img.B(a + 2); break; }
    *(uint8_t*)(uintptr_t)(vc ? 0x45F080 : 0x454320) = 0xC3;        // the marker isn't drawn here
    At(vc ? 0x975424 : 0x8E2CB4) = 0x3FD55555;                      // 1.667: a frame at 30 a second
    pedPool[0] = (uint32_t)(uintptr_t)peds[0]; pedPool[1] = (uint32_t)(uintptr_t)flags; carPool[0] = (uint32_t)(uintptr_t)cars[0]; carPool[1] = (uint32_t)(uintptr_t)flags;
    At(g_ask[2].pool) = (uint32_t)(uintptr_t)pedPool; At(g_ask[4].pool) = (uint32_t)(uintptr_t)carPool;
    g_as.players = vc ? 0x94AD28 : 0x9412F0; g_as.stride = vc ? 0x170 : 0x13C; g_as.focus = (uint32_t)(uintptr_t)&focus; g_as.inVeh = vc ? 0x3AC : 0x314;
    At(g_as.players) = (uint32_t)(uintptr_t)peds[1];
    if (PlayerPed() != peds[1]) { printf("no player\n"); return 1; }
    const float C[6] = { 0, -5, 0, 10, 5, 4 }, M[6] = { 5, 0, 1, 5, 5, 4 };
    auto q = [&](int which, int cmd, bool marker, const float* a) { Q r = { which, cmd, 0, marker, {} }; memcpy(r.a, a, 24); return r; };
    float fast = 0.6f;   // 30 m/s
    for (int pass = 0; pass < 2; pass++)
    {
        bool on = pass == 1; printf(on ? " with the change\n" : " as the game was\n");
        const char* stop = on ? "stopped" : nullptr;
        Drive("Luigi's Girls: Misty (marker), player (none)", { q(3, 0x1A8, true, C), q(1, 0x19E, false, C) }, true, true, fast, stop);
        Drive("8-Ball: player (marker), 8-Ball in the car (none)", { q(1, 0x1A0, true, C), q(3, 0x1AA, false, C) }, true, true, fast, stop);
        Drive("the other way round", { q(3, 0x1AA, false, C), q(1, 0x1A0, true, C) }, true, true, fast, stop);
        Drive("a passenger, round marker (103)", { q(2, 0x103, true, M) }, true, true, fast, stop);
        Drive("a passenger, no heights (EF)", { q(2, 0xEF, true, M) }, false, true, fast, stop);
        Drive("a car to deliver (1AC)", { q(5, 0x1AC, true, C) }, true, true, fast, stop);
        Drive("a car to deliver, round (1B0)", { q(4, 0x1B0, true, M) }, true, true, fast, stop);
        Drive("the player, round (FA)", { q(0, 0xFA, true, M) }, true, true, fast, stop);
        Drive("the player, no heights (199)", { q(1, 0x199, true, C) }, false, true, fast, stop);
        Drive("the same, a rocket of a car (30 m/s2)", { q(1, 0x199, true, C) }, false, true, fast, stop, 0.012f);
        Drive("the same at walking speed", { q(1, 0x199, true, C) }, false, true, 0.05f, stop);
        Drive("no marker shown: not touched", { q(3, 0x1A8, false, C) }, true, true, fast, stop);
        Drive("Vice City's hotel: in a car, its marker on the radar (FA)", { q(0, 0xFA, false, M) }, true, true, fast, stop);
        Drive("the player, no marker (F8): not touched", { q(0, 0xF8, false, M) }, true, true, fast, stop);
        Drive("somebody in another car: not touched", { q(3, 0x1A8, true, C), q(1, 0x1A0, false, C) }, true, false, fast, stop);
        Drive("only driving through, the script doesn't ask to stop (1A7)", { q(3, 0x1A7, true, C), q(1, 0x19E, false, C) }, true, true, fast, stop);
        if (!on) for (int i = 0; i < 2; i++) if (!HookFn(g_ask[i].fn, (void*)AskedFns[i], (void**)&g_ask[i].was)) { printf("not hooked\n"); return 1; }
    }
    if (g_asked.at == 0 || fabsf(g_asked.x - 5) > 0.1f || fabsf(g_asked.y) > 0.1f) { bad++; printf("  the middle of the marker: %.1f %.1f   WRONG\n", g_asked.x, g_asked.y); }
    printf("%s\n", bad ? "FAILED" : "all right"); return bad;
}
