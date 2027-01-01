// Test: "Car handling: brakes, steering, damage" (drive.inl) on the games' own wheel, control and damage code, all three. A made-up car of 1500 kg brakes from
// 100 km/h, straight and with its wheels turned, as the game was and with the change; also the keys of the map (W, A, S, D).
// Built and run like loader.cpp: drive.exe gta3|gtavc|gtasa <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
template <class T> static T& At(uint32_t a) { return *(T*)(uintptr_t)a; }
static uint8_t ped[0x1000], car[0x1000], handling[0x200], other[0x1000], matrix[0x80]; static int bad;
static bool sa, vc;
static float* Speed() { return (float*)(car + SpeedOff()); }
static float Len(const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1]); }
static void Say(const char* what, bool ok, const char* f, ...) { va_list a; va_start(a, f); printf("%s %-46s ", ok ? "ok " : "BAD", what); vprintf(f, a); printf("\n"); va_end(a); if (!ok) bad++; }
struct Run1 { float metres, sideways; bool locked; };
static Run1 Brake(float brake, bool turned, uint8_t* who = car)
{
    int mass = sa ? 0x8C : vc ? 0xB8 : 0xC0;
    *(float*)(who + mass) = 1500; *(float*)(who + mass + 4) = 1e12f;           // it doesn't spin here
    *(uint8_t**)(who + (sa ? 0x384 : vc ? 0x120 : 0x128)) = handling; *(float*)(handling + 0xA4) = 0.8f; *(float*)(handling + 4) = 1500;
    float* v = (float*)(who + SpeedOff()); for (int i = 0; i < 6; i++) v[i] = 0; v[1] = 0.55f;
    float a = turned ? 0.4f : 0, fwd[3] = { -sinf(a), cosf(a), 0 }, right[3] = { cosf(a), sinf(a), 0 }, ahead[3] = { 0, 1, 0 }, side[3] = { 1, 0, 0 };
    int state[4] = {}; float turns[4] = {}; Run1 r = {}; float step = At<float>(g_dr.step);
    for (int n = 0; n < 2000 && v[1] > 0.02f; n++)
    {
        float s[3] = { v[0], v[1], 0 };
        for (int w = 0; w < 4; w++)
        {
            float at[3] = { 0, 0, 0 };
            ((WheelFn)(uintptr_t)g_dr.wheel)(who, nullptr, w < 2 ? fwd : ahead, w < 2 ? right : side, s, at, 4, 0, brake * step, 0.0009f, w, &turns[w], &state[w], 0);
            if (state[w] == 3) r.locked = true;
        }
        v[5] = 0; r.metres += v[1] * step;
        if (n == 30) r.sideways = -v[0] * 50;                                   // m/s to the left after a second
    }
    return r;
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
    g_key = v[1]; vc = g_key == "gtavc"; sa = g_key == "gtasa"; g_handling = 2;
    if (!(sa ? LocateAutosaveSa(img) : LocateAutosave(img, vc)) || !LocateDrive(img)) { printf("not found\n"); return 1; }
    At<float>(g_dr.step) = 1.6667f; At<uint8_t>(g_as.focus) = 0; At<uint32_t>(g_as.players) = (uint32_t)(uintptr_t)ped;
    if (sa) { ped[0x46D] = 1; *(uint8_t**)(ped + 0x58C) = car; *(uint8_t**)(car + 0x14) = *(uint8_t**)(other + 0x14) = matrix; } else { ped[g_as.inVeh] = 1; *(uint8_t**)(ped + g_as.inVeh - 4) = car; }
    float* m = (float*)(sa ? matrix : car + 4); m[0] = 1; m[5] = 1; m[10] = 1;
    Run1 was[2], hand, now[2], hand2, them, them2;
    Brake(20000, false);                                                       // somebody pulls the handbrake: III and VC remember that for good
    for (int t = 0; t < 2; t++) was[t] = Brake(0.0008f, t); hand = Brake(20000, false); them = Brake(0.0008f, true, other);
    if (!ApplyDrive()) { printf("not hooked\n"); return 1; }
    for (int t = 0; t < 2; t++) now[t] = Brake(0.0008f, t); hand2 = Brake(20000, false); them2 = Brake(0.0008f, true, other);
    Say("stops sooner from 100 km/h", now[0].metres < was[0].metres * 0.85f && now[0].metres > was[0].metres * 0.45f, "%.0f m, was %.0f m", now[0].metres, was[0].metres);
    Say("steers while braking", now[1].sideways > was[1].sideways * 1.2f && !now[1].locked, "%.1f m/s sideways after a second, was %.1f; wheels locked: %d, was %d", now[1].sideways, was[1].sideways, now[1].locked, was[1].locked);
    Say("the handbrake still locks", hand2.locked && fabsf(hand2.metres - hand.metres) < hand.metres * 0.3f, "%.0f m, was %.0f m", hand2.metres, hand.metres);
    Say("other drivers' cars as they were", fabsf(them.metres - them2.metres) < 0.01f || !sa, "%.1f m, was %.1f m", them2.metres, them.metres);

    // the nose: how much one braked wheel, half a metre in front of and 0.7 m under the middle, turns the car forward; the push itself stays
    {
        static uint8_t body[0x1000]; if (sa) { *(uint8_t**)(body + 0x14) = matrix; *(uint8_t**)(ped + 0x58C) = body; } else { memcpy(body + 4, car + 4, 0x40); *(uint8_t**)(ped + g_as.inVeh - 4) = body; }
        int mass = sa ? 0x8C : vc ? 0xB8 : 0xC0; *(float*)(body + mass) = 1500; *(float*)(body + mass + 4) = 5000; *(uint8_t**)(body + (sa ? 0x384 : vc ? 0x120 : 0x128)) = handling; *(float*)(handling + (sa ? 0x1C : 0x24)) = -0.1f;
        for (uint32_t k : { 0x94u, 0x98u, 0x9Cu }) if (sa) *(float*)(body + k) = 0;
        auto one = [&](bool mine) { float* w = (float*)(body + SpeedOff()); for (int i = 0; i < 6; i++) w[i] = 0; w[1] = 0.55f; float fwd[3] = { 0, 1, 0 }, right[3] = { 1, 0, 0 }, sp[3] = { 0, 0.55f, 0 }, at[3] = { 0, 0, -0.7f }, turns = 0; int st = 0;
            if (mine) Wheel(body, nullptr, fwd, right, sp, at, 4, 0, 0.0008f * 1.6667f, 0.0009f, 0, &turns, &st, 0); else oWheel(body, nullptr, fwd, right, sp, at, 4, 0, 0.0008f * 1.6667f, 0.0009f, 0, &turns, &st, 0);
            return std::make_pair(0.55f - w[1], fabsf(w[3])); };
        auto game = one(false), ours = one(true); float a = game.second / game.first, b = ours.second / ours.first;
        Say("braking turns the nose down less", b < a * 0.45f && b > 0 && ours.first > game.first, "%.0f%% of the game's own turn for the same stop", 100 * b / a);
        if (sa) *(uint8_t**)(ped + 0x58C) = car; else *(uint8_t**)(ped + g_as.inVeh - 4) = car;
    }

    // steering and rolling: with the game's own control function replaced by its steering line
    static float key; static void (__fastcall *line)(uint8_t*, void*, int) = [](uint8_t* c, void*, int) __attribute__((fastcall)) { float& in = *(float*)(c + g_dr.turnIn); in += (key - in) * 0.2f * 1.6667f; *(float*)(c + g_dr.angle) = 0.6f * in * fabsf(in); };
    oControl = line;
    key = 1; int half = 0; while (*(float*)(car + g_dr.turnIn) < 0.5f && half < 50) { Control(car, nullptr, 0); half++; }
    float in = *(float*)(car + g_dr.turnIn), an = *(float*)(car + g_dr.angle);
    Say("turning in is gradual, the angle fits", half >= 4 && half <= 6 && fabsf(an - 0.6f * in * in) < 0.01f, "half way after %d steps (was 2)", half);
    key = 0; int back = 0; while (*(float*)(car + g_dr.turnIn) > 0.1f && back < 50) { Control(car, nullptr, 0); back++; }
    Say("letting go is quick", back <= 5, "%d steps", back);
    m[0] = 1; m[5] = 1; m[10] = -1; for (int i = 0; i < 6; i++) Speed()[i] = 0; At<int>((uint32_t)(uintptr_t)Info() + g_dr.roof) = 5;
    key = 1; for (int i = 0; i < 20; i++) Control(car, nullptr, 0);
    Say("on its roof, left rolls it", Speed()[4] < -0.03f && Speed()[4] > -0.06f && Speed()[2] < 0.05f && At<int>((uint32_t)(uintptr_t)Info() + g_dr.roof) == 0, "%.0f degrees a second", Speed()[4] * 50 * 57.3f);
    m[10] = 1; for (int i = 0; i < 6; i++) Speed()[i] = 0; for (int i = 0; i < 20; i++) Control(car, nullptr, 0);
    Say("on its wheels it doesn't", Speed()[4] == 0 && Speed()[2] == 0, "");

    // damage: what the game's function gets
    static float got; float& own = *(float*)(car + g_dr.hit);
    oDamage = [](uint8_t* c, void*, float h, int) __attribute__((fastcall)) { got = h ? h : *(float*)(c + g_dr.hit); };
    oDamageSa = [](uint8_t* c, void*, float h, int, void*, void*, void*, int) __attribute__((fastcall)) { got = h ? h : *(float*)(c + g_dr.hit); };
    auto hit = [&](uint8_t* c, float h) { *(float*)(c + g_dr.hit) = 200; if (sa) DamageSa(c, nullptr, h, 0, 0, 0, 0, 0); else Damage(c, nullptr, h, 0); return got; };
    float a = hit(car, 0), kept = own, b = hit(car, 100), c = hit(other, 0);
    Say("crashes count half, only his car", a == 100 && kept == 200 && b == 50 && c == 200, "%.0f, %.0f, somebody else's %.0f", a, b, c);

    // the map: W, A, S, D
    static uint8_t menu[0x2000]; g_menuKnown = true; g_menu.menu = (uint32_t)(uintptr_t)menu; g_menu.activeOff = 0x10; g_menu.pageOff = 0x20; g_menu.bytePage = false; g_menu.mapPage = 6;
    auto press = [&](UINT msg, int k, LPARAM l) { WPARAM w = k; MapKey(msg, w, l); return std::make_pair((int)w, (uint32_t)l); };
    auto off = press(WM_KEYDOWN, 'W', 0x00110001); menu[0x10] = 1; *(int*)(menu + 0x20) = 6;
    auto down = press(WM_KEYDOWN, 'W', 0x00110001); menu[0x10] = 0; auto up = press(WM_KEYUP, 'W', 0xC0110001); auto later = press(WM_KEYDOWN, 'W', 0x00110001);
    Say("W is the up arrow on the map only", off.first == 'W' && down.first == VK_UP && down.second == 0x01480001 && up.first == VK_UP && up.second == 0xC1480001 && later.first == 'W', "%X %08X", down.first, down.second);
    printf(bad ? "%d WRONG\n" : "all right\n", bad);
    return bad != 0;
}
