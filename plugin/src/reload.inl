// Part of tweaks.cpp. Wasted or busted outside a mission: the last save comes back instead of the hospital or the police station (owner, 2026-12-31;
// the launcher's "Reload when wasted or busted", CTE_RELOAD, on its own switch: Retry mission and the autosave don't need it).
//
// Which save: the newest one of THIS game: the one it was loaded from, or anything saved since then (autosave or his own). Never a save of another
// playthrough: a new game without a save yet stays as the game has it.
// How: what Load game does. The menus only act while the picture isn't fading, and the fade comes 2048 ms (SA 3000 ms) after he went down: before
// that the menu is opened behind a black picture, on its "loading" page with that slot, as quick load does.
static bool g_reload = true, g_reloadOn;
enum { ReloadNone, ReloadWaits, ReloadMenu };
static int g_rlStep; static DWORD g_rlSince, g_rlNot;
static int g_rlSlot; static bool g_rlAsked;               // the menu has the page: it isn't opened a second time while the game shuts down for the load
static ULONGLONG g_thisSince;                             // since when this game runs

static ULONGLONG FileNow() { FILETIME f; GetSystemTimeAsFileTime(&f); return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static ULONGLONG SavedAt(int slot)
{
    wchar_t path[MAX_PATH] = L"";
    if (!g_savesW[0]) return 0;
    _snwprintf(path, MAX_PATH - 1, L"%ls\\%ls%d.b", g_savesW, g_as.sa ? L"GTA San Andreas User Files\\GTASAsf" : g_as.iiiReturns ? L"GTA3 User Files\\GTA3sf" : L"GTA Vice City User Files\\GTAVCsf", slot);
    WIN32_FILE_ATTRIBUTE_DATA d;
    return GetFileAttributesExW(path, GetFileExInfoStandard, &d) && d.nFileSizeLow > 1000 ? ((ULONGLONG)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime : 0;
}
static int LastSave()
{
    int best = 0; ULONGLONG when = 0;
    for (int i = 1; i <= 8; i++)
    {
        ULONGLONG at = SavedAt(i);
        if (at && (i == g_thisSlot || at > g_thisSince) && at > when) { best = i; when = at; }
    }
    return best;
}
static void GameBegins() { g_thisSlot = g_loadPageSlot; g_thisSince = FileNow(); g_loadPageSlot = 0; g_rlStep = ReloadNone; }

static int MenuSlot() { uint8_t* m = (uint8_t*)(uintptr_t)(g_menu.menu + g_menu.slotOff); return (g_menu.bytePage ? (int)(int8_t)*m : *(int*)m) + 1; }
static void ReloadFrame()
{
    if (!g_menuKnown || !g_as.players) return;
    uint8_t* me = PlayerPed();
    if ((MenuOpen() || !me) && MenuPage() == g_menu.loadPage) { int s = MenuSlot(); if (s >= 1 && s <= 8) g_loadPageSlot = s; }
    if (!g_reloadOn || !me) { g_rlStep = ReloadNone; return; }
    uint8_t state = Info()[g_as.wb];
    DWORD tick = GetTickCount();
    if (g_rlStep == ReloadNone)
    {
        if (state != 1 && state != 2) return;
        if (g_rlNot && tick - g_rlNot < 15000) return;    // it couldn't be loaded: the hospital then
        if (g_retryOn && (g_rtStep != RetryNone || ((char (__cdecl*)())(uintptr_t)g_as.onMission)())) return;   // Retry mission has it
        g_rlSlot = LastSave();
        if (!g_rlSlot) { g_rlNot = Stamp(tick); Log("Reload: no save of this game yet, as the game has it"); return; }
        g_rlStep = ReloadWaits; g_rlSince = tick;
    }
    if (g_rlStep == ReloadWaits)
    {
        if (state != 1 && state != 2) { g_rlStep = ReloadNone; return; }
        HoldDown();                                       // the fade stays ahead
        if (tick - g_rlSince < 1700) return;              // long enough to read "WASTED"
        AsPopulate();                                     // the menu goes by this list
        if (*(int*)(uintptr_t)(g_as.slots + 4 * (g_rlSlot - 1)) != 0) { g_rlNot = Stamp(tick); g_rlStep = ReloadNone; Log("Reload: slot %d can't be read", g_rlSlot); return; }
        Log("Reload: loading slot %d", g_rlSlot);
        g_rlStep = ReloadMenu; g_rlSince = tick; g_rlAsked = false;
    }
    if (tick - g_rlSince > 4000)
    {
        g_rlNot = Stamp(tick); g_rlStep = ReloadNone; Log("Reload: the menu didn't load it, as the game has it");
        if (MenuOpen()) *(uint8_t*)(uintptr_t)g_menu.close = 1;
        return;
    }
    HoldDown();
    if (!MenuOpen()) { if (!g_rlAsked) *(uint8_t*)(uintptr_t)g_menu.open = 1; return; }
    uint8_t *slot = (uint8_t*)(uintptr_t)(g_menu.menu + g_menu.slotOff), *page = (uint8_t*)(uintptr_t)(g_menu.menu + g_menu.pageOff);
    if (g_menu.bytePage) { *slot = (uint8_t)(g_rlSlot - 1); *page = (uint8_t)g_menu.loadPage; }
    else { *(int*)slot = g_rlSlot - 1; *(int*)page = g_menu.loadPage; }
    g_loadPageSlot = g_rlSlot; g_rlAsked = true;
}
// The picture goes dark over the last half second before that (owner, 2027-01-01: smoother), and what comes after the black comes out of it slowly
// (crt.cpp, CrtEase). How dark: 0 to 1.
float EaseDark()
{
    if (g_rlStep != ReloadWaits) return 0;
    float t = ((float)(GetTickCount() - g_rlSince) - 1150) / 500;
    return t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t);
}
static bool ReloadCovers() { return g_rlStep == ReloadMenu && PlayerPed(); }
