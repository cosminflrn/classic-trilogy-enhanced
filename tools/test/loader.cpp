// Test: "Buildings and textures load in time" on the games' own code. Maps the .exe at its own address, applies the change, and runs the
// games' loading step with a made-up disk behind it (the two functions that read and unpack are replaced). Built like locate.cpp, plus
// -Wl,--image-base,0x400000 -Wl,-Ttext,0x2000000 -Wl,--disable-dynamicbase (leaves the game's own addresses free); under Wine: loader.exe gta3|gtavc|gtasa <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
static double Ms() { LARGE_INTEGER n, f; QueryPerformanceCounter(&n); QueryPerformanceFrequency(&f); return n.QuadPart * 1000.0 / f.QuadPart; }
static int waiting, done, steps; static double disk, unpack, ready[2]; static bool stuck, broken;
static uint32_t* State(int c) { return (uint32_t*)(uintptr_t)(g_load.states + c * g_load.stride); }
static int32_t* Ids(int c) { return (int32_t*)((uint8_t*)State(c) - g_load.idsBefore); }
static bool __cdecl Process(int c)
{
    steps++;
    if (*State(c) != 1 || Ms() < ready[c]) return false;
    if (broken) { *State(c) = 3; *(int*)(uintptr_t)g_load.error = c; return false; }
    for (int i = 0; i < 4; i++) if (Ids(c)[i] != -1) { double t = Ms() + unpack; while (Ms() < t) {} Ids(c)[i] = -1; done++; --*(int*)(uintptr_t)g_load.queue; }
    *State(c) = 0; return true;
}
static void __cdecl Request(int c)
{
    steps++;
    if (!waiting || stuck) return;
    for (int i = 0; i < 4 && waiting; i++) Ids(c)[i] = waiting--;
    *State(c) = 1; ready[c] = Ms() + disk;
}
static void Jump(uint32_t at, void* to) { std::vector<uint8_t> w{ 0xE9 }; AddRel(w, at, (uint32_t)(uintptr_t)to); memcpy((void*)(uintptr_t)at, w.data(), 5); }
static uint32_t entry;
static uint32_t Frame()   // the registers the game counts on must come back; for VC also the result of its last compare
{
    uint32_t bad = 0, zero = 0, e = entry;
    __asm__ volatile("movl $0x1111, %%ebx\n movl $0x2222, %%esi\n movl $0x3333, %%edi\n call *%2\n setz %b1\n cmpl $0x2222, %%esi\n setne %b0\n cmpl $0x3333, %%edi\n setne %%cl\n orb %%cl, %b0\n"
        : "+a"(bad), "+d"(zero), "+c"(e) : : "ebx", "esi", "edi", "memory", "cc");
    if (bad) printf("   REGISTERS LOST\n");
    return zero;
}
static void Run(const char* what, int files, double d, double u, int most)
{
    waiting = files; done = steps = 0; disk = d; unpack = u; *(int*)(uintptr_t)g_load.queue = files; *(int*)(uintptr_t)g_load.error = -1;
    for (int c = 0; c < 2; c++) { *State(c) = 0; for (uint32_t i = 0; i < g_load.ids; i++) Ids(c)[i] = -1; }
    int n = 0; double worst = 0, sum = 0;
    while (n < most && (done < files || !files)) { double t = Ms(); Frame(); t = Ms() - t; sum += t; if (t > worst) worst = t; n++; Sleep(20); }
    printf("  %-34s %3d of %3d files in %3d frames, %5d steps, a frame's worst %.1f ms, average %.2f ms\n", what, done, files, n, steps, worst, sum / n);
    g_loading = false;
}
static void All()
{
    Run("fast disk", 100, 0.3, 0.1, 400); Run("slow disk (12 ms)", 100, 12, 0.1, 400); Run("heavy files (1 ms each)", 100, 0.3, 1, 400);
    stuck = true; Run("a queue that can't move", 10, 0.3, 0.1, 10); stuck = false;
    broken = true; Run("a read error", 10, 0.3, 0.1, 10); broken = false;
    Run("nothing to load", 0, 0, 0, 10);
}
int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old;
    if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) { printf("no room at 0x%X\n", img.Base); return 1; }
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1];
    if (!LocateLoader(img)) { printf("not found\n"); return 1; }
    printf("%s: place 0x%X, states 0x%X, error 0x%X, queue 0x%X, top 0x%X\n", v[1], g_load.call, g_load.states, g_load.error, g_load.queue, g_load.top);
    bool iii = g_key == "gta3", vc = g_key == "gtavc";
    Jump(iii ? 0x409BE0 : vc ? 0x40BEB0 : 0x40E170, (void*)&Process); Jump(iii ? 0x40A060 : vc ? 0x40B8A0 : 0x40CBA0, (void*)&Request);
    if (vc) *(uint8_t*)(uintptr_t)(g_load.call + 7) = 0xC3;   // back to us where Update goes on
    entry = vc ? 0x40EF43 : CallTo(img, g_load.call);
    printf(" as the game was\n"); All();
    if (!ApplyLoader()) { printf("not applied\n"); return 1; }
    if (!vc) entry = g_load.call + 5 + *(uint32_t*)(uintptr_t)(g_load.call + 1);
    printf(" with the change\n"); All();
    if (vc) for (uint32_t on = 0; on < 2; on++) { *(uint32_t*)(uintptr_t)g_load.player = on; printf("  compare with %u: %s\n", on, (Frame() & 1) == (on == 0) ? "right" : "WRONG"); }
}
