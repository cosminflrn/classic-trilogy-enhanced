// Test: does every tweak find its place in the three .exe files? (DEVELOPMENT.md, "Starting a new chat"). Built with mingw (add
// -msse2 -mfpmath=sse, or the checks on float constants fail), run under Wine: locate.exe gta3|gtavc|gtasa <path of the .exe>.
// Expected misses: "Frame limiter locked" (only in memory after the Widescreen Fix) and Trails (needs sharptrails.asi);
// "Locked menu rows hidden", "Quicker behind a retry's black picture", "Quick load: no menu click" (III, VC), "No blinking hint" (III): they read the running game.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
int main(int c, char** v)
{
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    memcpy(img.Data.data(), file.data(), nt->OptionalHeader.SizeOfHeaders);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    g_handling = 2; g_quickSlot = 1; g_betterAudio = true;
    BuildTweaks(v[1], 2);
    int bad = 0;
    for (auto& t : g_tweaks) { bool ok = t.Locate && t.Locate(img); if (!ok) bad++; printf("%s %s 0x%X\n", ok ? "ok  " : "MISS", t.Name.c_str(), t.Address); }
    printf("%d tweaks, %d missing; missions 0x%X echo 0x%X/0x%X bar 0x%X\n", (int)g_tweaks.size(), bad, g_as.missions, g_echoImport, g_echoSamples, g_saBarFrom);
}
