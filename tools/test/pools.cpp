// Test: "Light on the ground doesn't flash" on the games' own code (StoreStaticShadow and UpdateStaticShadows run as they are; only the function
// that cuts the pool out of the ground is replaced). A stand-in lamp becomes a real object (another address) in the middle: how many pools are
// drawn in each frame? Built and run like loader.cpp: pools.exe gta3|gtavc|gtasa <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
static uint32_t slots; static uint8_t bunch[64][0x100]; static int cut;
static uint32_t& At(uint32_t a) { return *(uint32_t*)(uintptr_t)a; }
static void Cut(int slot) { memset(bunch[cut % 64], 0, 0x100); At(slots + slot * 0x40 + 4) = (uint32_t)(uintptr_t)bunch[cut++ % 64]; }
static void __cdecl CutC(int slot) { Cut((int16_t)slot); }
static int Drawn() { int n = 0; for (int i = 0; i < 48; i++) if (At(slots + i * 0x40 + 4)) n++; return n; }
typedef uint32_t(__cdecl* StoreFn)(uint32_t, uint32_t, uint32_t, float*, float, float, float, float, int, int, int, int, float, float, float, int, float);
static uint32_t store, update;
static void Lamp1(uint32_t id, float x) { float pos[3] = { x, 5, 0 }; ((StoreFn)(uintptr_t)store)(id, 2, 1, pos, 8, 0, 0, -8, 128, 200, 100, 50, 15, 1, 40, 0, 0); }
static int bad;
static void Run(const char* what, const char* script, const char* want)   // each letter a frame: s = stand-in, o = object, - = neither (not on screen)
{
    printf("  %-44s", what);
    std::string got;
    for (const char* c = script; *c; c++) { ((void(__cdecl*)())(uintptr_t)update)(); if (*c == 's') Lamp1(0x5000, 5); if (*c == 'o') Lamp1(0x9000, 5); got += (char)('0' + Drawn()); }
    for (int i = 0; i < 6; i++) ((void(__cdecl*)())(uintptr_t)update)();
    printf("%s -> %s%s\n", script, got.c_str(), !want ? "" : got == want ? "  right" : "  WRONG"); if (want && got != want) bad++;
}
static void Jump(uint32_t at, void* to) { std::vector<uint8_t> w{ 0xE9 }; AddRel(w, at, (uint32_t)(uintptr_t)to); memcpy((void*)(uintptr_t)at, w.data(), 5); }
int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old;
    if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) { printf("no room\n"); return 1; }
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1];
    if (!LocatePools(img)) { printf("not found\n"); return 1; }
    store = CallTo(img, g_poolCalls[0]); update = g_poolFrameFn;
    printf("%s: %zu calls of 0x%X, cleared by 0x%X\n", v[1], g_poolCalls.size(), store, update);
    bool iii = g_key == "gta3", vc = g_key == "gtavc";
    slots = iii ? 0x773BE8 : vc ? 0x8615A0 : 0xC4A030;
    Jump(iii ? 0x514910 : vc ? 0x56C350 : 0x70B730, (void*)&CutC);
    if (!iii && !vc) { static const uint8_t own[5] = { 0xA1, 0x40, 0xF0, 0xB6, 0x00 }; memcpy((void*)0x70BA00, own, 5); }   // as in the US .exe without the packer's detour
    printf(" as the game was\n");
    Run("driving up: the lamp becomes an object", "ssssoooo", nullptr); Run("driving away", "oooossss", nullptr); Run("hidden for one frame", "ooo-ooo", nullptr);
    if (!ApplyPools()) { printf("not applied\n"); return 1; }
    for (uint32_t a : g_poolCalls) { uint32_t t = a + 5 + At(a + 1); if (t != (uint32_t)(uintptr_t)&Pool) { printf("call 0x%X not changed\n", a); bad++; } }
    store = g_poolCalls[0] + 5 + At(g_poolCalls[0] + 1);
    printf(" with the change\n");
    Run("driving up: the lamp becomes an object", "ssssoooo", "01111111"); Run("driving away", "oooossss", "01111111"); Run("hidden for one frame", "ooo-ooo", "0111111");
    Run("back after a while", "oo----oo", nullptr);
    for (int i = 0; i < 9000; i++) { if (i % 3 == 0) ((void(__cdecl*)())(uintptr_t)update)(); PoolShown(0x100000 + i * 16); }
    printf("  9000 lamps in 3000 frames: %zu remembered\n%s\n", g_pools.size(), bad ? "FAILED" : "all right");
    return bad;
}
