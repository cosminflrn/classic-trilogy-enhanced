// Test: "Cars and people from farther away" on the games' own code (III, VC). Same build and way of running as loader.cpp. Applies "People and cars
// stay" first, as in the game, then the change, and runs the game's own lines that work out how far cars are drawn and kept.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
static float F(uint32_t a) { return *(float*)(uintptr_t)a; }
static uint32_t entry;
static void Run(uint32_t from, uint32_t to) { uint8_t was = *(uint8_t*)(uintptr_t)to; *(uint8_t*)(uintptr_t)to = 0xC3; entry = from; __asm__ volatile("fninit\n fld1\n fld1\n pushal\n call *%0\n popal\n fninit\n" : : "m"(entry) : "memory", "cc"); *(uint8_t*)(uintptr_t)to = was; }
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
    g_key = v[1]; g_cityLife = 2; bool vc = g_key == "gtavc";
    if (!LocateFill(img) || !(vc ? LocateStayVc(img) && ApplyStayVc() : LocateStayIii(img) && ApplyStayIii()) || !ApplyFill()) { printf("setup failed\n"); return 1; }
    uint32_t draw0 = vc ? 0x58189B : 0x528CAB, draw1 = vc ? 0x581907 : 0x528D17, small = vc ? 0x974B00 : 0x885B28, big = vc ? 0x975200 : 0x8E2A84, bigEnd = vc ? 0x975210 : 0x8E2A8C;
    auto show = [&](const char* w) { Run(draw0, draw1); printf("  %-7s full detail to %.0f m, big ones %.0f m, big ones drawn to %.0f m\n", w, sqrt(F(small)), sqrt(F(big)), sqrt(F(bigEnd))); };
    if (!LocateFar(img)) { printf("%s: not found\n", v[1]); return 1; }
    printf("%s: %d places read the multiplier, %d own distances\n", v[1], (int)g_farMult.size(), (int)g_farOwn.size());
    *(float*)(uintptr_t)g_farSrc = 1.0f; show("before");
    if (!ApplyFar()) { printf("not applied\n"); return 1; }
    show("after");
    uint32_t drop = vc ? 0x4261A8 : 0x418580;
    printf("  out of view kept to %.0f m; the jump is back: %02X %02X; in view: the game's number x %.1f\n", F(*(uint32_t*)(uintptr_t)(drop + 2)), *(uint8_t*)(uintptr_t)g_farJump, *(uint8_t*)(uintptr_t)(g_farJump + 1), F(*(uint32_t*)(uintptr_t)(drop - (vc ? 6 : 7))));
    *(int*)(uintptr_t)g_numCars = 100; FarKeep(); int n = **(int**)(uintptr_t)(g_carCapAt - 4); printf("  100 random cars are seen as %d of %d\n", n, *(uint8_t*)(uintptr_t)g_carCapAt);
    *(float*)(uintptr_t)g_farSrc = 0.5f; FarKeep(); show("x 0.5");
    *(float*)(uintptr_t)g_farSrc = 1.0f; FarKeep();
    // the road check through our door: near ones still go to the game's own (here a stand-in that says no)
    oReach = [](void*, void*, float, float, float, int, float, float, float) __attribute__((fastcall)) -> bool { return false; };
    typedef bool(__fastcall* R)(void*, void*, float, float, float, int, float, float, float);
    R r = (R)(uintptr_t)(g_farReach + 5 + *(int32_t*)(uintptr_t)(g_farReach + 1));
    printf("  road check: 240 m away %s, 60 m away %s\n", r(0, 0, 240, 0, 0, 0, 0, 0, 0) ? "let through" : "REFUSED", r(0, 0, 60, 0, 0, 0, 0, 0, 0) ? "LET THROUGH" : "asked the game");
    if (!LocateLamps(img)) printf("  LAMPS NOT FOUND\n"); else printf("  lamps: 0x%X, one light 0x%X, world 0x%X\n", g_lightsFn, g_lampFn, g_lampWorld);
    // the paint while driving past lamps 25 m apart at 30 m/s, 30 frames a second: how much it changes in one frame, before and after
    float was = 0, raw = 0, soft = 0, mean = 0; bool lit; uint8_t car[4]; Soft one = {};
    for (int i = 0; i < 300; i++)
    {
        float on = fmodf(i * 1.0f, 25.0f) < 12.0f ? 1.0f : 0.0f, before = fminf(one.rgb[1], 1.0f);   // what the screen can show
        memset(&g_lamps, 0, sizeof g_lamps); g_lamps.rgb[1] = on * 4; g_lamps.dir[2] = on * 4;   // four lamps at once
        SoftLights(one, car, 1.0f, i ? 1 / 30.0f : 9.0f, lit);
        if (i) { raw = fmaxf(raw, fabsf(on - was)); soft = fmaxf(soft, fabsf(fminf(one.rgb[1], 1.0f) - before)); }
        was = on; mean += one.rgb[1] / 300;
    }
    printf("  car paint, biggest change in one frame: %.0f%% -> %.0f%%, average light %.0f%% (was 48%%)\n", raw * 100, soft * 100, mean * 100);
    // the games' own lines that ask for a car's, a person's and an object's light, run as they are: is the right one lit softly?
    uint32_t calls = (uint32_t)g_lightsCalls.size(); static uint8_t thing[0x200]; static uint32_t back; int right = 0;
    if (!ApplyLamps()) printf("  LAMPS NOT APPLIED\n");
    *(uint32_t*)(uintptr_t)g_lampWorld = 0;
    for (uint32_t a : g_lightsCalls) for (int kind = 2; kind <= 4; kind++)
    {
        uint8_t* own = thing + 0x10 * kind; memset(thing, 0, sizeof thing); own[0x50] = (uint8_t)kind; *(float*)(own + 0x34) = 7; g_softs.clear();
        uint32_t from = a - (vc ? 17 : 18), after = a + 5; uint8_t keep[6]; memcpy(keep, (void*)(uintptr_t)after, 6);
        static uint32_t stack; extern uint32_t lampsBack __asm__("lampsBack"); back = (uint32_t)(uintptr_t)&lampsBack;
        uint8_t jump[6] = { 0xFF, 0x25 }; uint32_t at = (uint32_t)(uintptr_t)&back; memcpy(jump + 2, &at, 4); memcpy((void*)(uintptr_t)after, jump, 6);
        __asm__ volatile("pushal\n movl %%esp, %2\n subl $64, %%esp\n movl %1, %%ebp\n movl %1, %%ebx\n jmp *%0\n lampsBack:\n fstp %%st(0)\n movl %2, %%esp\n popal\n"
            : : "a"(from), "c"(own), "m"(stack) : "memory", "cc");
        memcpy((void*)(uintptr_t)after, keep, 6);
        if (kind == 4 ? g_softs.empty() : g_softs.size() == 1 && g_softs.count(own)) right++;
    }
    printf("  %u places ask for light; cars and people soft, objects as before: %d of %u right\n", calls, right, calls * 3);
    // for tools/test/gates.py: the changed code and the values it reads
    if (FILE* o = fopen("far_image.bin", "wb")) { fwrite((void*)(uintptr_t)(img.Base + 0x1000), 1, img.Data.size() - 0x1000, o); fclose(o); }
    if (FILE* o = fopen("far_values.txt", "w"))
    {
        for (auto& m : g_farMult) fprintf(o, "%u %.4f\n", (uint32_t)(uintptr_t)m.second, *m.second);
        for (auto& m : g_farOwn) fprintf(o, "%u %.4f\n", (uint32_t)(uintptr_t)m.second, *m.second);
        fclose(o);
    }
}
