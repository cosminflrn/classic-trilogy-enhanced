// Test: do Retry mission and the autosave's message find their places when other mods have already put a jump over the first bytes of every
// function they use? (The Widescreen Fix does it once the game runs, so loading its .asi here shows nothing: owner, 2026-12-31.)
// Built and run like loader.cpp: hooked.exe gta3|gtavc|gtasa <path of the .exe>.
#include <windows.h>
static wchar_t g_exe[MAX_PATH];
static DWORD TestName(HMODULE m, wchar_t* to, DWORD n) { if (m) return GetModuleFileNameW(m, to, n); wcscpy(to, g_exe); return (DWORD)wcslen(to); }
#define GetModuleFileNameW TestName   // the running program's .exe on disk is the game's, as in a real start
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    MultiByteToWideChar(CP_ACP, 0, v[2], -1, g_exe, MAX_PATH);
    g_key = v[1]; bool vc = g_key == "gtavc", sa = g_key == "gtasa";
    Image img = Pristine();
    if (img.Data.empty()) { printf("can't read the .exe\n"); return 1; }
    if (!(sa ? LocateAutosaveSa(img) : LocateAutosave(img, vc)) || !LocateRetry(img)) { printf("%s: not found in the clean .exe\n", v[1]); return 1; }
    RetryAt clean = g_rt; uint32_t help = g_as.help;
    for (uint32_t f : { clean.police, clean.sort, clean.big, clean.get, clean.give, clean.request, clean.load, clean.info, clean.darkel, help })
        if (f) { img.Data[f - img.Base] = 0xE9; uint32_t to = 0x10000000 + f; memcpy(&img.Data[f - img.Base + 1], &to, 4); }
    g_rt = RetryAt(); g_as = AutoSaveAt();
    g_retry = true; BuildTweaks(g_key, 2);
    bool autosave = false, retry = false;
    for (auto& t : g_tweaks)
    {
        if (t.Name.find("Autosave") == 0) autosave = t.Locate(img);
        if (t.Name == "Retry mission") retry = t.Locate(img);
    }
    bool ok = autosave && retry && help && g_as.help == help && !memcmp(&clean, &g_rt, sizeof clean);
    printf("%s %s: autosave %d, its message %s, retry %d\n", ok ? "ok " : "BAD", v[1], autosave, g_as.help == help && help ? "found" : "NOT found", retry);
    return !ok;
}
