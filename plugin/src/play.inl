// Part of tweaks.cpp (included there, right before BuildTweaks): how the games play. The pause menu (always there with
// Esc, opened on alt-tab), cutscene sound kept across a pause, stopping in mission markers, no tiredness,
// fewer voices at once, the small steering squeal, cameras, brightness, the quick load's black cover, the text drawn
// over the map and controls pages (overlay in crt.cpp).
//
// Whole functions are hooked with MinHook, always after the other mods have started (Late), found by the function's own
// first bytes. Addresses in the comments are the v1.0 US ones.

static bool HookFn(uint32_t at, void* to, void** original)
{
    if (Keyed(at, 5)) return false;
    MH_STATUS s = MH_Initialize();
    return (s == MH_OK || s == MH_ERROR_ALREADY_INITIALIZED)
        && MH_CreateHook((void*)(uintptr_t)at, to, original) == MH_OK && MH_EnableHook((void*)(uintptr_t)at) == MH_OK;
}
// An address known from the v1.0 US .exe (plugin-sdk's lists) is only used when this .exe uses it too: a function must be called
// from its code, a variable read by it, at least this often.
static int CallsTo(const Image& img, uint32_t fn)
{
    int n = 0;
    for (size_t i = 0; i + 5 <= img.Data.size(); i++) if (img.Data[i] == 0xE8 && CallTo(img, img.Base + (uint32_t)i) == fn) n++;
    return n;
}
static int UsesOf(const Image& img, uint32_t var)
{
    int n = 0;
    uint8_t b[4]; memcpy(b, &var, 4);
    for (size_t i = 0; i + 4 <= img.Data.size(); i++) if (img.Data[i] == b[0] && memcmp(&img.Data[i], b, 4) == 0) n++;
    return n;
}
static uint32_t Fn(const Image& img, uint32_t fn, int calls) { return img.Has(fn, 16) && CallsTo(img, fn) >= calls ? fn : 0; }
static uint32_t Var(const Image& img, uint32_t var, int uses) { return img.Has(var, 4) && UsesOf(img, var) >= uses ? var : 0; }
static std::vector<uint8_t> Ptr32(const void* p) { std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)p); return w; }
static std::vector<uint8_t> F32Bytes(float f) { std::vector<uint8_t> w(4); memcpy(w.data(), &f, 4); return w; }

// ------------------------------------------------------------------
// The pause menu
// ------------------------------------------------------------------
// The games open it themselves when their "start the menu" byte is set (III RequestFrontEndStartUp, VC and SA menu fields),
// with the same steps as for Esc. Set from the window's messages, which the games handle on their own thread.
static uint32_t g_timeScale;   // III, VC: CTimer's time scale
struct MenuAt
{
    uint32_t menu = 0, pageOff = 0, activeOff = 0, optionOff = 0, open = 0, close = 0, switchPage = 0, slotOff = 0;
    bool bytePage = false;
    int pausePage = 0, mapPage = 0, loadPage = 0;
};
static MenuAt g_menu;
static bool g_menuKnown, g_wantMap, g_legendHeld;
static uint32_t g_legendCount;       // VC: CRadar::MapLegendCounter (0xA10A40)
static volatile DWORD g_menuTick;    // the last frame the menu was open

static bool LocateMenu(const Image& img)
{
    QuickLoadAt keep = g_ql; bool bytes = g_qlBytes;
    bool sa = g_key == "gtasa", vc = g_key == "gtavc";
    bool ok = sa ? LocateQuickLoadSa(img) : LocateQuickLoad(img, vc);
    QuickLoadAt q = g_ql;
    g_ql = keep; g_qlBytes = bytes;
    if (!ok) return false;
    MenuAt m;
    m.menu = q.menu; m.pageOff = q.pageOff; m.activeOff = q.activeOff; m.loadPage = q.loadPage; m.slotOff = q.slotOff; m.bytePage = sa;
    if (sa)
    {
        m.open = m.menu + 0x33; m.close = m.menu + 0x32; m.pausePage = 41; m.mapPage = 5;
        m.switchPage = img.One("56 8B F1 8A 86 5D 01 00 00 88 86 5E 01 00 00 C6 86 EA 1A 00 00 00 E8");
        if (!m.switchPage) return false;
    }
    else if (vc)
    {
        m.open = m.menu + 0x12; m.close = m.menu + 0x11; m.pausePage = 32; m.mapPage = 6;
        uint32_t s = img.One("84 DB 75 0B 89 E9 6A 12 E8 ?? ?? ?? ?? EB");
        if (!s) return false;
        m.switchPage = CallTo(img, s + 8);
        uint32_t l = img.One("4B 72 E8 84 C9 75 16 0F B7 05 ?? ?? ?? ?? 66 FF 05");
        g_legendCount = l && img.Has(img.U32(l + 10), 2) ? img.U32(l + 10) : 0;
    }
    else
    {
        uint32_t s = img.One("80 3D ?? ?? ?? ?? 01 75 07 C6 85 11 01 00 00 00 80 3D ?? ?? ?? ?? 01 75 07 C6 85 11 01 00 00 01");
        if (!s) return false;
        m.close = img.U32(s + 2); m.open = img.U32(s + 18); m.optionOff = 0x54C; m.pausePage = 52;
        // the map is a page of the Interactive Menu Map's own (it was taken for 28, the unused multiplayer map: owner, 2026-12-17): where
        // the pause page's "Map" row leads
        m.mapPage = 25;
        for (int r = 0; r < 8; r++)
        {
            uint32_t row = 0x611930 + 0x184 * 52 + 0x1C + 20 * r;
            auto key = img.At(row + 4, 8);
            if (key.size() == 8 && memcmp(key.data(), "FEG_MAP", 8) == 0) m.mapPage = (int)img.U32(row + 16);
        }
    }
    g_menu = m;
    return true;
}
static bool MenuOpen() { return g_menuKnown && ((uint8_t*)(uintptr_t)g_menu.menu)[g_menu.activeOff] != 0; }
static int MenuPage()
{
    uint8_t* p = (uint8_t*)(uintptr_t)(g_menu.menu + g_menu.pageOff);
    return g_menu.bytePage ? (int)(int8_t)*p : *(int*)p;
}
// A game is running: the player is there (the autosave's addresses)
static uint8_t* PlayerPed()
{
    if (!g_as.players) return nullptr;
    return *(uint8_t**)(uintptr_t)(g_as.players + *(uint8_t*)(uintptr_t)g_as.focus * g_as.stride);
}
static void OpenMenu(bool map)
{
    if (!g_menuKnown || MenuOpen() || !PlayerPed()) return;
    g_wantMap = map;
    *(uint8_t*)(uintptr_t)g_menu.open = 1;
}
// Vice City's map: no legend box while there is nothing to explain (only the player's own arrow). The menu's "show legend" setting
// (menu +0x21) is off meanwhile and back before the menu can save it (Esc, M, or leaving the page).
static void Legend(bool onMap)
{
    if (!g_legendCount) return;
    uint8_t* show = (uint8_t*)(uintptr_t)(g_menu.menu + 0x21);
    bool empty = onMap && *(uint16_t*)(uintptr_t)g_legendCount <= 1;
    if (empty && *show) { *show = 0; g_legendHeld = true; }
    else if (!empty && g_legendHeld) { *show = 1; g_legendHeld = false; }
}
// The map opens from the pause menu only (owner, 2026-12-18: M wasn't reliable, removed)
static bool MenuKey(WPARAM key, bool repeat)   // true = the game doesn't get it
{
    (void)repeat;
    if (g_menuKnown && key == VK_ESCAPE) Legend(false);
    return false;
}
// On the map page W, A, S and D are the arrow keys (owner, 2026-12-31). The games tell the arrows from the number pad by the "extended" bit.
// A key held while the map closes still goes up as what it went down as.
static bool g_wasArrow[4];
static void MapKey(UINT m, WPARAM& key, LPARAM& info)
{
    static const WPARAM from[4] = { 'W', 'A', 'S', 'D' }, to[4] = { VK_UP, VK_LEFT, VK_DOWN, VK_RIGHT };
    static const LPARAM scan[4] = { 0x48, 0x4B, 0x50, 0x4D };
    if (m != WM_KEYDOWN && m != WM_KEYUP) return;
    for (int i = 0; i < 4; i++)
    {
        if (key != from[i]) continue;
        if (m == WM_KEYDOWN && !g_wasArrow[i]) { if (info & 0x40000000 || !MenuOpen() || MenuPage() != g_menu.mapPage) return; g_wasArrow[i] = true; }
        if (!g_wasArrow[i]) return;
        if (m == WM_KEYUP) g_wasArrow[i] = false;
        key = to[i]; info = (info & ~(LPARAM)0x01FF0000) | (scan[i] << 16) | 0x01000000;
        return;
    }
}

// ------------------------------------------------------------------
// III and Vice City: the cutscene's sound goes on after a pause
// ------------------------------------------------------------------
// The menu asks cMusicManager::ChangeMusicMode (III 0x57D310, VC 0x5FC540) for its own mode, which stops the cutscene's
// sound track for good; afterwards the game mode comes back instead of the cutscene's (street sounds, the hotel's music). While
// a cutscene runs the mode now stays and the track is only paused (Miles), then goes on from the same place.
static uint32_t g_musicFn, g_musicModeOff, g_streams;
static void (__fastcall* oMusicMode)(void*, void*, int);
static bool g_musicHeld;
static void PauseTrack(bool on)
{
    static void (__stdcall* pause)(void*, int);
    if (!pause) { HMODULE m = GetModuleHandleA("mss32.dll"); if (m) pause = (void (__stdcall*)(void*, int))GetProcAddress(m, "_AIL_pause_stream@8"); }
    void* track = *(void**)(uintptr_t)g_streams;
    if (pause && track) pause(track, on ? 1 : 0);
}
// Vice City's radio (and the news flash that cuts into it) starts its track again after the menu, or drops it (owner, 2026-12-17). While
// the menu is open the track is paused instead and the music manager stands still (its "disabled" byte, +1); the audio page
// plays stations, so there it gets its menu mode after all.
static uint8_t* g_music;
static bool g_radioHeld;
static bool HoldRadio()
{
    static int (__stdcall* status)(void*);
    if (g_key != "gtavc" || !PlayerPed() || g_music[g_musicModeOff] != 1 || g_music[1]) return false;
    if (!status) { HMODULE m = GetModuleHandleA("mss32.dll"); if (m) status = (int (__stdcall*)(void*))GetProcAddress(m, "_AIL_stream_status@4"); }
    void* track = *(void**)(uintptr_t)g_streams;
    if (!status || !track || status(track) != 4 /* playing */) return false;
    PauseTrack(true);
    g_music[1] = 1; g_radioHeld = true;
    return true;
}
static void ReleaseRadio() { if (!g_radioHeld) return; g_radioHeld = false; g_music[1] = 0; PauseTrack(false); }
// In a cutscene's mode the games play every other sound at a quarter of its volume (cSampleManager::SetChannelVolume and
// SetChannelEmittingVolume: ">>= 2" while the mode is 2), the menu's too (owner: quiet menu sounds when pausing the first cutscene). While
// the held track waits, the mode reads "menu" and the music manager stands still (its "disabled" byte, +1), so it leaves the track alone.
static bool g_sceneMasked;
static DWORD g_heldAt;
static void MaskScene(bool on)
{
    if (on == g_sceneMasked || !g_music) return;
    if (on && (g_music[g_musicModeOff] != 2 || g_music[1])) return;
    g_music[g_musicModeOff] = on ? 0 : 2;
    g_music[1] = on ? 1 : 0;
    g_sceneMasked = on;
}
static bool g_secondAsk;   // III: one more "back to the game" is still to come after this pause
static void __fastcall MusicMode(void* self, void*, int mode)
{
    int want = mode & 0xFF;
    MaskScene(false);
    // the cutscene's own mode is enough: between two parts of a scene no cutscene is "running" (III's intro lost its music on alt-tab)
    bool scene = ((uint8_t*)self)[g_musicModeOff] == 2;
    g_music = (uint8_t*)self;
    if (g_radioHeld)
    {
        ReleaseRadio();
        if (want == 1) return;       // back in the game: the radio goes on where it was
    }
    else if (want == 0 && !scene && HoldRadio()) return;
    if (want == 0 && scene) { PauseTrack(true); g_musicHeld = true; g_secondAsk = false; g_heldAt = GetTickCount(); MaskScene(true); return; }
    if (g_musicHeld)
    {
        g_musicHeld = false;
        PauseTrack(false);
        static bool told;
        if (want == 1 && scene) { g_secondAsk = g_key == "gta3"; if (!told) { told = true; Log("Cutscene sound: went on after a pause"); } return; }
    }
    // III asks for the game's mode twice when the menu closes: the menu itself, then the audio manager's next round (cAudioManager::
    // ProcessSpecial; VC's doesn't). The second one closed the track that had just gone on (owner: only birds after pausing the first
    // cutscene). Once per pause, and only while the scene's track is still open: a scene that ends closes it first.
    else if (g_secondAsk && want == 1)
    {
        g_secondAsk = false;
        if (scene && GetTickCount() - g_menuTick < 2000 && *(void**)(uintptr_t)g_streams) return;
    }
    oMusicMode(self, nullptr, mode);
}
static bool LocateMusic(const Image& img, bool vc)
{
    g_musicFn = img.One(vc ? "53 89 CB 83 EC 08 80 3B 00 0F 84 ?? ?? ?? ?? 0F B6 44 24 10 83 F8 03 0F 87" : "53 56 89 CE 8B 44 24 0C 80 3E 00 0F 84 ?? ?? ?? ?? 0F B6 D0");
    uint32_t p = img.One("80 79 56 00 74 24 0F B6 44 24 08 8B 14 85 ?? ?? ?? ?? 85 D2 74 14 80 7C 24 04 00");
    if (!g_musicFn || !p) return false;
    g_streams = img.U32(p + 14); g_musicModeOff = vc ? 0x398D : 2;
    return img.Has(g_streams, 4);
}

// ------------------------------------------------------------------
// Closing the menu doesn't skip the cutscene behind it
// ------------------------------------------------------------------
// The Esc, Enter or click that closes the menu is "just pressed" in the same frame for the cutscene too, which skips it. III and VC
// look for the skip keys only when CCutsceneMgr::ms_cutsceneLoadStatus is 0 ("cmp [status], 0 / jne", III 0x405035, VC
// 0x406235): that reads ours, not 0 for half a second after the menu. SA: IsCutsceneSkipButtonBeingPressed (0x4D5D10).
static volatile int g_skipStatus;
static uint32_t g_skipReal;
static bool SkipBlocked() { return GetTickCount() - g_menuTick < 500 || GetForegroundWindow() != g_window; }
static bool (__cdecl* oSkipPressed)();
static bool __cdecl SkipPressed() { return !SkipBlocked() && oSkipPressed(); }

// ------------------------------------------------------------------
// III and Vice City: where the scripts' markers are
// ------------------------------------------------------------------
// Up to v0.32.1 the player's car was also stopped in them, as in SA. Taken out (owner, 2026-12-31: Vice City's hotel never worked, "drop this feature
// altogether, we can also break something"): the games decide alone. What stays only listens: the middle of the last small place asked about, for
// Retry mission, and the pools of cars and people, whose addresses are read here.
static uint32_t g_params;
static uint32_t SpeedOff() { return g_key == "gta3" ? 0x78 : g_key == "gtavc" ? 0x70 : 0x44; }
static uint8_t* PlayerCar(uint8_t* ped)
{
    if (!ped) return nullptr;
    if (g_key == "gtasa") return (ped[0x46D] & 1) ? *(uint8_t**)(ped + 0x58C) : nullptr;
    return ped[g_as.inVeh] ? *(uint8_t**)(ped + g_as.inVeh - 4) : nullptr;
}
static float CarSpeed(uint8_t* car) { float* v = (float*)(car + SpeedOff()); return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
typedef void(__fastcall* AskFn)(void*, void*, int, uint32_t*);
typedef uint8_t*(__fastcall* PoolGetFn)(void*, void*, int);
enum { AskPlayer, AskPed, AskCar };
struct Ask
{
    int who; bool corners; int flat[2], high[2];   // the "stopped" and "stopped in a car" commands, without and with heights
    uint32_t fn, pool, get;                        // the game's function; for a passenger or car: its pool and "the one with this number"
    AskFn was;
};
static Ask g_ask[6] = {
    { AskPlayer, false, { 0xE6, 0xE8 },   { 0xF8, 0xFA },   0, 0, 0, nullptr }, { AskPlayer, true, { 0x199, 0x19B }, { 0x19E, 0x1A0 }, 0, 0, 0, nullptr },
    { AskPed,    false, { 0xEF, 0xF1 },   { 0x101, 0x103 }, 0, 0, 0, nullptr }, { AskPed,    true, { 0x1A3, 0x1A5 }, { 0x1A8, 0x1AA }, 0, 0, 0, nullptr },
    { AskCar,    false, { 0x1AE, 0x1AE }, { 0x1B0, 0x1B0 }, 0, 0, 0, nullptr }, { AskCar,    true, { 0x1AB, 0x1AB }, { 0x1AC, 0x1AC }, 0, 0, 0, nullptr } };
// The last place the scripts asked about with the player in it (III, VC): its middle, for "Retry mission". A mission's marker is asked about
// every frame until it starts; near its edge he came back beside it (owner, 2026-12-31: III, near the blue marker, not in it)
static struct { float x, y; DWORD at; } g_asked;
static void AskedPlace(const Ask& a, int cmd)
{
    if (a.who != AskPlayer) return;
    bool high = a.corners ? cmd == 0x57 || cmd >= 0x19C : cmd >= 0xF5;       // E3..E8 / 56, 197..19B without heights, F5..FA / 57, 19C..1A0 with
    uint8_t* me = PlayerPed();
    const float *p = (const float*)(uintptr_t)g_params, *q = p + (high ? 4 : 3);
    if (!me) return;
    const float* at = (const float*)(me + 0x34);
    float x = p[1], y = p[2], rx = q[0], ry = q[1];
    if (a.corners) { x = (p[1] + q[0]) / 2; y = (p[2] + q[1]) / 2; rx = fabsf(p[1] - q[0]) / 2; ry = fabsf(p[2] - q[1]) / 2; }
    if (!(rx < 6 && ry < 6) || !(fabsf(at[0] - x) <= rx) || !(fabsf(at[1] - y) <= ry)) return;
    g_asked = { x, y, GetTickCount() };
}
static void AskStopped(const Ask& a, void* self, int cmd, uint32_t* ip) { a.was(self, nullptr, cmd, ip); AskedPlace(a, cmd); }
template <int I> static void __fastcall Asked(void* self, void*, int cmd, uint32_t* ip) { AskStopped(g_ask[I], self, cmd, ip); }
static AskFn const AskedFns[6] = { &Asked<0>, &Asked<1>, &Asked<2>, &Asked<3>, &Asked<4>, &Asked<5> };
static bool LocateMarkers(const Image& img)
{
    bool vc = g_key == "gtavc";
    uint32_t to = img.One("53 56 57 55 83 EC 30 8B 7C 24 44 8B 74 24 48 C6 44 24 04 00 8D 87 0B FF FF FF");
    if (!to || img.B(to + 0x4A) != 0x8B || img.B(to + 0x4B) != 0x35) return false;
    g_params = img.U32(to + 0x4C);
    if (!img.Has(g_params, 64)) return false;
    g_ask[0].fn = to;
    g_ask[1].fn = img.One("53 56 57 55 83 EC 30 8B 7C 24 44 89 F8 8B 74 24 48 83 E8 57 89 CD 89 FA C6 44 24 04 00 74 0A 2D 45 01 00 00 83 F8 04");
    g_ask[2].fn = img.One(vc ? "53 56 57 55 83 EC 28 8B 7C 24 3C 8B 54 24 40 C6 44 24 08 00 8D 87 02 FF FF FF 89 CD 83 F8 05"
                             : "53 56 57 55 83 EC 30 8B 7C 24 44 8B 74 24 48 C6 44 24 04 00 8D 87 02 FF FF FF 89 CD 83 F8 05");
    g_ask[3].fn = img.One(vc ? "53 56 57 55 83 EC 28 8B 7C 24 3C 89 F8 8B 54 24 40 2D A4 00 00 00 89 CD 89 FE"
                             : "53 56 57 55 83 EC 30 8B 7C 24 44 89 F8 8B 74 24 48 2D A4 00 00 00 89 CD 89 FA");
    g_ask[4].fn = img.One(vc ? "53 56 57 55 83 EC 20 8B 6C 24 34 8B 7C 24 38 C6 44 24 04 00 8D 85 51 FE FF FF 89 CE 83 F8 01"
                             : "53 56 57 55 83 EC 28 8B 7C 24 3C 8B 54 24 40 C6 44 24 0C 00 8D 87 51 FE FF FF 89 CD 83 F8 01");
    g_ask[5].fn = img.One(vc ? "53 56 57 55 83 EC 20 8B 6C 24 34 89 E8 8B 7C 24 38 2D B1 00 00 00 89 CE 89 EA"
                             : "53 56 57 55 83 EC 28 8B 7C 24 3C 89 F8 8B 54 24 40 2D B1 00 00 00 89 CD 89 FE");
    for (Ask& a : g_ask)
    {
        if (!a.fn) return false;
        if (a.who == AskPlayer) continue;
        a.get = 0;                            // "mov eax, [params] / mov ecx, [pool] / push eax / call CPool::GetAt"
        for (uint32_t i = a.fn + 0x20; i < a.fn + 0x60; i++)
            if (img.B(i) == 0xA1 && img.U32(i + 1) == g_params && img.B(i + 5) == 0x8B && img.B(i + 6) == 0x0D && img.B(i + 11) == 0x50 && img.B(i + 12) == 0xE8)
            { a.pool = img.U32(i + 7); a.get = CallTo(img, i + 12); }
        if (!a.get || !img.Has(a.pool, 4) || !img.Has(a.get, 16)) return false;
    }
    // the number "stopped" goes by is where HoldStill writes it: "fcomp [car + 108h / 100h] / fnstsw ax / test ah, 5"
    return !img.Find(vc ? "D8 9A 00 01 00 00 DF E0 F6 C4 05" : "8B 44 24 04 D8 98 08 01 00 00 DF E0 F6 C4 05").empty();
}

// ------------------------------------------------------------------
// Fewer voices at once (all three)
// ------------------------------------------------------------------
// Every pedestrian near the player talks when he likes; with City life up they all did at the same time. At most two start
// in any 3 seconds, never closer than 0.7 s. III/VC: cPedComments::Add (0x5755C0 / 0x5DDF10). SA: CAEPedSpeechAudioEntity::
// AddSayEvent (0x4E6550), where the player's own voice and what the story forces to be heard always pass. Mission dialogue
// is played elsewhere in all three.
static DWORD g_voice[2];
static bool VoiceFree()
{
    DWORD now = GetTickCount();
    return now - g_voice[0] >= 3000 && now - g_voice[1] >= 700;   // [0] = the one before the last, [1] = the last
}
static void VoiceUsed() { g_voice[0] = g_voice[1]; g_voice[1] = GetTickCount(); }
// III and VC: voices louder (owner, 2026-12-31). What a mission says while you play goes through its own stream at 80 of 127 (cSampleManager::
// SetStreamedVolumeAndPan, stream 1 and up; 0 is the radio and the cutscenes, which play at 127), so it was lost under the engine. Now the most
// the games have, 127; what people in the street say is half as loud again. The player's own volume slider and the fades come after it.
// Nothing else gets quieter meanwhile (owner, 2026-12-31: "let the other sounds and music play the same volume, it's irritating"): v0.32.1's own
// lowering of the effects is gone, and so is the games' lowering of the radio (stream 0, effect 0) to 25 of 100 while a mission's voice plays,
// with its slow way back (40 frames): the radio keeps the volume it had before the voice. San Andreas: below, "Radio and sounds stay up".
static uint8_t Louder(uint8_t v) { return (uint8_t)(std::min)(127, v * 3 / 2); }
static uint32_t g_voiceStreams; static int (__stdcall* g_streamStatus)(void*);   // cSampleManager's streams (III 0x709C50, VC 0x978668); Miles
static DWORD g_voiceAt; static int g_radioLevel = 100;
static bool VoicePlays()
{
    if (!g_streamStatus) { HMODULE m = GetModuleHandleA("mss32.dll"); if (m) g_streamStatus = (int (__stdcall*)(void*))GetProcAddress(m, "_AIL_stream_status@4"); }
    if (!g_voiceStreams || !g_streamStatus) return false;
    for (int i = 1; i <= (g_key == "gtavc" ? 2 : 1); i++) if (void* s = ((void**)(uintptr_t)g_voiceStreams)[i]) if (g_streamStatus(s) == 4) return true;   // 4: playing
    return false;
}
static int RadioLevel(int volume)
{
    DWORD now = GetTickCount();
    if (VoicePlays()) g_voiceAt = Stamp(now);
    if (g_voiceAt && now - g_voiceAt < 2000) return volume >= 20 ? (std::max)(volume, g_radioLevel) : volume;   // 0: off, or between two stations
    g_voiceAt = 0;
    if (volume >= 20) g_radioLevel = volume;
    return volume;
}
static void (__fastcall* oStreamVolume)(void*, void*, int, int, int, int);
static void __fastcall StreamVolume(void* self, void*, int volume, int pan, int effect, int stream)
{
    if ((effect & 0xFF) && (stream & 0xFF) >= 1) volume = (std::min)(127, (volume & 0xFF) * 8 / 5);
    else if (!(effect & 0xFF) && !(stream & 0xFF)) volume = RadioLevel(volume & 0xFF);
    oStreamVolume(self, nullptr, volume, pan, effect, stream);
}
// San Andreas, the same: CAERadioTrackManager::UpdateRadioVolumes (0x4EA010) takes 9 dB and more off the radio while a mission's voice plays within 15 m;
// it goes on as if none did. And CAEAudioHardware::RescaleChannelVolumes (0x4D8990) takes the loudest sound's level above 0 off every other sound: a
// voice made the engine and the street disappear. While one plays (and a second after) nothing is above 0, so nobody loses anything; the voice itself comes
// out exactly as loud as before (it was the 0 the others were measured by).
static uint32_t g_saAudioAt, g_saDone, g_saEvent, g_saVoiceAt;
static bool SaVoice()
{
    for (int i = 0; i < 2; i++)
        if (!(((int (__fastcall*)(void*, void*, int))(uintptr_t)g_saDone)((void*)(uintptr_t)g_saAudioAt, nullptr, i) & 0xFF)
            && (((int (__fastcall*)(void*, void*, int))(uintptr_t)g_saEvent)((void*)(uintptr_t)g_saAudioAt, nullptr, i) & 0xFFFF) != 0xFFFF) return true;
    return false;
}
static uint32_t g_rescaleFn;
static void (__fastcall* oRescale)(uint8_t*, void*);
static void __fastcall Rescale(uint8_t* hw, void*)
{
    DWORD now = GetTickCount();
    if (SaVoice()) g_saVoiceAt = Stamp(now);
    if (g_saVoiceAt && now - g_saVoiceAt < 1000)
    {
        float* level = (float*)(hw + 0x110); int n = *(uint16_t*)(hw + 0x8E);
        for (int i = 0; i < n && i < 197; i++) if (level[i] > 0) level[i] = 0;
        *(float*)(hw + 0x42C) = *(float*)(hw + 0x428) = 0;                                    // what the last frame's loudest left behind
    }
    oRescale(hw, nullptr);
}
// San Andreas: voices louder too (owner, 2026-12-31). CAESound::CalculateVolume (0x4EFA10) works out how loud each sound is at the camera (+0x60, in dB,
// 0 = as loud as its file). A voice below 0 comes up, a mission's by 6 dB, one in the street by 4, but never above 0: whatever is above 0 makes the game
// turn everything else down. Which sound is a voice: the place its file was loaded to (+0, 20 to 25 people, 26 and 27 what a mission says).
static float VoiceLevel(int place, float level)
{
    float more = place == 26 || place == 27 ? 6.0f : place >= 20 && place <= 25 ? 4.0f : 0.0f;
    return more && level < 0 && level > -60 ? (std::min)(0.0f, level + more) : level;
}
static void (__fastcall* oSoundLevel)(uint8_t*, void*);
static void __fastcall SoundLevel(uint8_t* sound, void*)
{
    oSoundLevel(sound, nullptr);
    float& level = *(float*)(sound + 0x60); level = VoiceLevel(*(int16_t*)sound, level);
}
static void (__fastcall* oAddComment)(void*, void*, void*);
static void __fastcall AddComment(void* self, void*, void* comment)
{
    if (!VoiceFree()) return;
    VoiceUsed();
    uint8_t said[28]; memcpy(said, comment, sizeof said);   // +24 its volume, +25 the frames it may wait: 10 = new, less = put back in the queue
    if (said[25] == 10) said[24] = Louder(said[24]);
    oAddComment(self, nullptr, said);
}
static int (__fastcall* oSay)(void*, void*, int, int, int, int, int, int, int);
static int __fastcall Say(void* self, void*, int event, int phrase, int delay, int chance, int silence, int force, int front)
{
    uint8_t* ped = PlayerPed();
    bool always = (force & 0xFF) || (front & 0xFF) || (ped && (uint8_t*)self > ped && (uint8_t*)self < ped + 0x7C4);
    if (!always && !VoiceFree()) return -1;
    int r = oSay(self, nullptr, event, phrase, delay, chance, silence, force, front);
    if (!always && (int16_t)r >= 0) VoiceUsed();
    return r;
}

// ------------------------------------------------------------------
// III and Vice City: the crosshair only while aiming or shooting (owner, 2027-01-01: "as in SA", then "also when only shooting")
// ------------------------------------------------------------------
// CHud::Draw shows it on foot whenever a gun is in his hand and the mouse moves the camera (CCam::Using3rdPersonMouseCam, III 0x457460, VC 0x4758B0). Its
// first call there now also asks whether the aim button is held (CPad::GetTarget, III 0x493970, VC 0x4AA4D0). Sniper, rocket launcher and the other
// sights of their own, and shooting out of a helicopter, go by the camera's mode and stay as they are. Shooting: the fire button (CPad::GetWeapon, III
// 0x493490, VC 0x4AAA60), and a second after it, so single shots don't make it blink.
struct AimAt { uint32_t call = 0, pad = 0, target = 0, fire = 0, off = 0; };
static AimAt g_aim;
static bool LocateAim(const Image& img)
{
    bool vc = g_key == "gtavc"; AimAt a;
    uint32_t m = img.One(vc ? "66 83 FE 27 75 02 B3 01 B9 ?? ?? ?? ?? 01 C1 81 C1 88 01 00 00 E8 ?? ?? ?? ?? 84 C0 74 1C 6A 00 E8 ?? ?? ?? ?? 59 89 C1 E8"
                            : "66 83 FF 26 75 02 B3 01 B9 ?? ?? ?? ?? 01 C1 81 C1 A4 01 00 00 E8 ?? ?? ?? ?? 84 C0 74 1C 6A 00 E8 ?? ?? ?? ?? 59 89 C1 E8");
    if (!m) return false;
    a.call = m + 21; a.pad = CallTo(img, m + 32); a.off = vc ? 0xF0 : 0xDF;
    a.target = Fn(img, vc ? 0x4AA4D0 : 0x493970, 5); a.fire = Fn(img, vc ? 0x4AAA60 : 0x493490, 2);
    if (!a.fire || img.U32(a.fire + (vc ? 3 : 2)) != a.off || img.B(a.fire + (vc ? 8 : 7)) != 0x74) return false;
    // "controls off?" first, then the buttons of the two layouts: +0xC and +8
    if (!a.target || img.U32(a.target + (vc ? 6 : 5)) != a.off || !img.Has(a.pad, 8)) return false;
    bool right = false, left = false;
    for (uint32_t k = a.target; k < a.target + 0x60; k++) if (img.B(k) == 0x66 && img.B(k + 1) == 0x83 && img.B(k + 4) == 0) { right |= img.B(k + 3) == 0x0C; left |= img.B(k + 3) == 8; }
    if (!right || !left) return false;
    g_aim = a;
    return true;
}
static uint8_t* Pad0() { return g_aim.pad ? ((uint8_t* (__cdecl*)(int))(uintptr_t)g_aim.pad)(0) : nullptr; }
static uint32_t PadOff() { return g_aim.off; }
static bool (__fastcall* oMouseCam)(void*, void*);
static bool Held(uint32_t button) { return (((int (__fastcall*)(void*, void*))(uintptr_t)button)(Pad0(), nullptr) & 0xFF) != 0; }
static DWORD g_firedAt;
static bool GunInHand(const uint8_t* ped);
static bool __fastcall Aiming(void* cam, void*)
{
    DWORD now = GetTickCount(); const uint8_t *me = PlayerPed(), *pad = Pad0();
    if (!me || !GunInHand(me) || pad[g_aim.off] || now - g_firedAt >= 1000) g_firedAt = 0;   // another thing in his hand, or the game holds his controls
    if (me && GunInHand(me) && Held(g_aim.fire)) g_firedAt = Stamp(now);
    return oMouseCam(cam, nullptr) && (g_firedAt || Held(g_aim.target));
}

// ------------------------------------------------------------------
// III and Vice City: on foot, San Andreas's camera (owner, 2026-12-31 and 2027-01-01; the mouse look stays the games' own)
// ------------------------------------------------------------------
// CCam::Process_FollowPedWithMouse (III 0x45FF70, VC 0x47BE8F) looks at a point 0.8 m above his middle from 1.7 + 2 x cos(the angle up or down): 3.7 m when
// level, 2 m from above. San Andreas's (0x522D40, its numbers at 0x8CC548, its steps set in CCamera::Init) looks at 0.6 m, from 2 m plus the step of V:
// 1.45, 3.5 and 5.6 m, and comes to 2.6 m while aiming (1 + 1.6, 0x8CC4C0). So the three numbers the function reads are ours, set before each run:
// - from above the distance stays (that's SA's); looking up the camera comes in as before, or it would lie on the ground all the time, but not nearer than 1.7 m;
// - while aiming the point stays at 0.8 m: the crosshair is a little above the middle, and from 2.6 m it would lie on his head;
// - a change takes about a quarter of a second. Walls, the sight's place on the screen and where he faces: the games' own code, untouched.
// V: VC steps in tweaks.cpp; III had only close and from above: now close, medium, far, from above (CycleIii).
struct FootAt { uint32_t call = 0, base = 0, angle = 0, up = 0, alpha = 0, mouse = 0, cycle = 0, style = 0, cam = 0, replay = 0; };
static FootAt g_foot;
static float g_footBase = 1.7f, g_footAngle = 2.0f, g_footUp = 0.8f;
static const float FootSteps[3] = { 1.45f, 3.5f, 5.6f }, g_footAim = 2.6f;
static float g_footFar; static DWORD g_footAt;
static bool GunInHand(const uint8_t* ped)   // the kinds the crosshair is drawn for
{
    bool vc = g_key == "gtavc";
    int kind = *(const int*)(ped + (vc ? 0x408 + (ped[0x504] & 15) * 24 : 0x35C + (ped[0x498] & 15) * 24));
    return vc ? (kind >= 17 && kind <= 27) || (kind >= 31 && kind <= 33) : (kind >= 2 && kind <= 6) || kind == 9;
}
static void FootCamera(const uint8_t* cam, DWORD now)
{
    uint8_t* me = PlayerPed();
    bool aims = me && g_aim.target && GunInHand(me) && Held(g_aim.target);
    float far_ = aims ? g_footAim : FootSteps[g_pedZoom], up = aims ? 0.8f : 0.6f, past = (now - g_footAt) / 1000.0f;
    if (!g_footAt || past > 0.5f) { g_footFar = far_; g_footUp = up; }                       // he was in a car, or nothing ran: no gliding in from there
    else { float k = 1 - expf(-past * 12); g_footFar += (far_ - g_footFar) * k; g_footUp += (up - g_footUp) * k; }
    g_footAt = Stamp(now);
    g_footBase = g_footFar; g_footAngle = 0;
    if (*(const float*)(cam + g_foot.alpha) > 0) { g_footBase = (std::max)((std::min)(g_footFar, 1.7f), g_footFar * 1.7f / 3.7f); g_footAngle = g_footFar - g_footBase; }
}
static void (__fastcall* oOnFoot)(uint8_t*, void*, const float*, float, float, float);
static void __fastcall OnFoot(uint8_t* cam, void*, const float* target, float a, float b, float c) { FootCamera(cam, GetTickCount()); oOnFoot(cam, nullptr, target, a, b, c); }
static bool (__fastcall* oCycleIii)(void*, void*);
static bool __fastcall CycleIii(void* pad, void*)
{
    if (!oCycleIii(pad, nullptr)) return false;
    const uint8_t* cam = (const uint8_t*)(uintptr_t)g_foot.cam;
    // what the game itself asks for after this call; and its other control scheme has its own steps
    if (*(uint8_t*)(uintptr_t)g_foot.replay == 1 || cam[0x5E] != 1 || cam[0x70] || cam[0x73] || *(int*)(uintptr_t)g_foot.style != 0 || !*(uint8_t*)(uintptr_t)g_foot.mouse) return true;
    bool above = *(const float*)(cam + 0x160) == 4.0f;
    if (!above && g_pedZoom >= 2) return true;                                               // from above is next: the game's own step
    g_pedZoom = above ? 0 : g_pedZoom + 1;
    Log("Keep: pedcam=%d", g_pedZoom);
    return above;                                                                            // back from above: the game's own step too
}
static bool LocateFoot(const Image& img)
{
    bool vc = g_key == "gtavc"; FootAt f;
    if (!g_aim.target && !LocateAim(img)) return false;
    uint32_t fn = img.One(vc ? "53 56 89 CB 57 55 81 EC D8 00 00 00 8B B4 24 EC 00 00 00" : "53 56 89 CB 57 55 81 EC C0 00 00 00 8B B4 24 D4 00 00 00");
    uint32_t b = img.One(vc ? "D9 9B AC 00 00 00 D9 05 ?? ?? ?? ?? D9 5C 24 24" : "D9 05 ?? ?? ?? ?? 89 44 24 4C 89 54 24 48 D9 5C 24 24");
    uint32_t n = img.One(vc ? "D9 05 ?? ?? ?? ?? D8 CD D8 44 24 24 D9 5C 24 24" : "D9 05 ?? ?? ?? ?? D8 CA D8 44 24 24 D9 5C 24 24");
    if (!fn || !b || !n) return false;
    f.base = b + (vc ? 8 : 2); f.angle = n + 2; f.alpha = vc ? 0xAC : 0xA8;
    for (uint32_t a = fn; a < fn + 0x400; a++) if (img.B(a) == 0xD8 && img.B(a + 1) == 0x05 && img.Has(img.U32(a + 2), 4) && img.F32(img.U32(a + 2)) == 0.8f) { if (f.up) return false; f.up = a + 2; }
    for (size_t i = 0; i + 5 <= img.Data.size(); i++) if (img.Data[i] == 0xE8 && CallTo(img, img.Base + (uint32_t)i) == fn) { if (f.call) return false; f.call = img.Base + (uint32_t)i; }
    if (!f.up || !f.call || img.F32(img.U32(f.base)) != 1.7f || img.F32(img.U32(f.angle)) != 2.0f) return false;
    if (!vc)
    {
        uint32_t c = img.One("83 BD CC 00 00 00 02 75 5C 80 7D 70 00 75 56 80 7D 73 00 75 50 83 3D");
        if (!c || img.B(c - 24) != 0xE8 || img.B(f.call - 30) != 0x80) return false;
        f.cycle = c - 24; f.style = img.U32(c + 23); f.replay = img.U32(c - 13); f.mouse = img.U32(f.call - 28); f.cam = img.U32(g_aim.call - 12);
        for (uint32_t v : { f.style, f.replay, f.mouse, f.cam }) if (!img.Has(v, 4)) return false;
    }
    g_foot = f;
    return true;
}
static bool ApplyFoot()
{
    auto call = [](uint32_t at, const void* to, void** was) {
        if (*(uint8_t*)(uintptr_t)at != 0xE8) return false;
        *was = (void*)(uintptr_t)(at + 5 + *(int32_t*)(uintptr_t)(at + 1));
        std::vector<uint8_t> w; AddRel(w, at, (uint32_t)(uintptr_t)to);
        return WriteCode(at + 1, w);
    };
    return call(g_foot.call, (const void*)&OnFoot, (void**)&oOnFoot) && WriteCode(g_foot.base, Ptr32(&g_footBase)) && WriteCode(g_foot.angle, Ptr32(&g_footAngle))
        && WriteCode(g_foot.up, Ptr32(&g_footUp)) && (!g_foot.cycle || call(g_foot.cycle, (const void*)&CycleIii, (void**)&oCycleIii));
}

// ------------------------------------------------------------------
// III and Vice City: no little squeal at every turn of the wheel
// ------------------------------------------------------------------
// cAudioManager::ProcessVehicleSkidding (III 0x56BCB0, VC 0x5F0900) plays the tyre sound as soon as a wheel's state is
// "skidding", which a tap on left or right does for a moment. For the player's car it now starts once a wheel has skidded for a
// third of a second; wheelspin and locked wheels (handbrake) sound at once, as before.
static int (__fastcall* oSkid)(void*, void*, uint8_t*);
static int __fastcall Skid(void* self, void*, uint8_t* params)
{
    bool vc = g_key == "gtavc";
    uint8_t* car = *(uint8_t**)(params + (vc ? 0xC : 8));
    if (car && car == PlayerCar(PlayerPed()) && (!vc || *(int*)params == 0))
    {
        const int* wheel = (const int*)(car + (vc ? 0x5CC : 0x598));
        bool skidding = false, hard = false;
        for (int i = 0; i < 4; i++) { if (wheel[i] == 2) skidding = true; else if (wheel[i] == 1 || wheel[i] == 3) hard = true; }
        static DWORD since, last;
        DWORD now = GetTickCount();
        if (skidding) { if (!since || now - last > 150) since = now; last = now; }
        if (!hard && skidding && now - since < 330) return 1;
    }
    return oSkid(self, nullptr, params);
}

// ------------------------------------------------------------------
// San Andreas: Left Shift pedals fast on a bicycle
// ------------------------------------------------------------------
// CPlayerPed::ControlButtonSprint (0x60A610; 1 = bicycle) builds up speed from quick taps (player data +0x1C, up to 10). Left
// Shift held keeps it full.
static float (__fastcall* oSprint)(uint8_t*, void*, int);
static float __fastcall Sprint(uint8_t* ped, void*, int type)
{
    if (type == 1 && (GetAsyncKeyState(VK_LSHIFT) & 0x8000) && GetForegroundWindow() == g_window)
    {
        uint8_t* data = *(uint8_t**)(ped + 0x480);
        if (data) *(float*)(data + 0x1C) = 10.0f;
    }
    return oSprint(ped, nullptr, type);
}

// ------------------------------------------------------------------
// Brightness: drawn by us, so the middle of the slider is right in all three
// ------------------------------------------------------------------
// III and VC only ever darken below 256 (VC's slider goes to 384: above 256 nothing more happens) and SA sets the screen's gamma, which does
// nothing in a window. So the games' own use of it reads 256 ("leave it"), and crt.cpp applies a brightness curve over the finished
// picture: the middle of the slider is the game as meant on a TV (a little lifted: III 1.12, VC 1.28, SA 1.12), each end
// is 0.6x / 1.67x of that.
static const int g_fullBright = 256;
static uint32_t g_brightAt;
static std::vector<uint32_t> g_brightUses;
static bool LocateBrightness(const Image& img)
{
    g_brightUses.clear();
    if (g_key == "gtasa") { g_brightAt = 0; QuickLoadAt k = g_ql; bool b = g_qlBytes; if (LocateQuickLoadSa(img)) g_brightAt = g_ql.menu + 0x3C; g_ql = k; g_qlBytes = b; return g_brightAt != 0; }
    if (g_key == "gta3")
    {
        uint32_t a = img.One("75 10 81 3D ?? ?? ?? ?? 00 01 00 00 0F 8D"), b = img.One("81 3D ?? ?? ?? ?? 00 01 00 00 D9 EE 7E 0E B9 00 01 00 00");
        uint32_t c = img.One("81 3D ?? ?? ?? ?? 00 01 00 00 D9 EE D9 EE D9 EE 0F 8E");
        if (!a || !b) return false;
        g_brightAt = img.U32(a + 4);
        g_brightUses = { a + 4, b + 2, b + 30 };
        if (c) { g_brightUses.push_back(c + 2); g_brightUses.push_back(c + 24); }
    }
    else
    {
        uint32_t a = img.One("75 10 81 3D ?? ?? ?? ?? 00 01 00 00 0F 8D ?? ?? ?? ?? 6A 00 E8 ?? ?? ?? ?? 8B 2D");
        uint32_t b = img.One("0F 84 ?? ?? ?? ?? A1 ?? ?? ?? ?? 3D FF 00 00 00 89 04 24"), c = img.One("83 C4 0C A1 ?? ?? ?? ?? 3D 00 01 00 00 D9 EE");
        if (!a) return false;
        g_brightAt = img.U32(a + 4);
        g_brightUses = { a + 4, a + 27 };
        if (b) g_brightUses.push_back(b + 7);
        if (c) g_brightUses.push_back(c + 4);
    }
    for (uint32_t u : g_brightUses) if (img.U32(u) != g_brightAt) return false;
    return img.Has(g_brightAt, 4);
}
static bool ApplyBrightness()
{
    for (uint32_t u : g_brightUses) if (!WriteCode(u, Ptr32(&g_fullBright))) return false;
    return true;
}
static bool g_brightOn;
float PictureGamma()   // crt.cpp: 1 = leave the picture
{
    if (!g_brightOn) return 1.0f;
    int v = *(int*)(uintptr_t)g_brightAt;
    float step = v / (g_key == "gta3" ? 32.0f : 24.0f);   // 0..16; III's slider ends at 512, the others' at 384
    if (step < 0) step = 0;
    if (step > 16) step = 16;
    // The middle = the PS2's picture, untouched, in all three (owner, 2027-01-01: "exact ps2 colors"; SA v0.39.0, III and VC v0.41.0). No lift, contrast,
    // colour or black level of ours any more: don't bring them back without asking.
    return 1.0f / powf(1.67f, (step - 8) / 8);
}

// Loading or starting a game while a cutscene runs (owner, 2027-01-01: SA crashed at 0x00571B73, a new game started in the airport scene).
// CGame::ShutDownForRestart empties the players first, CWorld::ClearForRestart ends the cutscene after that, and ending it puts the camera back on
// the player, who is gone. The games never met this: their menu doesn't open in a cutscene, ours does (Esc). So the same routine
// (CCutsceneMgr::DeleteCutsceneData) runs right before the first player is emptied; ClearForRestart then finds no cutscene. The call to
// CPlayerInfo::Clear goes through ours.
static struct { uint32_t site, clear, loaded, end; bool word; } g_endScene;
static void __fastcall EndSceneFirst(void* player, void*)
{
    auto& e = g_endScene;
    bool loaded = e.word ? *(int*)(uintptr_t)e.loaded == 2 : *(uint8_t*)(uintptr_t)e.loaded != 0;
    if (loaded && *(void**)player) { Log("A cutscene ended for the load"); ((void(__cdecl*)())(uintptr_t)e.end)(); }
    ((void(__thiscall*)(void*))(uintptr_t)e.clear)(player);
}
static bool LocateEndScene(const Image& img)
{
    auto& e = g_endScene; e = {}; e.word = g_key == "gtasa";
    uint32_t loop = e.word ? img.One("8B CE E8 ?? ?? ?? ?? 81 C6 90 01 00 00 4F 75 F0 33 C0 B9 19 00 00 00") : img.One("89 E9 E8 ?? ?? ?? ?? 43 81 C5 ?? 01 00 00 66 83 FB 01 7C EC E8");
    uint32_t world = e.word ? img.One("83 3D ?? ?? ?? ?? 02 75 05 E8 ?? ?? ?? ?? 53 55 56 57 E8") : img.One("53 56 57 55 83 EC 08 80 3D ?? ?? ?? ?? 00 74 05 E8");
    if (!loop || !world) return false;
    e.site = loop + 2; e.clear = CallTo(img, e.site);
    e.loaded = img.U32(world + (e.word ? 2 : 9)); e.end = CallTo(img, world + (e.word ? 9 : 16));
    return CallsTo(img, world) >= 1 && img.Has(e.loaded, 4) && img.Has(e.end, 1);
}
// How wet the road is (crt.cpp mirrors in it): CWeather::WetRoads, 0 to 1, follows the weather. None where the games let no rain fall (their zones:
// tunnels, roofs, III's interiors; the camera's or the player's flags, bit 3) and not indoors (the area). In and out of it within a second.
static struct { uint32_t wet, cam, player, area; } g_wetAt;
static bool LocateWet(const Image& img)
{
    auto& w = g_wetAt; w = {};
    if (g_key == "gtasa") { w.wet = Var(img, 0xC81308, 15); w.cam = Var(img, 0xC87ABC, 3); w.player = Var(img, 0xC87AB8, 3); w.area = Var(img, 0xB72914, 50); return w.wet && w.cam && w.player && w.area; }
    for (uint32_t a : img.Find("C7 05 ?? ?? ?? ?? 00 00 80 3F"))             // 1, or stored from the change between two weathers, or 0
    {
        std::vector<uint8_t> near_ = img.At(a - 60, 200); uint32_t v = img.U32(a + 2); int kept = 0, gone = 0;
        for (size_t i = 0; i + 10 <= near_.size(); i++) { if (near_[i] == 0xD9 && near_[i + 1] == 0x1D && *(uint32_t*)&near_[i + 2] == v) kept++; if (near_[i] == 0xC7 && near_[i + 1] == 0x05 && *(uint32_t*)&near_[i + 2] == v && *(uint32_t*)&near_[i + 6] == 0) gone++; }
        if (kept < 2 || !gone) continue;
        if (w.wet) return false;
        w.wet = v;
    }
    auto zones = img.Find("A1 ?? ?? ?? ?? 83 E0 08 74 06 B0 01 C3"); if (zones.size() != 2) return false;
    w.cam = img.U32(zones[0] + 1); w.player = img.U32(zones[1] + 1); w.area = g_key == "gtavc" ? g_as.area : 0;
    return w.wet && img.Has(w.wet, 4) && img.Has(w.cam, 4) && img.Has(w.player, 4);
}
static bool g_wetKnown;

// What throws shadows (crt.cpp, cast.hlsl): the games' own sun (CTimeCycle's way to it, one of the last 16; its shadow strength follows the hour and the
// weather) and lamps (CPointLights' list of this picture: street lamps, fires, police lights; car headlights are of another kind and stay out).
// The Limit Adjuster moves that list, again when it grows, by changing its address in the game's code: so it is read from there every picture ("fld
// [esi + the list + off]" in GenerateLightsAffectingObject).
static struct { uint32_t now, sun, strength, code, count; int size, kind, off; } g_castAt; static bool g_castKnown;
static bool LocateCast(const Image& img)
{
    auto& c = g_castAt;
    if (g_key == "gta3") c = { Var(img, 0x94057C, 12), Var(img, 0x665548, 6), Var(img, 0x95CC76, 6), 0x5109A6, Var(img, 0x95CC3E, 8), 0x2C, 0x28, 0x18 };
    else if (g_key == "gtavc") c = { Var(img, 0xA0CFF8, 12), Var(img, 0x792C70, 8), Var(img, 0xA10A34, 10), 0x567480, Var(img, 0x9751B0, 8), 0x2C, 0x28, 0x18 };
    else c = { Var(img, 0xB79FD0, 12), Var(img, 0xB7CA50, 6), Var(img, 0xB7C4E8, 8), 0x6FFBFE, Var(img, 0xC3F0D0, 8), 0x30, 0x2C, 0 };
    return c.now && c.sun && c.strength && c.count && img.B(c.code) == 0xD9 && img.B(c.code + 1) == 0x86 && Var(img, img.U32(c.code + 2) - c.off, 8);
}
int ShadowLights(float (*out)[5], int most)   // [0]: the sun: the way to it, 0, strength 0..1; then the lamps: where, how far they shine, how bright
{
    if (!g_castKnown) return 0;
    auto& c = g_castAt; int i = *(int*)(uintptr_t)c.now & 15, n = 1;
    const float* s = (const float*)(uintptr_t)(c.sun + i * 12);
    float high = (s[2] - 0.03f) / 0.15f, dark = *(int16_t*)(uintptr_t)c.strength / 255.0f;   // none when it's just over the horizon or under it
    bool inside = g_wetAt.area && *(int*)(uintptr_t)g_wetAt.area != 0;
    out[0][0] = s[0]; out[0][1] = s[1]; out[0][2] = s[2]; out[0][3] = 0;
    out[0][4] = inside || !(high > 0) || !(dark > 0) ? 0 : (high < 1 ? high : 1) * (dark < 1 ? dark : 1);
    int count = *(int16_t*)(uintptr_t)c.count; const uint8_t* code = (const uint8_t*)(uintptr_t)c.code;
    if (code[0] != 0xD9 || code[1] != 0x86) count = 0;                                            // another mod's code by now: the sun alone
    uint32_t lamps; memcpy(&lamps, code + 2, 4); lamps -= c.off;
    for (int k = 0; k < count && n < most; k++)
    {
        const uint8_t* l = (const uint8_t*)(uintptr_t)(lamps + k * c.size); const float* f = (const float*)l;
        if (l[c.kind] != 0 || !(f[6] > 1)) continue;
        out[n][0] = f[0]; out[n][1] = f[1]; out[n][2] = f[2]; out[n][3] = f[6]; out[n][4] = fmaxf(f[7], fmaxf(f[8], f[9])); n++;
    }
    return n;
}
float RoadsWet()   // crt.cpp, once a picture
{
    static float now; static DWORD last;
    if (!g_wetKnown) return 0;
    float to = *(float*)(uintptr_t)g_wetAt.wet; if (!(to >= 0)) to = 0; if (to > 1) to = 1;
    if (((*(int*)(uintptr_t)g_wetAt.cam | *(int*)(uintptr_t)g_wetAt.player) & 8) || (g_wetAt.area && *(int*)(uintptr_t)g_wetAt.area != 0)) to = 0;
    DWORD t = GetTickCount(); float step = (t - last) / 1000.0f; if (step > 1) now = to; last = t;
    now = now < to ? (now + step > to ? to : now + step) : (now - step < to ? to : now - step);
    return now;
}
static const float* ModelBox(uint8_t* e)   // the size of what it is: smallest x y z, largest x y z
{
    bool sa = g_key == "gtasa"; int id = sa ? *(uint16_t*)(e + 0x22) : *(int16_t*)(e + 0x5C);
    if (id < 0 || id > 30000) return nullptr;
    uint8_t* info = ((uint8_t**)(uintptr_t)(sa ? 0xA9B0C8 : g_key == "gta3" ? 0x83D408 : 0x92D4C8))[id]; if (!info) return nullptr;
    uint8_t* col = *(uint8_t**)(info + (sa ? 0x14 : 0x1C)); if (!col) return nullptr;
    const float* b = (const float*)(col + (sa ? 0 : g_key == "gta3" ? 0x14 : 0x10));
    return b[3] > b[0] && b[4] > b[1] && b[5] > b[2] && b[4] < 60 && b[1] > -60 ? b : nullptr;
}
static bool g_modelsKnown;
// Cars and people as boxes, for their shadows (crt.cpp, cast.hlsl): where each is, how big (its model's own size), which way it points. So a car throws its whole
// shadow, also the side nobody sees and when it is outside the picture. A car: body and cabin (a van, a bus: one); a person: legs and the rest; who is dead has none.
// 12 numbers each: the middle, half the width; its right side, half the length; its up, half the height.
static bool g_real;   // the shader graphics are on (CTE_REAL)
static DWORD g_ownShadows; void ShadowsDrawn() { g_ownShadows = GetTickCount() | 1; }   // crt.cpp, every picture
static int g_pedSize, g_carSize; static uint32_t g_pedPool, g_carPool;
struct Body { float right[3], ahead[3], up[3], at[3]; };
static bool BodyOf(uint8_t* e, Body& b)
{
    const float* m = (const float*)(e + 4);
    if (g_key == "gtasa")
    {
        m = *(const float**)(e + 0x14);
        if (!m) { const float* p = (const float*)(e + 4); float h = p[3]; b = { { cosf(h), sinf(h), 0 }, { -sinf(h), cosf(h), 0 }, { 0, 0, 1 }, { p[0], p[1], p[2] } }; return true; }
    }
    memcpy(b.right, m, 12); memcpy(b.ahead, m + 4, 12); memcpy(b.up, m + 8, 12); memcpy(b.at, m + 12, 12);
    return fabsf(b.at[0]) < 20000 && fabsf(b.at[1]) < 20000;
}
static void PutBox(float* o, const Body& b, float x, float y0, float y1, float z0, float z1)
{
    float y = (y0 + y1) / 2, z = (z0 + z1) / 2;
    for (int i = 0; i < 3; i++) { o[i] = b.at[i] + b.ahead[i] * y + b.up[i] * z; o[4 + i] = b.right[i]; o[8 + i] = b.up[i]; }
    o[3] = x; o[7] = (y1 - y0) / 2; o[11] = (z1 - z0) / 2;
}
int ShadowBoxes(float (*out)[12], int most, const float* eye)   // the nearest ones within 55 m
{
    if (!g_modelsKnown || !g_pedPool || !g_carPool) return 0;
    bool sa = g_key == "gtasa"; static std::vector<std::pair<float, uint8_t*>> all; all.clear();
    for (int k = 0; k < 2; k++)
    {
        uint8_t* pool = *(uint8_t**)(uintptr_t)(k ? g_pedPool : g_carPool); if (!pool) continue;
        uint8_t* first = *(uint8_t**)pool; const uint8_t* flags = *(const uint8_t**)(pool + 4); int size = *(int*)(pool + 8);
        if (!first || !flags || size < 1 || size > 20000) continue;
        for (int i = 0; i < size; i++)
        {
            if (flags[i] & 0x80) continue;
            uint8_t* e = first + i * (k ? g_pedSize : g_carSize); Body b; if (!BodyOf(e, b)) continue;
            float d = 0; for (int j = 0; j < 3; j++) d += (b.at[j] - eye[j]) * (b.at[j] - eye[j]);
            if (d > 55 * 55.0f || !(sa ? e[0x1C] & 0x80 : e[0x52] & 4)) continue;                       // the hidden player in a cutscene
            if (k && *(float*)(e + (sa ? 0x540 : g_key == "gta3" ? 0x2C0 : 0x354)) <= 0) continue;          // lying there: the rays do that
            if (k) if (uint8_t* in = PlayerCar(e)) { const float* m = ModelBox(in); if (!m || m[3] - m[0] > 1.2f) continue; }   // in a car; on a bike he counts
            all.push_back({ k ? -d - 1 : d + 1, e });
        }
    }
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return fabsf(a.first) < fabsf(b.first); });
    int n = 0;
    for (auto& w : all)
    {
        if (n + 2 > most) break;
        Body b; BodyOf(w.second, b);
        if (w.first < 0) { if (!PlayerCar(w.second)) PutBox(out[n++], b, 0.15f, -0.12f, 0.12f, -0.92f, -0.05f); PutBox(out[n++], b, 0.22f, -0.13f, 0.13f, -0.05f, 0.78f); continue; }
        const float* m = ModelBox(w.second); if (!m) continue;
        float wide = (m[3] - m[0]) / 2, h = m[5] - m[2], len = m[4] - m[1], mid = (m[4] + m[1]) / 2;
        if (wide < 0.6f) { PutBox(out[n++], b, 0.13f, m[1] * 0.9f, m[4] * 0.9f, m[2] + 0.1f, m[2] + h * 0.7f); continue; }          // a bike; who sits on it is in it
        if (h > 2.1f) { PutBox(out[n++], b, wide * 0.96f, m[1], m[4], m[2] + 0.35f, m[5]); continue; }
        float belt = m[2] + h * 0.6f;
        PutBox(out[n++], b, wide * 0.96f, m[1], m[4], m[2] + 0.22f, belt);
        PutBox(out[n++], b, wide * 0.8f, mid - len * 0.34f, mid + len * 0.18f, belt, m[5]);
    }
    return n;
}
// What the ground is made of, for the wet roads (owner, 2027-01-01: "the grass looks like ice"): a map of 96 x 96 fields of 2 m around the camera, asked of the
// game (its line check straight down, the surface of what it meets), a few fields every picture. Grass, earth, sand and hedges don't mirror.
static uint32_t g_downLine; static uint8_t g_ground[96 * 96]; static int g_groundIs[96 * 96][3];
const uint8_t* WetGround(const float* eye)   // crt.cpp; field (x, y) of the world is at (x mod 96, y mod 96)
{
    uint8_t* ped = PlayerPed(); if (!g_downLine || !ped) return nullptr;
    Body b; if (!BodyOf(ped, b)) return nullptr;
    static std::vector<std::pair<int, int>> order; if (order.empty()) { for (int y = -48; y < 48; y++) for (int x = -48; x < 48; x++) order.push_back({ x, y }); std::sort(order.begin(), order.end(), [](auto& a, auto& c) { return a.first * a.first + a.second * a.second < c.first * c.first + c.second * c.second; }); }
    int cx = (int)floorf(eye[0] / 2), cy = (int)floorf(eye[1] / 2), asked = 0; static int tick; tick++;
    for (auto& o : order)
    {
        int x = cx + o.first, y = cy + o.second, i = ((y % 96 + 96) % 96) * 96 + (x % 96 + 96) % 96; int* is = g_groundIs[i];
        if (is[2] && is[0] == x && is[1] == y && (is[2] == 1 || tick - is[2] < 90)) continue;         // known, or asked in vain not long ago (not loaded yet)
        if (++asked > 60) break;
        bool near_ = o.first * o.first + o.second * o.second < 200;
        float from[3] = { x * 2 + 1.0f, y * 2 + 1.0f, b.at[2] + (near_ ? 4 : 12) }, to[3] = { from[0], from[1], b.at[2] - (near_ ? 15 : 40) }; alignas(16) uint8_t point[96] = {}; void* what = nullptr; bool hit;
        if (g_key == "gta3") hit = ((char (__cdecl*)(const float*, const float*, void*, void**, int, int, int, int, int, int, int))(uintptr_t)g_downLine)(from, to, point, &what, 1, 0, 0, 0, 0, 0, 0) != 0;
        else hit = ((char (__cdecl*)(const float*, const float*, void*, void**, int, int, int, int, int, int, int, int))(uintptr_t)g_downLine)(from, to, point, &what, 1, 0, 0, 0, 0, 0, 0, 0) != 0;
        is[0] = x; is[1] = y; is[2] = hit ? 1 : tick + 1;
        int s = point[g_key == "gtasa" ? 0x23 : 0x22]; bool dry;
        if (g_key == "gtasa") dry = (s >= 9 && s <= 33) || (s >= 35 && s <= 41) || (s >= 74 && s != 89 && s != 135 && s != 136 && s != 144); else dry = s == 2 || s == 4 || s == 18 || s == 19 || s == 25 || s == 26 || s == 33;
        g_ground[i] = !hit || dry ? 0 : s == (g_key == "gtasa" ? 6 : 3) ? 90 : 255;                   // gravel: a little
    }
    return g_ground;
}
// The games' own flat shadows of cars, people and poles go while ours are drawn (owner: "you should remove the original game shadows and replace them"). III, VC: the
// three functions that make them start with "no shadow strength: nothing to do"; that question now reads a number of ours. SA: its two functions and the one
// that draws people's shadows from their shape. Ours not drawn for half a second (another graphics card, a switch): the games' are back.
struct OldShadow { uint32_t at, was; int16_t now; };
static OldShadow g_old[3]; static int g_oldCount;
static bool OwnShadows() { return g_ownShadows && GetTickCount() + 1 - g_ownShadows < 500; }
static void OldShadowsFrame() { for (int i = 0; i < g_oldCount; i++) g_old[i].now = OwnShadows() ? 0 : *(int16_t*)(uintptr_t)g_old[i].was; }
static void (__cdecl* oCarShadow)(void*, int); static void __cdecl CarShadow(void* car, int kind) { if (!OwnShadows()) oCarShadow(car, kind); }
static void (__cdecl* oPedShadow)(void*, float, float, float, float, float, float); static void __cdecl PedShadow(void* p, float a, float b, float c, float d, float e, float f) { if (!OwnShadows()) oPedShadow(p, a, b, c, d, e, f); }
static void (__fastcall* oShapeShadow)(void*, void*, void*); static void __fastcall ShapeShadow(void* m, void*, void* who) { if (!OwnShadows()) oShapeShadow(m, nullptr, who); }
static uint32_t g_saOld[3];
static bool LocateOld(const Image& img)
{
    g_oldCount = 0;
    if (g_key == "gtasa") { g_saOld[0] = Fn(img, 0x70BDA0, 4); g_saOld[1] = Fn(img, 0x707B40, 2); g_saOld[2] = Fn(img, 0x706BA0, 2); return g_saOld[0] && g_saOld[1] && g_saOld[2]; }
    bool vc = g_key == "gtavc"; static const uint32_t iii[] = { 0x513835, 0x513C77, 0x513E14 }, vice[] = { 0x56D414, 0x56DC97, 0x56DFA7 };
    for (int i = 0; i < 3; i++)
    {
        uint32_t a = vc ? vice[i] : iii[i], v = img.U32(a + 3);
        if (img.B(a) != 0x66 || img.B(a + 1) != 0x83 || img.B(a + 2) != 0x3D || img.B(a + 7) != 0 || !img.Has(v, 2)) return false;
        g_old[i] = { a + 3, v, 0 };
    }
    return true;
}
static bool ApplyOld()
{
    if (g_key == "gtasa") return HookFn(g_saOld[0], (void*)&CarShadow, (void**)&oCarShadow) && HookFn(g_saOld[1], (void*)&PedShadow, (void**)&oPedShadow) && HookFn(g_saOld[2], (void*)&ShapeShadow, (void**)&oShapeShadow);
    for (int i = 0; i < 3; i++)
    {
        uint8_t now[8]; if (!Peek(g_old[i].at - 3, now, 8) || now[0] != 0x66 || now[1] != 0x83 || now[2] != 0x3D) return false;
        g_old[i].now = *(int16_t*)(uintptr_t)g_old[i].was; if (!WriteCode(g_old[i].at, Ptr32(&g_old[i].now))) return false; g_oldCount = i + 1;
    }
    return true;
}
static bool LocateBodies(const Image& img)
{
    bool sa = g_key == "gtasa", vc = g_key == "gtavc";
    g_pedPool = Var(img, sa ? 0xB74490 : vc ? 0x97F2AC : 0x8F2C60, 150); g_carPool = Var(img, sa ? 0xB74494 : vc ? 0xA0FDE4 : 0x9430DC, 150);
    g_pedSize = sa ? 0x7C4 : vc ? 0x6D8 : 0x5F0; g_carSize = sa ? 0xA18 : vc ? 0x5DC : 0x5A8;
    g_modelsKnown = Var(img, sa ? 0xA9B0C8 : vc ? 0x92D4C8 : 0x83D408, 200) != 0; g_downLine = Fn(img, sa ? 0x56BA00 : vc ? 0x4D92D0 : 0x4AF970, 20);
    return g_pedPool && g_carPool && g_modelsKnown && g_downLine;
}
// SA, shader graphics: the PC's colour filter lays orange over the city. Its strength stays (it also lights the picture), three quarters of its colour goes.
static void (__cdecl* oColourFilter)(uint32_t, uint32_t); static uint32_t g_colourFilter;
static uint32_t Greyer(uint32_t c)
{
    float r = (float)(c & 255), g = (float)((c >> 8) & 255), b = (float)((c >> 16) & 255), y = 0.30f * r + 0.59f * g + 0.11f * b;
    auto m = [&](float v) { float x = y + (v - y) * 0.25f; return (uint32_t)(x < 0 ? 0 : x > 255 ? 255 : x + 0.5f); };
    return m(r) | m(g) << 8 | m(b) << 16 | (c & 0xFF000000);
}
static void __cdecl ColourFilter(uint32_t a, uint32_t b) { oColourFilter(Greyer(a), Greyer(b)); }

// The call to Render2dStuff right after TheCamera.RenderMotionBlur in Idle: the picture is graded there, before the HUD
void CrtBeforeHud();   // crt.cpp
extern bool g_preHud;
static size_t g_underHud = (size_t)-1;
// The colours can't go under the HUD in this game (or not with another mod's code there): the end of the frame it is
bool UnderHudGone() { return g_underHud < g_tweaks.size() && g_tweaks[g_underHud].GaveUp; }
typedef void(__cdecl* VoidFn)();
static VoidFn o2d;
static void HoldFade();   // retry.inl
static void __cdecl Before2d() { CrtBeforeHud(); HoldFade(); o2d(); }

// ------------------------------------------------------------------
// Quick load: only the loading screen is seen
// ------------------------------------------------------------------
// From the start until the save is loading the frames are black (splash screens, a flash of the menu); the first frames shown
// are the loading screen's. San Andreas: its two films never open (Windows isn't asked for the film player), and the loading
// screen starts with its first picture and the bar instead of the copyright picture, which a fast disk never got past.
static DWORD g_blackSince;     // retry.inl
static bool FadeHolds();
static bool ReloadCovers();    // reload.inl
static bool g_easeIn;
bool CoverFrame()
{
    // III and VC, a new game from the main menu: no splash screen for a second (owner, 2026-12-17), black until the game is there
    if (g_menuKnown && g_key != "gtasa")
    {
        static bool was; static int page; static DWORD until;
        bool open = MenuOpen();
        if (open) page = MenuPage();
        else if (was && !PlayerPed() && page != g_menu.loadPage && !g_qlArmed) until = GetTickCount() + 4000;
        was = open;
        if (until) { if (PlayerPed() || open || (LONG)(GetTickCount() - until) >= 0) until = 0; else return true; }
    }
    if (ReloadCovers()) return g_easeIn = true;
    if (g_blackSince && !FadeHolds()) return true;
    if (!g_qlArmed) return false;
    if (!g_qlSet) return g_easeIn = true;
    return g_coverLeft-- > 0;
}
bool EaseIn() { bool was = g_easeIn; g_easeIn = false; return was; }   // crt.cpp, at the first picture after black: does it come slowly?
typedef HRESULT(WINAPI* CoCreateFn)(const GUID&, void*, DWORD, const GUID&, void**);
static CoCreateFn oCoCreate;
static HRESULT WINAPI NoFilms(const GUID& cls, void* outer, DWORD ctx, const GUID& iid, void** out)
{
    static const GUID filterGraph = { 0xE436EBB3, 0x524F, 0x11CE, { 0x9F, 0x53, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70 } };
    if (memcmp(&cls, &filterGraph, sizeof cls) == 0 && g_saState && *g_saState < 5) { if (out) *out = nullptr; return E_FAIL; }
    return oCoCreate(cls, outer, ctx, iid, out);
}
static uint32_t LocateFilms(const Image& img)
{
    uint32_t m = img.One("6A 03 6A 00 68 ?? ?? ?? ?? FF 15 ?? ?? ?? ?? 85 C0 0F 8C");
    return m && img.U32(img.U32(m + 5)) == 0xE436EBB3 ? img.U32(m + 11) : 0;
}

// ------------------------------------------------------------------
// GTA III: the keys of the map, bottom right on its page (crt.cpp draws it); the other two games have their own
// ------------------------------------------------------------------
#include "state.inl"
#include "retry.inl"
#include "reload.inl"
#include "drive.inl"
#include "traffic.inl"

const wchar_t* OverlayText()
{
    if (!MenuOpen()) return nullptr;
    int page = MenuPage();
    if (page == g_menu.mapPage && g_key == "gta3")
        return L"Move: left mouse, WASD or arrows     Zoom: wheel     Marker: right mouse or T     Back: Esc";
    return nullptr;
}

// ------------------------------------------------------------------
// Opening and leaving the pause menu: the last picture of the game stays for a moment (owner: a white flash in VC, a black one in SA)
// ------------------------------------------------------------------
// San Andreas draws two black frames while it opens the menu and loads its pictures; VC's and III's first menu frame comes before the
// blurred background. Those frames show the game's last picture instead. Leaving the menu flashed white (owner, 2026-12-18): the first
// three frames back show the picture from before the pause, which is where the game goes on.
int HoldPicture()   // crt.cpp, once a frame: 0 = the frame as drawn, 1 = the last picture (menu opening), 2 = the picture from before the pause
{
    static bool was;
    static int shown, game, back;
    if (!MenuOpen())
    {
        if (was) { was = false; back = game > 10 && PlayerPed() ? 3 : 0; }
        if (back > 0 && PlayerPed()) { back--; return 2; }
        back = 0;
        if (PlayerPed()) game++; else game = 0;
        return 0;
    }
    if (!was) { was = true; shown = 0; }
    shown++;
    return game > 10 && (shown <= (g_key == "gtasa" ? 4 : 2) || (g_wantMap && shown <= 14)) ? 1 : 0;
}
bool GameShown() { return g_menuKnown && !MenuOpen(); }
// For the frame numbers in the log: the game itself is on the screen (no menu, a player there); always, if the menu wasn't found
bool GamePlaying() { return !g_menuKnown || (!MenuOpen() && (!g_as.players || PlayerPed())); }

// ------------------------------------------------------------------
// III: the hint line bottom right in the menu doesn't blink (owner, 2026-12-17)
// ------------------------------------------------------------------
// CMenuManager::DisplayHelperText shows "left, right, wheel to adjust" for rows of one kind only, so it flashed white on and off with
// every row the mouse crossed. Number 0 (that hint) becomes 5, which draws nothing; "press Enter to apply" and the others stay.
static uint32_t g_helper;   // CMenuManager +0x10C: which text; +0x538: its alpha
static void HideHelper()
{
    int* id = (int*)(uintptr_t)g_helper;
    if (*id == 0) *id = 5;
    if (*id == 5) *(int*)(uintptr_t)(g_helper + 0x538 - 0x10C) = 300;
}

// ------------------------------------------------------------------
// When did the player appear (a game started or loaded)? The city is filled at once then (MoreCars in tweaks.cpp)
// ------------------------------------------------------------------
static void PlayerSeen()
{
    static uint8_t* last;
    uint8_t* now = PlayerPed();
    if (now && now != last) g_fillFrom = Stamp(GetTickCount());
    last = now;
}

// ------------------------------------------------------------------
// Not the same car or face twice in a row (owner, 2026-12-17)
// ------------------------------------------------------------------
// The games pick a random model for every car (CCarCtrl::ChooseModel) and walker (CPopulation::ChooseCivilianOccupation). Ours asks
// again, up to 8 times, when the answer is one of the last few that were really put on the street.
struct Recent
{
    int last[7]; int at = 0, pick = -1;
    Recent() { for (int& x : last) x = -1; }
    bool Has(int m) const { for (int x : last) if (x == m) return true; return false; }
    void Used() { if (pick >= 0) { last[at] = pick; at = (at + 1) % 7; pick = -1; } }
};
static Recent g_cars, g_walkers;
static void CarMade() { g_cars.Used(); }
static void WalkerMade() { g_walkers.Used(); }
static int (__cdecl* oCar3)(void*, void*, int*);
// III draws again whenever the model isn't loaded, and the taxi and the police car always are: with a third of the models loaded, taxis were 27 of
// 100 cars where the zone asks for 10 (traffic.cpp; owner, 2026-12-31: "mostly taxis and some police cars"). So which of the three it is, a
// taxi, the police or somebody else, is drawn first, by the zone's own numbers (out of 1000, +2.. the six kinds up to +0Ch, +0Eh police, the
// gangs up to +20h, the rest taxis), and the game is asked until it's one of those.
static int CarSort(int model, int cls) { return cls == 6 ? 1 : model == 116 ? 2 : 0; }
static int __cdecl Car3(void* zone, void* pos, int* cls)
{
    static uint32_t dice = GetTickCount() | 1; dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5;
    const short* z = (const short*)zone; int roll = (int)(dice % 1000), sort = roll >= z[16] ? 1 : roll >= z[6] && roll < z[7] ? 2 : 0, m = -1, repeats = 0;
    for (int i = 0; i < 40; i++)
    {
        m = oCar3(zone, pos, cls);
        if (CarSort(m, *cls) == sort && (sort || !g_cars.Has(m) || ++repeats >= 8)) break;
    }
    return g_cars.pick = m;
}
static int (__cdecl* oCar2)(void*, int*);
static int __cdecl Car2(void* zone, int* cls) { int m = -1; for (int i = 0; i < 8; i++) { m = oCar2(zone, cls); if (!g_cars.Has(m)) break; } return g_cars.pick = m; }
static int (__cdecl* oCar1)(int*);
// San Andreas: only an ordinary car (kinds 14..24, the zone's own groups) is asked for again, and only another ordinary one is taken: asking
// again for everything made gang, police and dealer cars far more common than the game wants (owner, 2026-12-30: "cars follow me").
static int __cdecl Car1(int* cls)
{
    auto ordinary = [](int k) { return k >= 14 && k <= 24; };
    int kind = 0, m = oCar1(&kind);
    for (int i = 0; i < 4 && m >= 0 && ordinary(kind) && g_cars.Has(m); i++)
    {
        int k2 = 0, m2 = oCar1(&k2);
        if (m2 >= 0 && ordinary(k2)) { m = m2; kind = k2; }
    }
    if (cls) *cls = kind;
    return g_cars.pick = m;
}
static int (__cdecl* oWalker)(int);
static int __cdecl Walker(int group) { int m = -1; for (int i = 0; i < 8; i++) { m = oWalker(group); if (!g_walkers.Has(m)) break; } return g_walkers.pick = m; }
// San Andreas: CPopulation::ChooseCivilianOccupation(male, female, anim group, not this model, ped stat, on foot, test used, attractor, name)
static int (__cdecl* oWalkerSa)(int, int, int, int, int, int, int, int, const char*);
static std::vector<uint32_t> g_walkerSaCalls;
static int __cdecl WalkerSa(int a, int b, int c, int d, int e, int f, int g, int h, const char* n)
{
    int m = -1;
    for (int i = 0; i < 4; i++) { m = oWalkerSa(a, b, c, d, e, f, g, h, n); if (m < 0 || !g_walkers.Has(m)) break; }
    return g_walkers.pick = m;
}
// Vice City (owner, 2026-12-18: "different people, all three games"): its ChooseCivilianOccupation is copied into each place that uses it
// (no calls to it at all), eight times "mov [gLastSelectedCivilianIndex], reg / ... / mov reg2, [slot*4 + ms_pPedGroups]" (16 models a
// group). Each of those reads becomes a call to a few bytes of ours that ask PickVc: the same model, or another of the same group that
// wasn't on the street just now. Flags and registers stay as they were.
static uint32_t g_pedGroups;
static std::vector<uint32_t> g_pickSites;
static int __cdecl PickVc(int slot)
{
    const int* t = (const int*)(uintptr_t)g_pedGroups;
    int m = t[slot];
    if (m >= 0 && g_walkers.Has(m))
    {
        int g = slot & ~15, r = rand() & 15;
        for (int k = 0; k < 16; k++) { int c = t[g + ((r + k) & 15)]; if (c >= 0 && !g_walkers.Has(c)) { m = c; break; } }
    }
    return g_walkers.pick = m;
}
static bool LocatePickVc(const Image& img)
{
    g_pickSites.clear();
    uint32_t f = img.One("89 0D ?? ?? ?? ?? 8B 04 85 ?? ?? ?? ?? 83 C4 10 5D 5E 5B C3");   // the end of ChooseCivilianOccupation itself
    if (!f) return false;
    uint32_t idx = img.U32(f + 2), table = img.U32(f + 9);
    if (!img.Has(idx, 4) || !img.Has(table, 64)) return false;
    for (size_t i = 0; i + 20 <= img.Data.size(); i++)
    {
        const uint8_t* p = &img.Data[i];
        int len = p[0] == 0xA3 ? 5 : p[0] == 0x89 && (p[1] & 0xC7) == 0x05 ? 6 : 0;   // mov [idx], eax / mov [idx], reg
        if (!len || img.U32(img.Base + (uint32_t)i + len - 4) != idx) continue;
        for (int j = len; j <= len + 8; j++)
            if (p[j] == 0x8B && (p[j + 1] & 0xC7) == 0x04 && (p[j + 2] & 0xC7) == 0x85 && img.U32(img.Base + (uint32_t)(i + j + 3)) == table)
            { g_pickSites.push_back(img.Base + (uint32_t)(i + j)); break; }
    }
    g_pedGroups = table;
    return g_pickSites.size() >= 4 && g_pickSites.size() <= 12;
}
static bool ApplyPickVc()
{
    uint8_t* cave = (uint8_t*)VirtualAlloc(nullptr, 64 * g_pickSites.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!cave) return false;
    bool ok = true;
    for (size_t n = 0; n < g_pickSites.size(); n++)
    {
        uint32_t at = g_pickSites[n];
        const uint8_t* ins = (const uint8_t*)(uintptr_t)at;
        int dest = (ins[1] >> 3) & 7, index = (ins[2] >> 3) & 7;
        if (index == 4) { ok = false; continue; }
        uint8_t* c = cave + 64 * n;
        uint32_t ca = (uint32_t)(uintptr_t)c;
        // pushfd / pushad / push [esp+index] / call PickVc / add esp,4 / mov [esp+dest], eax / popad / popfd / ret  (pushad: EDI at +0 ... EAX at +28)
        uint8_t code[] = { 0x9C, 0x60, 0xFF, 0x74, 0x24, (uint8_t)(28 - 4 * index), 0xE8, 0, 0, 0, 0, 0x83, 0xC4, 0x04, 0x89, 0x44, 0x24, (uint8_t)(28 - 4 * dest), 0x61, 0x9D, 0xC3 };
        int32_t rel = (int32_t)((uint32_t)(uintptr_t)&PickVc - (ca + 11));
        memcpy(code + 7, &rel, 4);
        memcpy(c, code, sizeof code);
        std::vector<uint8_t> w{ 0xE8 }; Add32(w, ca - (at + 5)); w.push_back(0x66); w.push_back(0x90);
        ok = WriteCode(at, w) && ok;
    }
    FlushInstructionCache(GetCurrentProcess(), cave, 64 * g_pickSites.size());
    return ok;
}

// ------------------------------------------------------------------
// Quick load: no click from the menu nobody sees (owner, 2026-12-17)
// ------------------------------------------------------------------
// III and VC start their sounds through Miles (its exports are hooked: nothing starts until the save is loaded); San Andreas reports
// menu sounds to CAudioEngine::ReportFrontendAudioEvent (0x506EA0). The loading tune is something else and stays.
static bool QuickMute() { return g_qlArmed && (!g_qlSet || !PlayerPed()); }
static void (__stdcall *oStart2d)(void*), (__stdcall *oStart3d)(void*);
static void __stdcall Start2d(void* s) { if (!QuickMute()) oStart2d(s); }
static void __stdcall Start3d(void* s) { if (!QuickMute()) oStart3d(s); }
static void (__fastcall* oMenuSound)(void*, void*, int, float, float);
// San Andreas: only until the load is asked for. Its loading tune is started through the same call while the loading screen is up, and
// muting until the player was there silenced it (owner, 2026-12-18: no music on the quick load's loading screen again, v0.20).
static void __fastcall MenuSound(void* self, void*, int event, float volume, float speed) { if (!(g_qlArmed && !g_qlSet)) oMenuSound(self, nullptr, event, volume, speed); }

// San Andreas, quick load: all the pictures (owner, 2026-12-31: "should show all of its loading pictures like VC and III do"). CLoadingScreen has six (of its
// own, drawn at random for every start) and goes on to the next every 5 seconds, which a fast disk never needs; and each change is a fade of 70 pictures
// drawn on purpose, over 2 s at 30 fps. Now they follow the bar: a sixth each, without the fade, at least 0.35 s each. Is the load done
// before the last one, the rest are shown first (1.8 s at most). NewChunkLoaded 0x590D00 (140 calls a load), DisplayPCScreen 0x590570.
struct ShowAt { uint32_t active = 0, chunks = 0, picture = 0, last = 0, clock = 0, draw = 0, fn = 0; };
static ShowAt g_show;
static void (__cdecl* oChunk)();
static int NextPicture(int now, int chunks, DWORD shown)   // chunks: with this one, of 140
{
    int due = (std::min)(6, 1 + chunks * 6 / 140);
    return now >= 1 && now < due && shown >= 350 ? now + 1 : now;
}
// The loading tune is started right before the load, and only the picture's fades keep it going (they call ServiceLoadingTune, which also starts the sound):
// without the fades it never came on (v0.32.2; owner, 2027-01-01). Now once for every part loaded and every picture drawn.
static void KeepTune() { if (g_saTuneFn && *(uint8_t*)(uintptr_t)g_show.active) ((void (__thiscall*)(void*, float))(uintptr_t)g_saTuneFn)((void*)(uintptr_t)g_saAudio, 1.0f); }
static void __cdecl Chunk()
{
    static DWORD since; DWORD t = GetTickCount();
    KeepTune();
    int& picture = *(int*)(uintptr_t)g_show.picture;
    if (*(uint8_t*)(uintptr_t)g_show.active && g_qlSet && !PlayerPed() && picture >= 1 && picture <= 6)
    {
        int chunks = *(int*)(uintptr_t)g_show.chunks + 1;
        if (!since) since = t;
        int next = NextPicture(picture, chunks, t - since);
        if (next != picture) { picture = next; since = t; }
        if (chunks >= 140)
            for (;;)
            {
                while (GetTickCount() - since < 350) { KeepTune(); ((void (__cdecl*)())(uintptr_t)g_show.draw)(); Sleep(10); }
                if (picture >= 6) break;
                picture++; since = GetTickCount();
            }
        *(float*)(uintptr_t)g_show.last = (float)((uint32_t (__cdecl*)())(uintptr_t)g_show.clock)() * 0.001f;   // the game's own 5 seconds never pass
    }
    oChunk();
}
static uint32_t LocateShow(const Image& img)
{
    uint32_t m = img.One("51 A0 ?? ?? ?? ?? 84 C0 74 7A A1 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 40 83 F9 FF A3");
    if (!m || img.B(m + 0x45) != 0xE8 || img.B(m + 0x67) != 0x3D || img.U32(m + 0x68) != 140 || img.B(m + 0x70) != 0xD8 || img.B(m + 0x86) != 0xA1 || img.B(m + 0x9F) != 0xE9) return 0;
    ShowAt s; s.fn = m; s.active = img.U32(m + 2); s.chunks = img.U32(m + 11); s.last = img.U32(m + 0x72); s.picture = img.U32(m + 0x87);
    s.clock = CallTo(img, m + 0x45); s.draw = m + 0xA4 + img.U32(m + 0xA0);
    if (s.picture != g_saSplash) return 0;
    for (uint32_t v : { s.active, s.chunks, s.last, s.picture, s.clock, s.draw }) if (!img.Has(v, 4)) return 0;
    g_show = s;
    return m;
}
static bool ShowPictures()   // the load is asked for, on the game's own thread, or later with the other changes
{
    static std::atomic<int> done{ 0 };   // 0 not yet, 1 being done, 2 in, 3 not possible
    int none = 0;
    if (done.compare_exchange_strong(none, 1)) done = (g_show.fn || (!Pristine().Data.empty() && LocateShow(Pristine()))) && HookFn(g_show.fn, (void*)&Chunk, (void**)&oChunk) ? 2 : 3;
    return done != 3;
}
// San Andreas widens the view at speed by itself; the view stays at the usual 70 degrees (CDraw::SetFOV; owner, 2026-12-18: always)
static void (__cdecl* oSetFov)(float);
static void __cdecl SetFov(float fov) { oSetFov(fov > 70.0f && fov <= 100.5f && PlayerCar(PlayerPed()) ? 70.0f : fov); }

// Vice City: the pause menu's sounds at their full volume while a scene fades (owner: quieter in the first cutscene with Sonny). The camera's
// fade lowers cSampleManager's effects fade (SampleManager +4, cDMAudio::SetEffectsFadeVol), which every sound uses, the menu's too: it is
// held at 127 while the menu is open and put back as it was when the menu closes.
static uint8_t* g_sfxFade;
static void MenuSounds(bool open)
{
    static bool held; static uint8_t was;
    if (!g_sfxFade) return;
    if (open && !held) { was = *g_sfxFade; held = true; }
    if (open) *g_sfxFade = 127;
    else if (held) { *g_sfxFade = was; held = false; }
}
static uint32_t LocateSfxFade(const Image& img)   // cSampleManager::Initialise's "mov ecx, SampleManager / push 127 / call SetEffectsFadeVolume"
{
    uint32_t found = 0;
    for (uint32_t h : img.Find("B9 ?? ?? ?? ?? 6A 7F E8"))
    {
        auto fn = img.At(CallTo(img, h + 7), 10);
        static const uint8_t set4[10] = { 0x8A, 0x44, 0x24, 0x04, 0x88, 0x41, 0x04, 0xC2, 0x04, 0x00 };   // mov al, [esp+4] / mov [ecx+4], al / ret 4
        if (fn.size() == 10 && memcmp(fn.data(), set4, 10) == 0) { if (found) return 0; found = img.U32(h + 1) + 4; }
    }
    return found && img.Has(found, 1) ? found : 0;
}

// Every frame, on the game's thread
static void PlayFrame()
{
    g_playFrames++;
    FadeBack();
    if (uint8_t* me = PlayerPed()) { WatchCar(PlayerCar(me)); WatchHand(me); }
    RetryFrame();
    ReloadFrame();
    SayAutosaved();
    if (!g_menuKnown) return;
    bool open = MenuOpen();
    g_mapWheel = open && MenuPage() == g_menu.mapPage;
    if (open) g_menuTick = GetTickCount();
    Legend(open && MenuPage() == g_menu.mapPage);
    // M: asked for again until it stays. San Andreas shows two frames "in the menu" before it sets its start page, which undid it.
    static int steady, asked;
    if (!open) { steady = 0; if (g_wantMap && ++asked > 60) { g_wantMap = false; asked = 0; } }
    else if (g_wantMap)
    {
        if (MenuPage() != g_menu.mapPage)
        {
            steady = 0;
            if (g_menu.switchPage) ((void (__thiscall*)(void*, int))(uintptr_t)g_menu.switchPage)((void*)(uintptr_t)g_menu.menu, g_menu.mapPage);
            else { *(int*)(uintptr_t)(g_menu.menu + g_menu.pageOff) = g_menu.mapPage; *(int*)(uintptr_t)(g_menu.menu + g_menu.optionOff) = 0; }
        }
        else if (++steady >= 4) { g_wantMap = false; asked = 0; }
    }
    MenuSounds(open);
    if (g_sceneMasked && !open && GetTickCount() - g_menuTick > 500 && GetTickCount() - g_heldAt > 500) MaskScene(false);
    if (g_radioHeld && (!open || MenuPage() == 3)) { if (open) { ReleaseRadio(); oMusicMode(g_music, nullptr, 0); } else if (GetTickCount() - g_menuTick > 500) ReleaseRadio(); }
    PlayerSeen();
    if (!open) CalmFrame();
    if (g_helper) HideHelper();
}

// Keys held when the window loses the focus are never seen going up by the game (Left Alt of alt-tab: the player went on walking
// slowly): their "key up" is sent then
static LPARAM g_keyDown[256];
static void KeyMessage(UINT m, WPARAM wp, LPARAM lp)
{
    if (wp > 255) return;
    if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) g_keyDown[wp] = lp | 1;
    else if (m == WM_KEYUP || m == WM_SYSKEYUP) g_keyDown[wp] = 0;
}

static float g_camMin = 0.85f;

// III/VC car camera (owner, 2026-12-18, again: "too close and tilted forward; the closest camera shows the whole car and a little more,
// lower, and the zoom never changes with speed"). CCam::Process_Cam_On_A_String calls Cam_On_A_String_Unobscured(TargetCoors, BaseDist)
// once, with the point it looks at (the car's middle + its height - 0.1 m: above the roof) and the car's size. That call goes to ours:
// (1) the point is 0.27 m higher, so the camera sits higher and the car lower in the picture, with the road in front of it in view
// (owner, 2026-12-18, v0.22: "too low and still too far; zoom in and tilt forward to see what's in front of the car", his screenshot
// cut to what he wants: the car 1.23x bigger, its roof ~0.7 m below the middle of the picture; v0.22 had it 0.45 m lower). Everything
// after it (height, collision checks, where the camera looks) works from that point. (2) The camera is always at its full distance
// (the game lets it hang anywhere between a minimum and that, so it came closer when the car slowed and fell back when it sped up),
// the closest one at least 1.4 m farther than the car's size, and every distance x 0.81 (1.23x bigger). Numbers: g_camLift, g_camNear,
// g_camCloser. (3) San Andreas's swing (v0.36.0; its numbers for cars at 0x8CC600, +40 and +44): the camera is not only pulled along, it also turns
// towards the way the car really goes, the more the faster it goes sideways. Height and distance stay the ones he tuned.
struct StringAt { uint32_t src = 0, max = 0, zoom = 0; };
static StringAt g_str;
static const float g_camLift = 0.27f, g_camNear = 1.4f, g_camCloser = 0.81f;
typedef void(__fastcall* StringFn)(uint8_t*, void*, float*, float);
static StringFn oString;
static float Around(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
static float Swing(float lookX, float lookY, float vx, float vy, float step)   // how far the camera turns in this step; look: where it looks, level, length 1
{
    if (vx * vx + vy * vy < 0.02f * 0.02f || !(step > 0 && step < 5)) return 0;
    float along = vx * lookX + vy * lookY, sx = vx - along * lookX, sy = vy - along * lookY, most = 0.05f * step;
    float turn = (std::min)(1.0f, 0.075f * step * sqrtf(sx * sx + sy * sy)) * Around(atan2f(vy, vx) - atan2f(lookY, lookX));
    return (std::max)(-most, (std::min)(most, turn));
}

// III and VC: looking around with the mouse in a car (owner, 2027-01-01; San Andreas has it). The games have no such thing: the mouse did nothing in a car.
// CCam::Process_Cam_On_A_String (III 0x45C090, VC 0x47FE8C) runs as always, from its own place of the last picture; then, while he looks around, the camera
// goes on a ball around the same point at the same distance, by the mouse's movement at the games' own on-foot speed. 1.2 s after the last movement, and once
// the car moves, it eases back behind the car. Walls and the ground: the game's own line check (CWorld::ProcessLineOfSight). Looking back or aside with the
// keys ends it. With the games' mouse steering on, the mouse steers and doesn't look. Boats have a camera of their own and stay as they are.
struct LookAt { uint32_t call = 0, mouse = 0, sensX = 0, sensY = 0, line = 0; int src = 0, front = 0, up = 0, point = 0, fov = 0, entity = 0; };
static LookAt g_look;
struct Looks2 { bool on = false; float yaw = 0, pitch = 0, far_ = 0, own[3] = {}; uint8_t* cam = nullptr; DWORD moved = 0, at = 0; };
static Looks2 g_looks;
static void (__fastcall* oCarCam)(uint8_t*, void*, const float*, float, float, float);
static bool LineHits(const float* from, const float* to, float* hit)
{
    alignas(16) float point[24] = {}; void* what = nullptr; bool any;
    if (g_key == "gtavc") any = ((char (__cdecl*)(const float*, const float*, float*, void**, int, int, int, int, int, int, int, int))(uintptr_t)g_look.line)(from, to, point, &what, 1, 0, 0, 1, 0, 0, 1, 0) != 0;
    else any = ((char (__cdecl*)(const float*, const float*, float*, void**, int, int, int, int, int, int, int))(uintptr_t)g_look.line)(from, to, point, &what, 1, 0, 0, 1, 0, 0, 1) != 0;
    if (any) memcpy(hit, point, 12);
    return any;
}
static void LookAround(uint8_t* cam, float mx, float my, bool keys, bool moves, DWORD now)
{
    Looks2& l = g_looks;
    float *src = (float*)(cam + g_look.src), *front = (float*)(cam + g_look.front), *up = (float*)(cam + g_look.up); const float* point = (const float*)(cam + g_look.point);
    float to[3] = { point[0] - src[0], point[1] - src[1], point[2] - src[2] }, full = sqrtf(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    memcpy(l.own, src, 12); l.cam = cam;
    float past = l.at ? (now - l.at) / 1000.0f : 1; l.at = Stamp(now);
    if (keys || !(full > 0.5f && full < 80)) { l.on = false; return; }
    float yaw = atan2f(to[1], to[0]), pitch = asinf((std::max)(-1.0f, (std::min)(1.0f, to[2] / full)));
    if (past > 0.5f) l.on = false;                                                           // another camera, a menu, another car
    if (fabsf(mx) + fabsf(my) >= (l.on ? 0.5f : 2.0f)) { if (!l.on) { l.on = true; l.yaw = yaw; l.pitch = pitch; l.far_ = full; } l.moved = now; }
    if (!l.on) return;
    float turn = *(float*)(cam + g_look.fov) / 80;
    l.yaw = Around(l.yaw - 2.5f * mx * *(float*)(uintptr_t)g_look.sensX * turn);
    l.pitch = (std::max)(-1.2f, (std::min)(0.3f, l.pitch + 4.0f * my * *(float*)(uintptr_t)g_look.sensY * turn));
    if (now - l.moved > 1200 && moves)
    {
        float k = 1 - expf(-(std::min)(past, 0.1f) * 3), a = Around(yaw - l.yaw), b = pitch - l.pitch;
        l.yaw = Around(l.yaw + a * k); l.pitch += b * k;
        if (fabsf(a) < 0.01f && fabsf(b) < 0.01f) { l.on = false; return; }
    }
    float c = cosf(l.pitch), way[3] = { cosf(l.yaw) * c, sinf(l.yaw) * c, sinf(l.pitch) }, free_ = full, end[3], hit[3];
    for (int i = 0; i < 3; i++) end[i] = point[i] - way[i] * full;
    if (LineHits(point, end, hit)) { float d = 0; for (int i = 0; i < 3; i++) d += (hit[i] - point[i]) * (hit[i] - point[i]); free_ = (std::max)(0.8f, sqrtf(d) - 0.3f); }
    l.far_ = free_ < l.far_ ? free_ : l.far_ + (free_ - l.far_) * (1 - expf(-(std::min)(past, 0.1f) * 5));   // in at once, out again slowly
    for (int i = 0; i < 3; i++) { src[i] = point[i] - way[i] * l.far_; front[i] = way[i]; }
    float side = sqrtf(way[0] * way[0] + way[1] * way[1]);
    up[0] = -way[2] * way[0] / side; up[1] = -way[2] * way[1] / side; up[2] = side;          // straight up as far as it can be
}
// San Andreas's car camera (owner, 2027-01-01: "the camera views in the car still dont match san andreas"), from his gta_sa.exe's own numbers (a set of 15 for
// cars, one for bikes, at 0x8CC600; the steps -1 / 1 / 6 m at 0x8CC3E0, 0x8CC3F8, 0x8CC40C; their angles at 0x8CC41C). It looks at a point (the car's height x 1.3 - 0.4) over its
// middle (III and VC: a metre higher, so the car hung off the bottom edge), from the car's length + 1 m + the step + that height behind, hardly above it.
// Behind the car it hangs on a string longer than itself, turns towards where the car really goes (Swing), and comes to rest softly.
struct SaCam { float back[3] = {}, yaw = 0, pitch = 0, turn = 0, zoom = 0, dist = 0; bool on = false; uint8_t* cam = nullptr; DWORD at = 0; };
static SaCam g_sac;
static void SaCarCam(SaCam& c, const float* pos, const float* ahead, const float* speed, float minY, float maxZ, int step_, bool bike, float step, float* src, float* point)
{
    static const float zooms[2][3] = { { -1, 1, 6 }, { -0.2f, 1.4f, 6 } }, angles[2][3] = { { 0.08f, 0.07f, 0.055f }, { 0.08f, 0.08f, 0.05f } };
    float lift = bike ? maxZ * 1.1f - 0.1f : maxZ * 1.3f - 0.4f, wanted = zooms[bike][step_]; if (lift < 0) lift = 0;
    if (!c.on) c.zoom = wanted; else c.zoom += (wanted - c.zoom) * (1 - powf(0.85f, step));
    float dist = c.zoom + 1 + 2 * fabsf(minY) + lift, tilt = angles[bike][step_] + 0.3f / dist * lift;
    float least = (bike ? 11.0f : 15.0f) * (step_ == 0 ? 0.65f : 1), string = (std::max)(dist, least);
    float to[3] = { pos[0], pos[1], pos[2] + lift };
    if (!c.on)
    {
        c.yaw = atan2f(ahead[1], ahead[0]); c.pitch = -tilt; c.turn = 0; c.on = true;
        c.back[0] = to[0] - cosf(c.yaw) * string; c.back[1] = to[1] - sinf(c.yaw) * string; c.back[2] = to[2];
    }
    float f[3] = { to[0] - c.back[0], to[1] - c.back[1], to[2] - c.back[2] }, n = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]); if (n < 0.01f) n = 0.01f;
    for (float& x : f) x /= n;
    float flat = sqrtf(f[0] * f[0] + f[1] * f[1]), yaw = atan2f(f[1], f[0]) + (flat > 0.01f ? Swing(f[0] / flat, f[1] / flat, speed[0], speed[1], step) : 0);
    float keep = powf(0.85f, step), want = Around(yaw - c.yaw) / (std::max)(step, 1.0f); want = (std::max)(-0.2f, (std::min)(0.2f, want));
    c.turn = want * (1 - keep) + c.turn * keep; c.yaw = Around(c.yaw + c.turn * step);
    float pitch = asinf((std::max)(-1.0f, (std::min)(1.0f, f[2]))) - tilt; pitch = (std::max)(-1.55f, (std::min)(0.785f, pitch));
    c.pitch += (std::max)(-step, (std::min)(step, (1 - powf(0.5f, step)) * (pitch - c.pitch)));
    float hang = c.pitch + tilt;                                                   // the string itself, without the camera's own angle
    c.back[0] = to[0] - cosf(c.yaw) * cosf(hang) * string; c.back[1] = to[1] - sinf(c.yaw) * cosf(hang) * string; c.back[2] = to[2] - sinf(hang) * string;
    for (int i = 0; i < 3; i++) point[i] = to[i];
    src[0] = to[0] - cosf(c.yaw) * cosf(c.pitch) * dist; src[1] = to[1] - sinf(c.yaw) * cosf(c.pitch) * dist; src[2] = to[2] - sinf(c.pitch) * dist;
    c.dist = dist;
}
static void __fastcall OnCarCam(uint8_t* cam, void*, const float* target, float a, float b, float c)
{
    Looks2& l = g_looks; DWORD now = GetTickCount(); bool anew = cam[0x0A] != 0;       // "start anew"
    if (l.on && l.cam == cam && !anew && now - l.at < 500) memcpy(cam + g_look.src, l.own, 12);
    oCarCam(cam, nullptr, target, a, b, c);
    uint8_t* car = PlayerCar(PlayerPed()); const uint8_t* pad = Pad0(); const short* s = (const short*)pad;
    bool mine = car && *(uint8_t**)(cam + g_look.entity) == car && pad; if (!mine) { l.on = false; g_sac.on = false; return; }
    bool aside = s[5] || s[7] || s[19];                                                // 5, 7: left and right shoulder 2 = look aside; 19: look back
    int kind = CarKind(car), model = *(int16_t*)(car + 0x5C); bool vc = g_key == "gtavc";
    static const int fly3[] = { 125, 126, 131 }, flyVc[] = { 155, 165, 171, 177, 190, 194, 195, 199, 217, 218, 227, 231 };   // planes, helicopters, toys: the game's own
    bool flies = kind == 3 || kind == 4; if (vc) { for (int m : flyVc) flies |= m == model; } else for (int m : fly3) flies |= m == model;
    const float* box = g_modelsKnown && g_str.zoom && (kind == 0 || kind == 5) && !flies ? ModelBox(car) : nullptr;
    float view = box ? *(float*)(uintptr_t)(g_str.zoom - 8) : 0;                       // 1, 2, 3: which of the three
    if (box && view > 0.5f && view < 3.5f)
    {
        SaCam& k = g_sac; static uint8_t* last; if (anew || k.cam != cam || last != car || now - k.at > 500 || aside) k.on = false;
        float step = g_dr.step ? *(float*)(uintptr_t)g_dr.step : 1.67f; if (!(step > 0.01f)) step = 0.01f; if (step > 5) step = 5;
        const float* m = (const float*)(car + 4); float *src = (float*)(cam + g_look.src), *front = (float*)(cam + g_look.front), *up = (float*)(cam + g_look.up), *point = (float*)(cam + g_look.point), hit[3];
        SaCarCam(k, m + 12, m + 4, (const float*)(car + SpeedOff()), box[1], box[5], (int)(view + 0.5f) - 1, kind == 5, step, src, point);
        k.cam = cam; k.at = now; last = car;
        *(float*)(cam + g_str.max) = k.dist;
        if (LineHits(point, src, hit))                                                 // a wall or the ground in between
        {
            float d = 0; for (int i = 0; i < 3; i++) d += (hit[i] - point[i]) * (hit[i] - point[i]); d = (std::max)(0.8f, sqrtf(d) - 0.3f) / k.dist;
            if (d < 1) for (int i = 0; i < 3; i++) src[i] = point[i] + (src[i] - point[i]) * d;
        }
        float n = 0; for (int i = 0; i < 3; i++) { front[i] = point[i] - src[i]; n += front[i] * front[i]; } n = sqrtf(n); for (int i = 0; i < 3; i++) front[i] /= n;
        float side = sqrtf(front[0] * front[0] + front[1] * front[1]); if (side < 0.01f) side = 0.01f;
        up[0] = -front[2] * front[0] / side; up[1] = -front[2] * front[1] / side; up[2] = side;
    }
    else g_sac.on = false;
    if (g_mouseSteerOff && !*(uint8_t*)(uintptr_t)g_mouseSteerOff) { l.on = false; return; }
    bool held = g_aim.off == 0xDF ? pad[0xDF] != 0 : *(const short*)(pad + g_aim.off) != 0; const float* mouse = (const float*)(uintptr_t)g_look.mouse;
    LookAround(cam, held ? 0 : mouse[0], held ? 0 : mouse[1], aside, CarSpeed(car) > 0.04f, now);
}
static bool LocateLook(const Image& img)
{
    bool vc = g_key == "gtavc"; LookAt k;
    if (!g_aim.target && !LocateAim(img)) return false;
    uint32_t fn = vc ? 0x47FE8C : 0x45C090, m = img.One(vc ? "A1 ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? 89 44 24 64 89 54 24 60" : "A1 ?? ?? ?? ?? 8B 15 ?? ?? ?? ?? 89 44 24 58 89 54 24 54");
    auto head = img.At(fn, 8); static const uint8_t iii[] = { 0x53, 0x56, 0x89, 0xCB, 0x57, 0x83, 0xEC, 0x38 }, vice[] = { 0x53, 0x56, 0x89, 0xCB, 0x57, 0x55, 0x81, 0xEC };
    if (!m || head.size() != 8 || memcmp(head.data(), vc ? vice : iii, 8)) return false;
    for (size_t i = 0; i + 5 <= img.Data.size(); i++) if (img.Data[i] == 0xE8 && CallTo(img, img.Base + (uint32_t)i) == fn) { if (k.call) return false; k.call = img.Base + (uint32_t)i; }
    k.mouse = img.U32(m + 7); if (img.U32(m + 1) != k.mouse + 4) return false;
    for (uint32_t a = m; a < m + 0x180; a++)
        if (img.B(a) == 0xD9 && img.B(a + 1) == 0x05 && img.B(a + 6) == 0xD8 && img.B(a + 7) == 0x4C && img.B(a + 8) == 0x24)
        { if (img.B(a + 9) == 0x14 && !k.sensX) k.sensX = img.U32(a + 2); else if (img.B(a + 9) == 0x18 && !k.sensY) k.sensY = img.U32(a + 2); }
    k.line = Fn(img, vc ? 0x4D92D0 : 0x4AF970, 20);
    k.front = vc ? 0x168 : 0x140; k.src = k.front + 12; k.up = k.front + 36; k.point = vc ? 0x120 : 0xF8; k.fov = vc ? 0xB4 : 0xB0; k.entity = vc ? 0x1B0 : 0x188;
    if (!k.call || !k.sensX || !k.sensY || !k.line) return false;
    for (uint32_t v : { k.mouse, k.sensX, k.sensY }) if (!img.Has(v, 8)) return false;
    g_look = k;
    g_modelsKnown = Var(img, vc ? 0x92D4C8 : 0x83D408, 200) != 0;
    return true;
}
static void __fastcall OnString(uint8_t* cam, void* edx, float* target, float baseDist)
{
    target[2] += g_camLift;
    oString(cam, edx, target, baseDist);
    float* src = (float*)(cam + g_str.src);
    float* max = (float*)(cam + g_str.max);
    float zoom = *(float*)(uintptr_t)g_str.zoom;
    if (zoom < g_camNear) *max += g_camNear - zoom;
    *max *= g_camCloser;
    float dx = src[0] - target[0], dy = src[1] - target[1], len = sqrtf(dx * dx + dy * dy);
    if (!(len > 0.001f && *max > 1.0f && *max < 60.0f)) return;
    dx /= len; dy /= len;
    if (uint8_t* car = PlayerCar(PlayerPed()))
    {
        const float* v = (const float*)(car + SpeedOff()); float turn = Swing(-dx, -dy, v[0], v[1], g_dr.step ? *(float*)(uintptr_t)g_dr.step : 1.67f), c = cosf(turn), s = sinf(turn), x = dx * c - dy * s;
        dy = dx * s + dy * c; dx = x;
    }
    src[0] = target[0] + dx * *max; src[1] = target[1] + dy * *max;
}
// The call, and the offsets read out of the function itself: III fld [0.1] / fadd st5 / fadd [CarZoomValueSmooth] / fstp [ebp+CA_MAX]
// then "fld [ebp+Source.z]" (Source.x = Source.z - 8)
static uint32_t LocateString(const Image& img, bool vc)
{
    uint32_t f = vc ? img.One("53 56 57 55 89 CD 83 EC 30 8B 85 ?? ?? 00 00 8B 5C 24 44 0F BF 50 5C D9 44 24 48")
                    : img.One("53 56 57 55 83 EC 30 89 CD D9 44 24 48 D9 EE D9 EE D9 EE D9 EE D9 05");
    if (!f) return 0;
    uint32_t z = img.One(vc ? "D9 05 ?? ?? ?? ?? D8 C5 D8 05 ?? ?? ?? ?? D8 C4 D9 9D ?? ?? 00 00 C7 85" : "D9 05 ?? ?? ?? ?? D8 C5 D8 05 ?? ?? ?? ?? 8B 5C 24 44 D9 9D ?? ?? 00 00 C7 85");
    if (!z || z < f || z > f + 0x80) return 0;
    StringAt a;
    a.zoom = img.U32(z + 10);
    a.max = img.U32(z + (vc ? 18 : 20));
    uint32_t s = img.One(vc ? "D9 43 08 DD DB D9 85 ?? ?? 00 00 D8 E3" : "D9 43 08 DD DB D9 85 ?? ?? 00 00 D8 E3");
    if (!s || s < z || s > z + 0x100) return 0;
    a.src = img.U32(s + 7) - 8;
    if (a.max < 0x80 || a.max > 0x200 || a.src < 0x100 || a.src > 0x200 || !img.Has(a.zoom, 4)) return 0;
    uint32_t site = 0;
    for (size_t i = 0; i + 5 <= img.Data.size(); i++)
        if (img.Data[i] == 0xE8 && CallTo(img, img.Base + (uint32_t)i) == f) { if (site) return 0; site = img.Base + (uint32_t)i; }
    if (!site) return 0;
    g_str = a;
    return site;
}

// ------------------------------------------------------------------
// III and Vice City: cars and people are made far away (City life Lively / Metropolis; owner, 2026-12-30: "no sudden car spawns, no ghost cars")
// ------------------------------------------------------------------
// A car made in view fades in from nothing 110 to 130 m away x GenerationDistMultiplier (parts first, then a see-through car), and small cars
// are drawn at any distance, so every one was seen. Making, the "too close in view" check, removing in view and the drawing distances of cars
// all read that one multiplier: they now read ours, twice as big (made at 220 to 260 m, gone past 260 m), so they always agree (moving only one
// of them emptied the city in v0.17.9). Full-detail cars to 100 m x ours (was 70, big ones 60). Out of view: made at 65 m (was 40), kept to
// 130 m, so the same number of cars isn't spread behind the camera. People: made and kept 1.5x farther.
static float g_carFar = 2.0f, g_pedFar = 1.5f, g_carSide = 65.0f, g_carKeep = 130.0f, g_carFull = 100.0f;
static uint32_t g_farSrc, g_farJump, g_farReach;
static std::vector<uint8_t> g_farJumpWas;
static std::vector<std::pair<uint32_t, const float*>> g_farMult, g_farOwn;   // operands that read the multiplier; operands with a constant
static float g_carOut = 100.0f;
static int g_carsShown;                                                      // the random cars as the game's "at most" check sees them
static void FarKeep()
{
    float v = 0;
    if (!g_farBusy && Peek(g_farSrc, &v, 4) && v > 0.05f && v < 20.0f) { g_carFar = v * 2.0f; g_pedFar = v * 1.5f; }
    if (g_numCars) { int n = 0; Peek(g_numCars, &n, 4); g_carsShown = n > 50 ? n - 50 : 0; }
}
// Two more checks throw a new car away, both fixed distances (v0.24.0 missed them: not one car was made, owner: "ghost town"): no more than
// 160 m from the player by road (III 0x42C8C0, VC 0x437A40), and out of view no more than 50 m (VC 40 m). A far spot is always reachable now
// (the check is only there so cars aren't wasted on roads that lead nowhere); the second one is 100 m.
static bool (__fastcall* oReach)(void*, void*, float, float, float, int, float, float, float);
static bool __fastcall Reach(void* paths, void* edx, float ax, float ay, float az, int kind, float bx, float by, float bz)
{
    float x = ax - bx, y = ay - by;
    if (x * x + y * y > 90.0f * 90.0f) return true;
    return oReach(paths, edx, ax, ay, az, kind, bx, by, bz);
}
static bool LocateFar(const Image& p)
{
    bool vc = g_key == "gtavc";
    g_farMult.clear(); g_farOwn.clear();
    uint32_t call = p.One("E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 25 00 F0 FF FF");
    uint32_t gone = p.One(vc ? "39 C2 73 0E D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? EB 06 D9 05"
                             : "8A 83 ?? ?? 00 00 24 01 75 0D 8A 83 ?? ?? 00 00 C0 E8 03 24 01 74 0F D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? EB 07 90 D9 05");
    if (!call || !gone) return false;
    uint32_t make = call + 5 + p.U32(call + 1), src = p.U32(gone + (vc ? 12 : 31));
    if (!p.Has(make, 0x1E00) || !p.Has(src, 4)) return false;
    int sides = 0;
    for (uint32_t a = make + 2; a < make + 0x1E00; a++)
    {
        uint8_t b0 = p.B(a - 2), b1 = p.B(a - 1);
        if (p.U32(a) == src && ((b0 == 0xD8 && b1 == 0x0D) || (b0 == 0xD9 && b1 == 0x05))) g_farMult.push_back({ a, &g_carFar });
        else if (b0 == 0xD9 && b1 == 0x05 && p.F32(p.U32(a)) == 40.0f) { g_farOwn.push_back({ a, &g_carSide }); sides++; }
    }
    if (g_farMult.size() != 8 || !sides) return false;
    uint32_t reach = 0, out = 0;
    for (uint32_t m : p.Find("6A 00 FF B4 24 ?? ?? 00 00 FF B4 24 ?? ?? 00 00 FF B4 24 ?? ?? 00 00 E8 ?? ?? ?? ?? 84 C0 0F 84"))
        if (m > make && m < make + 0x1E00) { if (reach) return false; reach = m + 23; }
    for (uint32_t m : p.Find(vc ? "D9 05 ?? ?? ?? ?? D8 CA D8 DB DF E0 80 E4 05 80 FC 01 75 27 80 7C 24" : "D8 1D ?? ?? ?? ?? DF E0 F6 C4 45 75 1D 85 DB 0F 84"))
        if (m > make && m < make + 0x2100 && p.F32(p.U32(m + 2)) == (vc ? 40.0f : 50.0f)) { if (out) return false; out = m + 2; }
    if (!reach || !out) return false;
    g_farReach = reach;
    // (VC's is a "fld [40.0]" as well, taken for a side distance above)
    g_farOwn.erase(std::remove_if(g_farOwn.begin(), g_farOwn.end(), [&](const std::pair<uint32_t, const float*>& o) { return o.first == out; }), g_farOwn.end());
    g_farOwn.push_back({ out, &g_carOut });
    g_farMult.push_back({ gone + (vc ? 12u : 31u), &g_carFar });
    g_farOwn.push_back({ gone + (vc ? 20u : 40u), &g_carKeep });
    g_farJump = gone + (vc ? 2 : 21); g_farJumpWas = p.At(g_farJump, 2);
    uint32_t draw = 0;
    for (uint32_t m : p.Find("D9 05 ?? ?? ?? ?? DD D9 D9 05 ?? ?? ?? ?? D8 C9 DD DA D9 C1 D8 C8 D9 1D"))
        if (p.U32(m + 2) == src) { if (draw) return false; draw = m; }
    if (!draw || p.F32(p.U32(draw + 10)) != 70.0f || p.F32(p.U32(draw + 70)) != 60.0f) return false;
    g_farMult.push_back({ draw + 2, &g_carFar });
    g_farOwn.push_back({ draw + 10, &g_carFull }); g_farOwn.push_back({ draw + 70, &g_carFull });
    std::vector<uint32_t> peds;
    if (vc)
    {
        uint32_t a = p.One("D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? D8 4C 24 3C D8 5C 24 34"), b = p.One("D9 05 ?? ?? ?? ?? D8 4C 24 40 D8 0D ?? ?? ?? ?? D8 5C 24 34");
        uint32_t c = p.One("D9 05 ?? ?? ?? ?? D8 C9 D8 4C 24 0C 50 D9 1C 24 D9 05 ?? ?? ?? ?? D8 C9");
        if (!a || !b || !c) return false;
        peds = { a + 8, b + 12, c - 6 };
    }
    else
    {
        uint32_t a = p.One("E8 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DE C9 D8 5C 24 ?? DF E0 80 E4 05 80 FC 01 0F 84");
        uint32_t c = p.One("E8 ?? ?? ?? ?? D9 05 ?? ?? ?? ?? D8 0D ?? ?? ?? ?? DE C9 D9 5C 24 08 E8 ?? ?? ?? ?? D9 05");
        if (!a || !c) return false;
        peds = { a + 13, a + 63, c + 13, c + 36 };
    }
    for (uint32_t a : peds) g_farMult.push_back({ a, &g_pedFar });
    for (auto& m : g_farMult) if (p.U32(m.first) != src) return false;
    g_farSrc = src;
    return true;
}
static bool ApplyFar()
{
    // all or nothing: they only work together
    for (auto& m : g_farMult) { uint32_t now = 0; if (!Peek(m.first, &now, 4) || now != g_farSrc) { Log("Cars from far away: 0x%X was changed by another mod", m.first); return false; } }
    uint8_t* reach = (uint8_t*)(uintptr_t)g_farReach;
    if (reach[0] != 0xE8) { Log("Cars from far away: 0x%X was changed by another mod", g_farReach); return false; }
    oReach = (decltype(oReach))(uintptr_t)(g_farReach + 5 + *(int32_t*)(reach + 1));
    FarKeep();
    std::vector<uint8_t> call; AddRel(call, g_farReach, (uint32_t)(uintptr_t)&Reach);
    bool ok = WriteCode(g_farReach + 1, call);
    for (auto& m : g_farMult) ok = WriteCode(m.first, Ptr32(m.second)) && ok;
    for (auto& m : g_farOwn) ok = WriteCode(m.first, Ptr32(m.second)) && ok;
    ok = WriteCode(g_farJump, g_farJumpWas) && ok;   // "out of view" has its own radius again (ours)
    // Room for more cars at the greater distance: the game's check (at most 120 random cars, one byte) sees 50 fewer
    if (g_cityLife >= 2 && g_numCars && g_carCapAt)
    {
        uint32_t now = 0;
        if (Peek(g_carCapAt - 4, &now, 4) && now == g_numCars) WriteCode(g_carCapAt - 4, Ptr32(&g_carsShown));
    }
    g_genDist = (uint32_t)(uintptr_t)&g_carFar;
    g_farOn = ok;
    return ok;
}

// ------------------------------------------------------------------
// III and Vice City: lamps light the player's car softly (owner, 2026-12-30: "lights flicker too much")
// ------------------------------------------------------------------
// CPointLights::GenerateLightsAffectingObject (III 0x510960, VC 0x567440) lights a car with every lamp near it, one after the other
// (AddAnExtraDirectionalLight), all or nothing at each lamp's edge: at speed the paint jumped between dark, green and blue within a frame or
// two. The lamps are added up into one light that follows them over about 0.3 s: for the player's car, and since v0.24.4 for every car and
// person (a taxi went from yellow to red in one frame, owner's video, 2026-12-30). Which one it is, the function isn't told, only a place:
// its callers (the lighting set up for a car, a person, an object) have it in a register, kept here on the way in.
static float (__cdecl* oLightsOn)(float*);
static void (__cdecl* oLamp)(void*, float, float, float, float, float, float);
static uint32_t g_lampWorld;
static struct { bool on; float dir[3], rgb[3]; } g_lamps;
struct Soft { uint8_t* car; LONGLONG at; float dir[3], rgb[3], dark; };
static std::unordered_map<uint8_t*, Soft> g_softs;
static float* g_lightsAt;            // the place in the matrix of whatever is about to be lit (entity + 0x34)
static std::vector<uint32_t> g_lightsCalls;
static void __cdecl Lamp(void* world, float x, float y, float z, float r, float g, float b)
{
    if (!g_lamps.on) { oLamp(world, x, y, z, r, g, b); return; }
    float w = r + g + b;
    g_lamps.dir[0] += x * w; g_lamps.dir[1] += y * w; g_lamps.dir[2] += z * w;
    g_lamps.rgb[0] += r; g_lamps.rgb[1] += g; g_lamps.rgb[2] += b;
}
static float SoftLights(Soft& soft, uint8_t* car, float dark, float seconds, bool& lit)
{
    // A few lamps together are several times full brightness, which the screen can't show: faded from there, the paint stayed bright and then
    // dropped within three frames (owner's video, 2026-12-30, 0:38). So full brightness is where the fade starts.
    float top = fmaxf(g_lamps.rgb[0], fmaxf(g_lamps.rgb[1], g_lamps.rgb[2]));
    if (top > 1.0f) for (float& c : g_lamps.rgb) c /= top;
    float n = sqrtf(g_lamps.dir[0] * g_lamps.dir[0] + g_lamps.dir[1] * g_lamps.dir[1] + g_lamps.dir[2] * g_lamps.dir[2]);
    if (n > 1.0f) for (float& c : g_lamps.dir) c /= n;
    float k = car != soft.car || seconds > 0.5f || seconds < 0 ? 1.0f : 1.0f - expf(-seconds / 0.3f);
    soft.car = car;
    for (int i = 0; i < 3; i++) { soft.dir[i] += (g_lamps.dir[i] - soft.dir[i]) * k; soft.rgb[i] += (g_lamps.rgb[i] - soft.rgb[i]) * k; }
    soft.dark += (dark - soft.dark) * k;
    lit = soft.rgb[0] + soft.rgb[1] + soft.rgb[2] > 0.01f;
    return soft.dark;
}
static float __cdecl LightsOn(float* pos)
{
    uint8_t* car = PlayerCar(PlayerPed());
    float* at = g_lightsAt; g_lightsAt = nullptr;
    if (at) { uint8_t* e = (uint8_t*)at - 0x34; int kind = e[0x50] & 7; car = kind == 2 || kind == 3 ? e : nullptr; }   // a car or a person
    else at = car ? (float*)(car + 0x34) : nullptr;
    if (!car || fabsf(at[0] - pos[0]) + fabsf(at[1] - pos[1]) + fabsf(at[2] - pos[2]) > 0.01f) return oLightsOn(pos);
    memset(&g_lamps, 0, sizeof g_lamps);
    g_lamps.on = true;
    float dark = oLightsOn(pos);
    g_lamps.on = false;
    LARGE_INTEGER now, f; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&f);
    if (g_softs.size() > 600) for (auto i = g_softs.begin(); i != g_softs.end();) i = now.QuadPart - i->second.at > f.QuadPart ? g_softs.erase(i) : std::next(i);
    Soft& soft = g_softs[car];
    float seconds = (float)((double)(now.QuadPart - soft.at) / (double)f.QuadPart);
    soft.at = now.QuadPart;
    bool lit;
    dark = SoftLights(soft, car, dark, seconds, lit);
    void* world = *(void**)(uintptr_t)g_lampWorld;
    const float* d = soft.dir; float n = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (lit && world && n > 1e-4f) oLamp(world, d[0] / n, d[1] / n, d[2] / n, soft.rgb[0], soft.rgb[1], soft.rgb[2]);
    return dark;
}
static uint32_t g_lightsFn, g_lampFn;
static bool LocateLamps(const Image& p)
{
    g_lightsFn = g_lampFn = 0;
    uint32_t add = 0;   // the end of the loop over the lamps: "mov eax, [Scene.world] / push eax / fstp st / call AddAnExtraDirectionalLight / add esp, 1Ch / inc"
    for (uint32_t m : p.Find("A1 ?? ?? ?? ?? 50 DD D8 E8 ?? ?? ?? ?? 83 C4 1C")) { if (add) return false; add = m; }
    if (!add) return false;
    for (uint32_t a = add; a > add - 0x300; a--)
        if (p.B(a) == 0xD9 && p.B(a + 1) == 0x05 && p.F32(p.U32(a + 2)) == 1.0f && p.B(a + 6) == 0x53 && (a & 15) == 0) { g_lightsFn = a; break; }
    g_lampWorld = p.U32(add + 1); g_lampFn = CallTo(p, add + 8);
    // the callers: "lea esi, [entity's place] / movsd x3 / lea eax, [copy] / push eax / call" (III: ebp, VC: ebx)
    g_lightsCalls.clear();
    for (uint32_t m : p.Find(g_key == "gta3" ? "8D 75 00 A5 A5 A5 8D 44 24 04 50 E8" : "8D 33 A5 A5 A5 8D 44 24 04 50 E8"))
        if (CallTo(p, m + (g_key == "gta3" ? 11 : 10)) == g_lightsFn) g_lightsCalls.push_back(m + (g_key == "gta3" ? 11 : 10));
    return g_lightsFn && p.Has(g_lampFn, 16) && p.Has(g_lampWorld, 4) && CallsTo(p, g_lightsFn) >= 2;
}
// Every caller leaves the place of what it lights in g_lightsAt; without that (another mod's code there) only the player's car is lit softly
static bool ApplyLamps()
{
    if (!HookFn(g_lampFn, (void*)&Lamp, (void**)&oLamp) || !HookFn(g_lightsFn, (void*)&LightsOn, (void**)&oLightsOn)) return false;
    for (uint32_t a : g_lightsCalls)
    {
        uint8_t now[5];
        if (!Peek(a, now, 5) || now[0] != 0xE8) { Log("Soft lamps: 0x%X was changed by another mod", a); return true; }
    }
    for (uint32_t a : g_lightsCalls)
    {
        uint32_t to; memcpy(&to, (void*)(uintptr_t)(a + 1), 4); to += a + 5;
        uint32_t cave = MakeCave([&](uint32_t c0) {
            std::vector<uint8_t> c{ 0x89, (uint8_t)(g_key == "gta3" ? 0x2D : 0x1D) };   // mov [g_lightsAt], ebp / ebx
            Add32(c, (uint32_t)(uintptr_t)&g_lightsAt);
            c.push_back(0xE9); AddRel(c, c0 + (uint32_t)c.size() - 1, to);
            return c;
        });
        if (!cave) return true;
        std::vector<uint8_t> w; AddRel(w, a, cave);
        WriteCode(a + 1, w);
    }
    return true;
}

// ------------------------------------------------------------------
// The light on the ground under lamps doesn't flash as you drive up (all three; owner, 2026-12-30)
// ------------------------------------------------------------------
// Lamp posts and traffic lights are plain stand-ins from far away and become real objects at about 80 m (CPopulation). Their light pools
// and post shadows (CShadows::StoreStaticShadow: III 0x5130A0, VC 0x56E780, SA 0x70BA00) go by the object's address, and the games keep one
// for a frame after its owner is gone (UpdateStaticShadows: III 0x516BE0, VC 0x569610, SA 0x707F40). So in the frame of the swap the old and
// the new one were both drawn: every pool flashed at double brightness once. An owner not seen in the last two frames now starts a frame later.
struct PoolAt { uint32_t frame, since; };
static std::unordered_map<uint32_t, PoolAt> g_pools;
static uint32_t g_poolFrame = 16, g_poolFrameFn;
static std::vector<uint32_t> g_poolCalls;
static uint32_t (__cdecl* oPool)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
static void (__cdecl* oPoolFrame)();
static void __cdecl PoolFrame()
{
    g_poolFrame++;
    if (g_pools.size() > 2000) for (auto i = g_pools.begin(); i != g_pools.end();) i = g_poolFrame - i->second.frame > 2 ? g_pools.erase(i) : std::next(i);
    oPoolFrame();
}
static bool PoolShown(uint32_t id)
{
    PoolAt& p = g_pools.emplace(id, PoolAt{ g_poolFrame - 3, 0 }).first->second;
    if (g_poolFrame - p.frame > 2) p.since = g_poolFrame + 1;
    p.frame = g_poolFrame;
    return (int32_t)(g_poolFrame - p.since) >= 0;
}
// 17 arguments, taken off the stack by the caller; passed on as they are
static uint32_t __cdecl Pool(uint32_t id, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t h, uint32_t i, uint32_t j,
                             uint32_t k, uint32_t l, uint32_t m, uint32_t n, uint32_t o, uint32_t p, uint32_t q)
{
    return PoolShown(id) ? oPool(id, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q) : 0;
}
static bool LocatePools(const Image& p)
{
    g_poolCalls.clear(); g_poolFrameFn = 0;
    // lamps, traffic lights, the shadows of posts: pattern, where the call is in it, how many there are
    struct Site { const char* code; int call, count; };
    std::vector<Site> sites;
    if (g_key == "gta3") sites = { { "01 F8 6A 02 50 DD D8 E8 ?? ?? ?? ?? 83 C4 44 81 44 24 1C", 7, 1 }, { "57 50 6A 02 56 E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? 8D 55 14", 5, 1 },
        { "03 44 24 7C 6A 01 50 E8 ?? ?? ?? ?? 83 C4 44 83 C4 20", 7, 1 } };
    else if (g_key == "gtavc") sites = { { "03 44 24 50 6A 02 50 DD D8 E8 ?? ?? ?? ?? 83 C4 44 E9", 9, 2 }, { "50 6A 02 57 E8 ?? ?? ?? ?? 83 C4 44", 4, 3 },
        { "03 44 24 7C 6A 01 50 E8 ?? ?? ?? ?? 83 C4 44 83 C4 20", 7, 1 } };
    else sites = { { "6A 02 51 E8 ?? ?? ?? ?? 83 C4 44 EB 52", 3, 1 }, { "6A 02 50 E8 ?? ?? ?? ?? 83 C4 44 EB 02 DD D8", 3, 1 },
        { "50 51 6A 02 56 E8 ?? ?? ?? ?? 83 C4 44 0F BF 46 22", 5, 1 }, { "8D 44 16 33 6A 01 50 E8 ?? ?? ?? ?? 83 C4 44", 7, 1 } };
    uint32_t store = 0;
    for (const Site& s : sites)
    {
        auto found = p.Find(s.code);
        if ((int)found.size() != s.count) return false;
        for (uint32_t m : found)
        {
            uint32_t to = CallTo(p, m + s.call);
            if (store && to != store) return false;
            store = to; g_poolCalls.push_back(m + s.call);
        }
    }
    if (g_key == "gtasa") g_poolFrameFn = p.One("53 B9 ?? ?? ?? ?? 33 DB 39 19 74 44 38 59 36 75 3F");
    else if (g_key == "gta3") { uint32_t m = p.One("05 88 13 00 00 39 05 ?? ?? ?? ?? 76 07 89 F1 E8"); g_poolFrameFn = m ? m - 0x31 : 0; }
    else { uint32_t m = p.One("05 88 13 00 00 39 05 ?? ?? ?? ?? 76 31 85 D2"); g_poolFrameFn = m ? m - 0x28 : 0; }
    return g_poolFrameFn && p.Has(store, 16) && CallsTo(p, g_poolFrameFn) >= 1;
}
static bool ApplyPools()
{
    uint32_t to = 0;
    for (uint32_t a : g_poolCalls)
    {
        uint8_t now[5];
        if (!Peek(a, now, 5) || now[0] != 0xE8) { Log("Light on the ground: 0x%X was changed by another mod", a); return false; }
        uint32_t t; memcpy(&t, now + 1, 4); t += a + 5;
        if (to && t != to) { Log("Light on the ground: 0x%X was changed by another mod", a); return false; }
        to = t;
    }
    oPool = (decltype(oPool))(uintptr_t)to;
    if (!to || !HookFn(g_poolFrameFn, (void*)&PoolFrame, (void**)&oPoolFrame)) return false;
    bool ok = true;
    for (uint32_t a : g_poolCalls) { std::vector<uint8_t> w; AddRel(w, a, (uint32_t)(uintptr_t)&Pool); ok = WriteCode(a + 1, w) && ok; }
    return ok;
}

// ------------------------------------------------------------------
// Buildings, textures and cars there in time (all three)
// ------------------------------------------------------------------
// The games read their files on another thread, over two channels of a few files each, and look at one channel a frame: at 30 fps
// a street of 100 files took seconds, however quick the disk. The same step, the games' own, now runs again in the same frame
// while something comes in: 4 ms a frame (6 with a long queue) plus the step it is in, none when there is nothing to load.
// III: CStreaming::LoadRequestedModels through its call in Update (0x407793), SA the same (0x40E7FB); VC has that code inside
// Update (0x40EF43..0x40EFEC): a jump back to its start.
struct Loader { uint32_t call = 0, states = 0, stride = 0, idsBefore = 0, ids = 0, error = 0, queue = 0, top = 0, player = 0; };
static Loader g_load;
static void(__cdecl* oLoadStep)();
static bool g_loading;
static LONGLONG g_loadFrom, g_loadMoved, g_loadPerMs;
static uint32_t g_loadLast;

// Both channels (state and files) and the queue's length in one number: the same number = nothing moved
static uint32_t LoadMark(bool& idle)
{
    uint32_t h = *(uint32_t*)(uintptr_t)g_load.queue;
    idle = h == 0;
    for (uint32_t c = 0; c < 2; c++)
    {
        const uint32_t* state = (const uint32_t*)(uintptr_t)(g_load.states + c * g_load.stride);
        const uint32_t* id = (const uint32_t*)((const uint8_t*)state - g_load.idsBefore);
        if (*state) idle = false;
        h = h * 31 + *state;
        for (uint32_t i = 0; i < g_load.ids; i++) h = h * 31 + id[i];
    }
    return h;
}

// Asked after every step: once more in this frame?
static bool __cdecl LoadMore()
{
    LARGE_INTEGER now;
    if (!g_loadPerMs) { QueryPerformanceFrequency(&now); g_loadPerMs = now.QuadPart / 1000 ? now.QuadPart / 1000 : 1; }
    bool idle, first = !g_loading;
    uint32_t mark = LoadMark(idle);
    QueryPerformanceCounter(&now);
    if (first) { g_loading = true; g_loadFrom = g_loadMoved = now.QuadPart; }
    else if (mark != g_loadLast) g_loadMoved = now.QuadPart;
    g_loadLast = mark;
    LONGLONG most = (*(int*)(uintptr_t)g_load.queue > 25 ? 6 : 4) * g_loadPerMs;
    // Done, a read error (the game tries again itself), out of time, or 1 ms without anything new (a slow disk: next frame)
    if (idle || *(int*)(uintptr_t)g_load.error != -1 || now.QuadPart - g_loadFrom > most || now.QuadPart - g_loadMoved > g_loadPerMs)
        return g_loading = false;
    if (!first && now.QuadPart != g_loadMoved) SwitchToThread();
    return true;
}
// III, a new game: near the burning cars some textures came seconds after he could walk (owner, 2026-12-31). The first mission loads the place, and only
// then puts the broken bridge and the police cars there, whose files nobody has asked for yet; the crowd's cars want the same disk. So until the first
// mission is passed, while the game holds his controls and for 3 s after, all that's asked for is loaded in the same frame, with the game's own
// CStreaming::LoadAllRequestedModels (0x40A440), from the place where it loads anyway. Not in the filmed scenes, which load for themselves.
static uint32_t g_loadAll;
static DWORD g_heldControls;
static bool Opens()
{
    if (!g_loadAll || !g_aim.pad || !g_as.missions || *(int*)(uintptr_t)g_as.missions != 0 || !PlayerPed()) { g_heldControls = 0; return false; }
    if (g_csRunning && *(uint8_t*)(uintptr_t)g_csRunning) return false;
    DWORD now = GetTickCount();
    if (Pad0()[g_aim.off]) g_heldControls = Stamp(now);
    return g_heldControls && now - g_heldControls < 3000;
}
static void __cdecl LoadSteps()
{
    if (Opens() && *(int*)(uintptr_t)g_load.queue > 0 && *(int*)(uintptr_t)g_load.error == -1) ((void (__cdecl*)(int))(uintptr_t)g_loadAll)(0);
    do oLoadStep(); while (LoadMore());
}

static bool LocateLoader(const Image& img)
{
    Loader l;
    if (g_key == "gtasa")
    {
        uint32_t c = img.One("6A FF 52 E8 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 83 C4 0C E8 ?? ?? ?? ?? 8D 44 24 04 6A FF 50");
        uint32_t e = img.One("83 3D ?? ?? ?? ?? FF C7 81 ?? ?? ?? ?? 03 00 00 00 75 16 56 89 35");
        uint32_t q = img.One("8B 0D ?? ?? ?? ?? A1 ?? ?? ?? ?? 8D 14 09 52 50 68");
        if (!c || !e || !q) return false;
        l.call = c + 17; l.error = img.U32(e + 2); l.states = img.U32(e + 9); l.queue = img.U32(q + 7);
        l.stride = 0x98; l.idsBefore = 0x80; l.ids = 16;
    }
    else
    {
        bool vc = g_key == "gtavc";
        uint32_t q = img.One(vc ? "83 3D ?? ?? ?? ?? 05 7D 35 80 3D ?? ?? ?? ?? 00 75 2C" : "83 3D ?? ?? ?? ?? 05 7D 24 80 3D ?? ?? ?? ?? 00 75 1B");
        l.stride = 0x38; l.idsBefore = 0x20; l.ids = 4;
        if (vc)
        {
            uint32_t top = img.One("80 3D ?? ?? ?? ?? 00 75 11 C6 05 ?? ?? ?? ?? 01 C7 05 ?? ?? ?? ?? 00 00 00 00 80 3D ?? ?? ?? ?? 00 74 0A C7 05 ?? ?? ?? ?? 00 00 00 00 8B 15");
            uint32_t end = img.One("83 3C C5 ?? ?? ?? ?? 02 74 0C B8 01 00 00 00 29 D0 A3 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 00 74 62");
            uint32_t e = img.One("83 3D ?? ?? ?? ?? FF 75 47 8B 0D ?? ?? ?? ?? 8D 04 CD 00 00 00 00 29 C8 83 3C C5");
            if (!q || !top || !end || !e || end < top || end - top > 0x100) return false;
            l.call = end + 22; l.top = top + 26; l.player = img.U32(end + 24); l.states = img.U32(end + 3); l.error = img.U32(e + 2);
        }
        else
        {
            uint32_t c = img.One("E8 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 81 F9 ?? ?? ?? ?? 74 36 89 CA B8 67 66 66 66");
            uint32_t f = img.One("8B 14 C5 ?? ?? ?? ?? 83 FA 01 74 05 83 FA 02 75 0C A1 ?? ?? ?? ?? 50 E8 ?? ?? ?? ?? 59 83 3D ?? ?? ?? ?? FF 74 01 C3");
            if (!q || !c || !f) return false;
            l.call = c; l.states = img.U32(f + 3); l.error = img.U32(f + 31);
        }
        l.queue = img.U32(q + 2);
    }
    if (!img.Has(l.states - l.idsBefore, l.stride * 2) || !img.Has(l.error, 4) || !img.Has(l.queue, 4)) return false;
    g_load = l;
    return true;
}
static bool ApplyLoader()
{
    if (g_key != "gtavc")
    {
        uint8_t* at = (uint8_t*)(uintptr_t)g_load.call;
        if (at[0] != 0xE8) return false;
        oLoadStep = (void(__cdecl*)())(uintptr_t)(g_load.call + 5 + *(int32_t*)(at + 1));
        std::vector<uint8_t> w; AddRel(w, g_load.call, (uint32_t)(uintptr_t)&LoadSteps);
        return WriteCode(g_load.call + 1, w);
    }
    // At the end of VC's step ("cmp [the player's train], 0"): call LoadMore / test al, al / jnz the step's start / the cmp / back
    uint32_t cave = MakeCave([](uint32_t c0) {
        std::vector<uint8_t> c{ 0xE8 }; AddRel(c, Here(c, c0), (uint32_t)(uintptr_t)&LoadMore);
        c.insert(c.end(), { 0x84, 0xC0, 0x0F, 0x85 }); Add32(c, g_load.top - (c0 + (uint32_t)c.size() + 4));
        c.push_back(0x83); c.push_back(0x3D); Add32(c, g_load.player); c.push_back(0);
        c.push_back(0xE9); AddRel(c, Here(c, c0), g_load.call + 7);
        return c;
    });
    if (!cave) return false;
    std::vector<uint8_t> w{ 0xE9 }; AddRel(w, g_load.call, cave); w.push_back(0x90); w.push_back(0x90);
    return WriteCode(g_load.call, w);
}

// ------------------------------------------------------------------
// Loading screens fill the screen, all three (owner: stretched rather than black at the sides)
// ------------------------------------------------------------------
// The games draw their loading pictures over the whole screen; the Widescreen Fix gives every picture that covers all of it black sides
// instead. One that ends half a pixel short isn't taken for that, so the calls that draw a loading picture go through ours, which does
// just that. III and VC: the sprite's two ways to draw, called within 0x260 bytes of LoadSplash (the loading screen, the island's, the
// fade into a picture, the last one on leaving), and only when it is LoadSplash's own sprite (the menu's pictures stay). Their bar was made for the full width. SA:
// RenderSplash (0x58FF60); the Widescreen Fix moves SA's bar to where the smaller picture was, and CMenuManager's DrawBarChart (0x728640)
// puts it back. Written at the first frame, when every mod has started, so the first picture already fills.
static struct { uint32_t draw, fade, sprite, load, bar, width, height; std::vector<std::pair<uint32_t, bool>> sites; bool on; } g_fill;
// In the menus the Widescreen Fix draws on a 16:9 canvas in the middle (the screen's width is the canvas's then, and everything is moved by its left edge
// afterwards): VC's picture on quitting filled only that. So there it reaches past the canvas on both sides, and ends short at the bottom instead.
static float g_fullWide;   // the screen's real width, seen outside the menus
static bool FillRect(const float* r, float* to)
{
    float w = g_fill.width ? (float)*(int*)(uintptr_t)g_fill.width : 0, h = g_fill.height ? (float)*(int*)(uintptr_t)g_fill.height : 0;
    for (int i = 0; i < 4; i++) to[i] = r[i];
    if (w < 1 || h < 1) return false;
    if (!MenuOpen() || w > g_fullWide) g_fullWide = w;
    float past = (g_fullWide - w) / 2;
    int right = r[2] > r[0] ? 2 : 0, low = r[1] > r[3] ? 1 : 3;
    if (r[2 - right] > 0.5f || r[right] < w - 0.5f || r[4 - low] > 0.5f || r[low] < h - 0.5f) return false;
    to[2 - right] = 0; to[right] = w - 0.51f; to[4 - low] = 0; to[low] = h;
    if (past > 0.5f) { to[2 - right] = -past; to[right] = w + past; to[low] = h - 0.51f; }
    return true;
}
static bool g_filled;   // SA: a picture was drawn, its bar comes next
static void __fastcall FillDraw(void* sprite, void*, const float* rect, const void* colour)
{
    float r[4]; if ((!g_fill.sprite || g_fill.sprite == (uint32_t)(uintptr_t)sprite) && FillRect(rect, r)) { g_filled = true; rect = r; }
    ((void(__thiscall*)(void*, const float*, const void*))(uintptr_t)g_fill.draw)(sprite, rect, colour);
}
static void __fastcall FillFade(void* sprite, void*, const float* rect, const void* a, const void* b, const void* c, const void* d)
{
    float r[4]; if (g_fill.sprite == (uint32_t)(uintptr_t)sprite && FillRect(rect, r)) rect = r;
    ((void(__thiscall*)(void*, const float*, const void*, const void*, const void*, const void*))(uintptr_t)g_fill.fade)(sprite, rect, a, b, c, d);
}
static void(__cdecl* oBarChart)(float, float, int, int, float, int, int, int, uint32_t, uint32_t);
static void __cdecl BarChart(float x, float y, int wide, int high, float done, int added, int percent, int border, uint32_t colour, uint32_t more)
{
    if (g_filled)
    {
        g_filled = false;
        float w = (float)*(int*)(uintptr_t)g_fill.width, h = (float)*(int*)(uintptr_t)g_fill.height;
        // where the Widescreen Fix puts it: on a 4:3 picture as the game does (50 and 180 of 640), on a 16:9 one under its logo (111 and 410 of 1920)
        struct { float shape, from, size; } kinds[] = { { 4 / 3.0f, 50 / 640.0f, 180 / 640.0f }, { 16 / 9.0f, 111 / 1920.0f, 410 / 1920.0f } };
        for (auto& k : kinds)
        {
            float picture = h * k.shape;
            if (fabsf(x - ((w - picture) / 2 + picture * k.from)) > 3 || fabsf((wide & 0xFFFF) - picture * k.size) > 3) continue;
            x = w * k.from; wide = (int)(w * k.size); break;
        }
    }
    oBarChart(x, y, wide, high, done, added, percent, border, colour, more);
}
static bool LocatePicture(const Image& img)
{
    auto& f = g_fill; f.sites.clear(); f.draw = f.fade = f.sprite = f.bar = f.width = f.height = 0;
    if (g_key == "gtasa")
    {
        uint32_t m = img.One("83 EC 18 E8 ?? ?? ?? ?? A1 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 83 C0 05 89 44 24 04");
        f.bar = img.One("A1 ?? ?? ?? ?? 83 EC 28 6A 00 6A 01 FF 50 20 8B 0D ?? ?? ?? ?? 6A 01 6A 07 FF 51 20 D9 44 24 4C");
        if (!m || !f.bar) return false;
        f.width = img.U32(m + 9); f.height = img.U32(m + 15);
        for (uint32_t a = m; a < m + 0x148; a++)   // lea ecx, [which * 4 + the pictures]; call
            if (img.B(a) == 0x8D && img.B(a + 1) == 0x0C && img.B(a + 2) == 0x8D && img.B(a + 7) == 0xE8)
            { uint32_t to = CallTo(img, a + 7); if (f.draw && f.draw != to) return false; f.draw = to; f.sites.push_back({ a + 7, false }); }
        return f.sites.size() == 3 && img.Has(f.width, 4) && img.Has(f.height, 4);
    }
    bool vc = g_key == "gtavc";
    uint32_t m = img.One("6A 03 6A 02 E8 ?? ?? ?? ?? 8D 44 24 1C 8D 54 24 2C 59 59 89 D9 52 50 E8 ?? ?? ?? ?? 83 7C 24 ?? 00");
    if (!m) return false;
    uint32_t splash = m - (vc ? 0x8E : 0x92);
    if (img.B(splash) != 0xE8) return false;
    f.draw = CallTo(img, m + 23); splash = f.load = CallTo(img, splash);
    if (img.B(splash + 0x16) != 0xB8 || !img.Has(f.sprite = img.U32(splash + 0x17), 4)) return false;
    for (uint32_t a = m - 0x50; a < m; a++)   // fild: the screen's height and width on the way to the rectangle
        if (img.B(a) == 0xDB && img.B(a + 1) == 0x05) { uint32_t v = img.U32(a + 2); if (!f.width) f.width = v; else if (!f.height && v != f.width) f.height = v; }
    if (!vc) std::swap(f.width, f.height);
    if (f.height != f.width + 4) return false;
    std::vector<uint8_t> four = vc ? std::vector<uint8_t>{ 0x8B, 0x44, 0x24, 0x14, 0x53, 0x50, 0x89, 0xCB } : std::vector<uint8_t>{ 0x8B, 0x44, 0x24, 0x14, 0x53, 0x89, 0xCB, 0x8B };   // a colour for each corner
    for (uint32_t a : img.Find("E8 ?? ?? ?? ??"))
    {
        if (CallTo(img, a) != splash) continue;
        for (uint32_t b = a + 5; b < a + 0x260; b++)
        {
            if (img.B(b) != 0xE8) continue;
            uint32_t to = CallTo(img, b); bool fade = to != f.draw && img.At(to, 8) == four;
            if (to != f.draw && !fade) continue;
            if (fade) { if (f.fade && f.fade != to) return false; f.fade = to; }
            bool had = false; for (auto& s : f.sites) had |= s.first == b;
            if (!had) f.sites.push_back({ b, fade });
        }
    }
    return f.sites.size() >= 4 && f.fade && img.Has(f.width, 4) && img.Has(f.height, 4);
}
// Vice City, from the start until the game is there: one loading picture all the time. It showed its title picture (loadsc0) for a moment first and then
// another one after every step (owner, 2027-01-01: "shows splash screen before loading screens a bit").
static void* (__cdecl* oLoadSplash)(const char*);
static void* __cdecl LoadSplash(const char* name)
{
    static char one[16]; static bool over;
    if (!over && PlayerPed()) over = true;
    if (!over && name && _strnicmp(name, "loadsc", 6) == 0) { if (!one[0]) wsprintfA(one, "loadsc%d", 1 + GetTickCount() / 7 % 13); name = one; }
    return oLoadSplash(name);
}
static bool FillSites()   // true: all are ours
{
    int n = 0;
    for (auto& s : g_fill.sites)
    {
        uint8_t now[5]; memcpy(now, (void*)(uintptr_t)s.first, 5);
        uint32_t want = s.second ? g_fill.fade : g_fill.draw;
        uint32_t ours = s.second ? (uint32_t)(uintptr_t)&FillFade : (uint32_t)(uintptr_t)&FillDraw, to = s.first + 5 + *(uint32_t*)(now + 1);
        if (now[0] == 0xE8 && to == ours) { n++; continue; }
        if (now[0] != 0xE8 || to != want) continue;   // another mod's by now
        std::vector<uint8_t> c{ 0xE8 }; AddRel(c, s.first, ours);
        if (WriteCode(s.first, c)) n++;
    }
    return n == (int)g_fill.sites.size();
}
static void FillStart()   // the first frame
{
    if (!g_fill.on) return;
    g_fill.on = false; bool all = FillSites();
    bool bar = !g_fill.bar || HookFn(g_fill.bar, (void*)&BarChart, (void**)&oBarChart);
    if (!all || !bar) Log("Loading screens: not all fill the screen%s", bar ? "" : ", the bar stays where it was");
}

static void BuildPlay(std::vector<Tweak>& list)
{
    char real[4] = ""; GetEnvironmentVariableA("CTE_REAL", real, sizeof real); g_real = strcmp(real, "1") == 0;
    auto idx = [&]() { return list.size() - 1; };
    auto add = [&](const char* name, bool late) { list.push_back(Tweak()); list.back().Name = name; list.back().Late = late; return idx(); };
    auto hook = [&](const char* name, std::function<uint32_t(const Image&)> find, void* to, void** original) {
        size_t i = add(name, true);
        list[i].Locate = [i, find](const Image& img) { uint32_t a = find(img); return a && Set(g_tweaks[i], a); };
        list[i].Apply = [to, original](const Tweak& t) { return HookFn(t.Address, to, original); };
    };
    bool iii = g_key == "gta3", vc = g_key == "gtavc", sa = g_key == "gtasa";

    { size_t i = add("Load or new game during a cutscene", true);
      list[i].Locate = [i](const Image& img) { return LocateEndScene(img) && Set(g_tweaks[i], g_endScene.site); };
      list[i].Apply = [](const Tweak& t) { std::vector<uint8_t> c{ 0xE8 }; AddRel(c, t.Address, (uint32_t)(uintptr_t)&EndSceneFirst); return WriteCode(t.Address, c); }; }

    { size_t i = add("Shadows from the sun and lamps", true);
      list[i].Locate = [i](const Image& img) { return (LocateCast(Pristine().Data.empty() ? img : Pristine()) || LocateCast(img)) && Set(g_tweaks[i], g_castAt.sun); };
      list[i].Apply = [](const Tweak&) { g_castKnown = true; return true; }; }

    if (g_real)
    {
        size_t i = add("Shadows of cars and people", true);
        list[i].Locate = [i](const Image& img) { return (LocateBodies(Pristine().Data.empty() ? img : Pristine()) || LocateBodies(img)) && Set(g_tweaks[i], g_carPool); };
        list[i].Apply = [](const Tweak&) { return true; };
        size_t o = add("The game's own shadows away", true);
        list[o].Locate = [o](const Image& img) { return (LocateOld(Pristine().Data.empty() ? img : Pristine()) || LocateOld(img)) && Set(g_tweaks[o], g_key == "gtasa" ? g_saOld[0] : g_old[0].at); };
        list[o].Apply = [](const Tweak&) { return ApplyOld(); };
        if (g_key == "gtasa")
        {
            size_t c = add("Colour filter without the orange", true);
            list[c].Locate = [c](const Image& img) { g_colourFilter = Fn(Pristine().Data.empty() ? img : Pristine(), 0x703650, 1); if (!g_colourFilter) g_colourFilter = Fn(img, 0x703650, 1); return g_colourFilter && Set(g_tweaks[c], g_colourFilter); };
            list[c].Apply = [](const Tweak& t) { return HookFn(t.Address, (void*)&ColourFilter, (void**)&oColourFilter); };
        }
    }

    { size_t i = add("Wet roads", true);
      list[i].Locate = [i](const Image& img) { return (LocateWet(Pristine().Data.empty() ? img : Pristine()) || LocateWet(img)) && Set(g_tweaks[i], g_wetAt.wet); };
      list[i].Apply = [](const Tweak&) { g_wetKnown = true; return true; }; }

    { size_t i = add("Loading screens fill the screen", false);
      list[i].Locate = [i](const Image& img) { return LocatePicture(img) && Set(g_tweaks[i], g_fill.sites[0].first); };
      list[i].Apply = [](const Tweak&) { g_fill.on = true; if (g_key != "gtasa") FillSites(); if (g_key == "gtavc") HookFn(g_fill.load, (void*)&LoadSplash, (void**)&oLoadSplash); return true; }; }   // III, VC: at once, so the very first picture fills too; SA's code isn't touched before the first frame

    { size_t i = add("Pause menu on alt-tab", true);
      list[i].Locate = [i](const Image& img) { return LocateMenu(img) && Set(g_tweaks[i], g_menu.menu); };
      list[i].Apply = [](const Tweak&) { g_menuKnown = true; return true; }; }

    {
        size_t i = add("Car, time and radio put back", true);
        list[i].Locate = [i](const Image& img) {
            const Image& disk = Pristine().Data.empty() ? img : Pristine();
            if (!g_as.players || !LocateScript(disk)) return false;
            g_paintFn = g_key == "gtasa" ? Fn(disk, 0x6D0B70, 3) : 0;
            return Set(g_tweaks[i], g_step);
        };
        list[i].Apply = [](const Tweak&) { return true; };
    }
    if (g_key == "gtasa")
    {
        // the map's options: "Gang Area" ran into "ON" (owner, 2026-12-31): columns of 118 instead of 100
        size_t i = add("Map options: ON and OFF clear of the names", true);
        list[i].Locate = [i](const Image& img) { uint32_t m = img.One("6A 01 6A 01 6A 01 6A 02 68 00 00 C8 42 8B CE E8 ?? ?? ?? ?? 51 D9 1C 24 68 00 00 7A 43"); return m && Set(g_tweaks[i], m + 9); };
        list[i].Apply = [](const Tweak& t) { return WriteCode(t.Address, F32Bytes(118)); };
    }
    if (g_handling > 0)
    {
        size_t i = add("Car handling: brakes, steering, damage", true);
        list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocateDrive(Pristine())) || LocateDrive(img)) && Set(g_tweaks[i], g_dr.wheel); };
        list[i].Apply = [](const Tweak&) { return ApplyDrive(); };
    }
    if (g_key == "gtavc")
    {
        size_t i = add("The opening's radio station", true);
        list[i].Locate = [i](const Image& img) {
            const Image& disk = Pristine().Data.empty() ? img : Pristine();
            uint32_t m = disk.One("83 FA 09 75 05 BA 0A 00 00 00 83 FA 17 77 2C 83 F8 FF C6 83");
            return m && disk.B(m - 16) == 0x53 && Set(g_tweaks[i], g_tuneFn = m - 16);
        };
        list[i].Apply = [](const Tweak&) { return HookFn(g_tuneFn, (void*)&Tune, (void**)&oTune); };
    }
    if (g_retry)
    {
        size_t i = add("Retry mission", true);
        list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocateRetry(Pristine())) || LocateRetry(img)) && Set(g_tweaks[i], g_rt.police); };
        list[i].Apply = [](const Tweak&) { return ApplyRetry(); };
    }
    if (g_fresh && !g_retry && !g_reload)   // these two look for it themselves: where his health, armour and weapons are
    {
        size_t i = add("Fresh start", true);
        list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocateRetry(Pristine())) || LocateRetry(img)) && Set(g_tweaks[i], g_rt.police); };
        list[i].Apply = [](const Tweak&) { return true; };
    }
    if (g_reload)
    {
        size_t i = add("Reload when wasted or busted", true);
        list[i].Locate = [i](const Image& img) {
            if (!g_menuKnown || !g_as.players) return false;
            if (!g_rt.time && !((!Pristine().Data.empty() && LocateRetry(Pristine())) || LocateRetry(img))) return false;   // the clock and "down since"
            return g_menu.slotOff && Set(g_tweaks[i], g_menu.menu + g_menu.slotOff); };
        list[i].Apply = [](const Tweak&) { return g_reloadOn = true; };
    }

    if (!sa)
    {
        hook("Cutscene sound goes on after a pause", [vc](const Image& img) { return LocateMusic(img, vc) ? g_musicFn : 0; }, (void*)&MusicMode, (void**)&oMusicMode);
        size_t i = add("Closing the menu doesn't skip the cutscene", true);
        list[i].Locate = [i](const Image& img) {
            uint32_t m = img.One("83 3D ?? ?? ?? ?? 00 0F 85 ?? ?? ?? ?? 6A 00 E8 ?? ?? ?? ?? 59 30 C9 66 83 78 20 00");
            if (!m) return false;
            g_skipReal = img.U32(m + 2);
            return Set(g_tweaks[i], m + 2);
        };
        list[i].Apply = [](const Tweak& t) { return WriteCode(t.Address, Ptr32((const void*)&g_skipStatus)); };
        list[i].Keep = []() { int v = 0; Peek(g_skipReal, &v, 4); g_skipStatus = v ? v : SkipBlocked() ? 1 : 0; };
        size_t k = add("Markers known to Retry mission", true);
        list[k].Locate = [k](const Image& img) { return LocateMarkers(img) && Set(g_tweaks[k], g_ask[0].fn); };
        list[k].Apply = [](const Tweak&) { bool ok = true; for (int i = 0; i < 2; i++) ok = HookFn(g_ask[i].fn, (void*)AskedFns[i], (void**)&g_ask[i].was) && ok; return ok; };
        hook("Fewer voices at once", [](const Image& img) { return img.One("53 56 89 CB 57 83 EC 10 8B 74 24 20 0F B6 93 8A 04 00 00"); }, (void*)&AddComment, (void**)&oAddComment);
        hook("Voices louder", [vc](const Image& img) {
            const Image& disk = Pristine().Data.empty() ? img : Pristine();
            uint32_t m = disk.One(vc ? "0F B6 5C 24 34 8A 44 24 28 8B 2C 9D ?? ?? ?? ?? 88 83" : "0F B6 5C 24 24 8A 44 24 1C 8B 3C 9D ?? ?? ?? ?? 88 93");
            g_voiceStreams = m && disk.Has(disk.U32(m + 12), 12) ? disk.U32(m + 12) : 0;
            return img.One(vc ? "D9 05 ?? ?? ?? ?? 53 56 89 CE 55 83 EC 18 D9 5C 24 0C 80 7E 56 00 0F 84" : "53 56 89 CE 57 83 EC 08 80 7E 56 00 8B 54 24 18 74 7E 80 FA 7F"); }, (void*)&StreamVolume, (void**)&oStreamVolume);
        size_t a = add("Crosshair only while aiming", true);
        list[a].Locate = [a](const Image& img) { return LocateAim(img) && Set(g_tweaks[a], g_aim.call); };
        list[a].Apply = [](const Tweak& t) {
            uint8_t* at = (uint8_t*)(uintptr_t)t.Address;
            if (at[0] != 0xE8) return false;
            oMouseCam = (decltype(oMouseCam))(uintptr_t)(t.Address + 5 + *(int32_t*)(at + 1));
            std::vector<uint8_t> w; AddRel(w, t.Address, (uint32_t)(uintptr_t)&Aiming);
            return WriteCode(t.Address + 1, w);
        };
        size_t lk = add("In a car: look around with the mouse", true);
        list[lk].Locate = [lk](const Image& img) { return LocateLook(img) && Set(g_tweaks[lk], g_look.call); };
        list[lk].Apply = [](const Tweak& t) {
            uint8_t* at = (uint8_t*)(uintptr_t)t.Address;
            if (at[0] != 0xE8) return false;
            oCarCam = (decltype(oCarCam))(uintptr_t)(t.Address + 5 + *(int32_t*)(at + 1));
            std::vector<uint8_t> w; AddRel(w, t.Address, (uint32_t)(uintptr_t)&OnCarCam);
            return WriteCode(t.Address + 1, w);
        };
        size_t w = add("On foot: San Andreas's camera", true);
        list[w].Locate = [w](const Image& img) { return LocateFoot(img) && Set(g_tweaks[w], g_foot.call); };
        list[w].Apply = [](const Tweak&) { return ApplyFoot(); };
        if (!vc)
        {
            size_t o = add("New game: the first streets complete", true);
            list[o].Locate = [o](const Image& img) { uint32_t f = Fn(img, 0x40A440, 15); return f && Set(g_tweaks[o], f); };
            list[o].Apply = [](const Tweak& t) { g_loadAll = t.Address; return true; };
        }
        hook("No squeal at every turn of the wheel", [vc](const Image& img) {
            return img.One(vc ? "53 56 55 89 CD D9 EE D9 05 ?? ?? ?? ?? 83 EC 28 8B 5C 24 38 D9 5C 24 14" : "53 56 57 55 D9 EE D9 05 ?? ?? ?? ?? 83 EC 20 8B 74 24 34 D9 5C 24 10"); }, (void*)&Skid, (void**)&oSkid);

        // Cameras: a new game starts with the closest one in cars (and, on foot, III the middle one); a save keeps the player's own.
        // CCamera::Init: "mov [CarZoomIndicator], 2.0 / mov [PedZoomIndicator], 2.0"
        size_t c = add("Closest car camera in a new game", false);
        list[c].Write = F32Bytes(1.0f);
        list[c].Locate = [c, vc](const Image& img) {
            uint32_t m = img.One(vc ? "C7 85 DC 00 00 00 00 00 00 40 C7 85 64 01 00 00 00 00 00 40" : "C7 85 D8 00 00 00 00 00 00 40 C7 85 60 01 00 00 00 00 00 40");
            return m && Set(g_tweaks[c], m + 6);
        };
        // The closest car camera: CCam::Cam_On_A_String lets it drift in to min(0.6 x the car's size, 3.5 m) when the car stops, which
        // is inside the car's back; SA's keeps its distance. Now min(0.85 x, 4.8 m), and its longest distance a bit more
        // (III 0.05 -> 0.6, VC cars -0.6 -> 0.1).
        size_t n = add("Car camera keeps its distance", true);
        list[n].Locate = [n, vc](const Image& img) {
            uint32_t m = img.One(vc ? "C7 85 CC 00 00 00 00 00 60 40 D9 05" : "C7 85 C8 00 00 00 00 00 60 40 D9 05");
            return m && Set(g_tweaks[n], m);
        };
        list[n].Apply = [](const Tweak& t) { return WriteCode(t.Address + 6, F32Bytes(4.8f)) && WriteCode(t.Address + 12, Ptr32(&g_camMin)); };
        size_t z = add("Closest car camera a little farther", true);
        // VC: cars and bikes as far as III's (owner, 2026-12-17: a little farther, the same in every game)
        if (vc) { list[z].Write = F32Bytes(0.6f); auto bike = F32Bytes(0.6f); list[z].Write.insert(list[z].Write.end(), bike.begin(), bike.end()); }
        else list[z].Write = F32Bytes(0.6f);
        list[z].Locate = [z, vc](const Image& img) {
            uint32_t m = vc ? img.One("9A 99 19 BF CD CC 4C 3D CD CC 4C C0 CD CC 4C 3D 71 3D 1A C0") : img.One("C7 85 DC 00 00 00 CD CC 4C 3D EB 3D");
            return m && Set(g_tweaks[z], vc ? m : m + 6);
        };
        size_t cs = add("Car camera higher and closer, at a steady distance", true);
        list[cs].Locate = [cs, vc](const Image& img) { uint32_t a = LocateString(img, vc); return a && Set(g_tweaks[cs], a); };
        list[cs].Apply = [](const Tweak& t) {
            uint8_t* at = (uint8_t*)(uintptr_t)t.Address;
            if (at[0] != 0xE8) return false;
            oString = (StringFn)(uintptr_t)(t.Address + 5 + *(int32_t*)(at + 1));
            std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)&OnString - (t.Address + 5));
            return WriteCode(t.Address + 1, w);
        };
        // The time scale: only for Retry mission, which lets the game run faster behind its own black picture (Black in retry.inl)
        size_t sk = add("Quicker behind a retry's black picture", true);
        list[sk].Locate = [sk, vc](const Image& img) {
            uint32_t scale = Var(img, vc ? 0x97F264 : 0x8F2C20, 3);
            if (!g_retry || !scale || *(float*)(uintptr_t)scale != 1.0f) return false;
            g_timeScale = scale;
            return Set(g_tweaks[sk], scale);
        };
        list[sk].Apply = [](const Tweak&) { return true; };
        if (g_quickSlot > 0)
        {
            size_t q = add("Quick load: no menu click", false);
            list[q].Locate = [q](const Image&) { HMODULE m = GetModuleHandleA("mss32.dll"); return m && Set(g_tweaks[q], (uint32_t)(uintptr_t)GetProcAddress(m, "_AIL_start_sample@4")); };
            list[q].Apply = [](const Tweak& t) {
                uint32_t three = (uint32_t)(uintptr_t)GetProcAddress(GetModuleHandleA("mss32.dll"), "_AIL_start_3D_sample@4");
                return t.Address && three && HookFn(t.Address, (void*)&Start2d, (void**)&oStart2d) && HookFn(three, (void*)&Start3d, (void**)&oStart3d);
            };
        }
        if (g_cityLife > 0)
        {
            if (vc) hook("Different cars one after another", [](const Image& img) { return Fn(img, 0x426B40, 1); }, (void*)&Car2, (void**)&oCar2);
            else hook("Different cars one after another", [](const Image& img) { return Fn(img, 0x417EC0, 1); }, (void*)&Car3, (void**)&oCar3);
            if (!vc) hook("Different people one after another", [](const Image& img) { return Fn(img, 0x4F5720, 2); }, (void*)&Walker, (void**)&oWalker);
            else
            {
                size_t w = add("Different people one after another", true);
                list[w].Locate = [w](const Image& img) { return LocatePickVc(img) && Set(g_tweaks[w], g_pickSites[0]); };
                list[w].Apply = [](const Tweak&) { return ApplyPickVc(); };
            }
        }
        if (vc)
        {
            size_t f = add("Menu sounds at full volume in fades", true);
            list[f].Locate = [f](const Image& img) { uint32_t a = LocateSfxFade(img); return a && Set(g_tweaks[f], a); };
            list[f].Apply = [](const Tweak& t) { g_sfxFade = (uint8_t*)(uintptr_t)t.Address; return true; };
        }
        if (!vc)
        {
            size_t h = add("No blinking hint in the menu", true);
            list[h].Locate = [h](const Image&) { return g_menuKnown && g_menu.menu == 0x8F59D8 && Set(g_tweaks[h], g_menu.menu + 0x10C); };
            list[h].Apply = [](const Tweak& t) { g_helper = t.Address; return true; };
            list[h].Keep = []() { if (g_helper && MenuOpen()) HideHelper(); };
        }
        if (g_tireless)
        {
            // CPlayerPed::UseSprintEnergy: "... > -150 and not infinite sprint": never used up
            size_t t = add("Infinite stamina", true);
            list[t].Write = { 0xEB };
            list[t].Locate = [t, vc](const Image& img) {
                uint32_t m = img.One(vc ? "D9 85 00 06 00 00 D8 1D ?? ?? ?? ?? DF E0 F6 C4 45 75 41" : "D9 81 48 05 00 00 D8 1D ?? ?? ?? ?? DF E0 F6 C4 45 75 41");
                return m && Set(g_tweaks[t], m + 17);
            };
        }
    }
    else
    {
        if (g_quickSlot > 0) hook("Quick load: no menu click", [](const Image& img) { return Fn(img, 0x506EA0, 10); }, (void*)&MenuSound, (void**)&oMenuSound);
        // (hooked in ShowPictures, when the load is asked for: a tweak of the late kind could come after it)
        if (g_quickSlot > 0)
        {
            size_t p = add("Quick load: every loading picture", true);
            list[p].Locate = [p](const Image&) { return (g_show.fn || LocateShow(Pristine())) && Set(g_tweaks[p], g_show.fn); };
            list[p].Apply = [](const Tweak&) { return ShowPictures(); };
        }
        {
            size_t r = add("Radio and sounds stay up while somebody talks", true);
            list[r].Locate = [r](const Image& img) {
                uint32_t m = img.One("A0 ?? ?? ?? ?? 84 C0 56 0F 85 00 01 00 00 33 F6 8D 49 00 56 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 84 C0 75 4D 56 B9 ?? ?? ?? ?? E8");
                uint32_t f = img.One("83 EC 24 53 55 56 57 8B F9 33 ED 66 39 AF 8E 00 00 00");
                if (!m || !f || img.B(m + 0xB9) != 0x5E || img.B(m + 0xBA) != 0xB9 || img.U32(m + 0xBB) != img.U32(m + 21) || img.B(f + 0xC7) != 0xD8 || img.U32(f + 0xC9) != 0x42C) return false;
                g_saAudioAt = img.U32(m + 21); g_saDone = CallTo(img, m + 25); g_saEvent = CallTo(img, m + 40);
                return img.U32(m + 36) == g_saAudioAt && img.Has(g_saDone, 8) && img.Has(g_saEvent, 8) && Set(g_tweaks[r], m + 8) && (g_rescaleFn = f);
            };
            list[r].Apply = [](const Tweak& t) {
                std::vector<uint8_t> w{ 0xE9 }; AddRel(w, t.Address, t.Address + 0xB1); w.push_back(0x90);
                return HookFn(g_rescaleFn, (void*)&Rescale, (void**)&oRescale) && WriteCode(t.Address, w);
            };
        }
        hook("Speed zoom off", [](const Image& img) { return Fn(img, 0x6FF410, 1); }, (void*)&SetFov, (void**)&oSetFov);
        if (g_cityLife > 0)
        {
            hook("Different cars one after another", [](const Image& img) { return Fn(img, 0x424CE0, 1); }, (void*)&Car1, (void**)&oCar1);
            // Its first bytes are a key of the .exe (0x612F94, see Keyed): its seven calls go to ours instead.
            size_t w = add("Different people one after another", true);
            list[w].Locate = [w](const Image& img) {
                uint32_t f = Fn(img, 0x612F90, 5);
                if (!f) return false;
                g_walkerSaCalls.clear();
                for (size_t k = 0; k + 5 <= img.Data.size(); k++)
                    if (img.Data[k] == 0xE8 && CallTo(img, img.Base + (uint32_t)k) == f) g_walkerSaCalls.push_back(img.Base + (uint32_t)k);
                return g_walkerSaCalls.size() >= 5 && Set(g_tweaks[w], f);
            };
            list[w].Apply = [](const Tweak& t) {
                oWalkerSa = (decltype(oWalkerSa))(uintptr_t)t.Address;
                int n = 0;
                for (uint32_t c : g_walkerSaCalls) { std::vector<uint8_t> r; AddRel(r, c, (uint32_t)(uintptr_t)&WalkerSa); n += WriteCode(c + 1, r); }
                return n > 0;
            };
        }
        hook("Closing the menu doesn't skip the cutscene", [](const Image& img) {
            uint32_t a = img.One("88 1D ?? ?? ?? ?? C6 05 ?? ?? ?? ?? 01 5B E9");   // SkipCutscene right after the check in Update
            return a && img.B(a - 10) == 0xE8 ? CallTo(img, a - 10) : 0; }, (void*)&SkipPressed, (void**)&oSkipPressed);
        hook("Fewer voices at once", [](const Image& img) { return img.One("A1 ?? ?? ?? ?? 83 EC 18 56 8B F1 8B 4C 24 28 03 C8 8A 86 90 00 00 00 84 C0 89 4C 24 28 74 13"); }, (void*)&Say, (void**)&oSay);
        hook("Voices louder", [](const Image& img) { return img.One("83 EC 10 56 8B F1 F6 46 56 01 74 14 D9 46 14 D9 5E 60 D9 46 6C D8 6E 60"); }, (void*)&SoundLevel, (void**)&oSoundLevel);
        hook("Left Shift pedals fast on a bicycle", [](const Image& img) { return img.One("51 57 8B F9 8B 87 80 04 00 00 85 C0 75 0B D9 05 ?? ?? ?? ?? 5F 59 C2 04 00 8B 87 98 05 00 00"); }, (void*)&Sprint, (void**)&oSprint);
        if (g_tireless)
        {
            // CPlayerPed::HandleSprintEnergy (0x60A550): "does this player not get tired?" is always yes
            size_t t = add("Infinite stamina", true);
            list[t].Write = { 0xEB };
            list[t].Locate = [t](const Image& img) {
                uint32_t m = img.One("0F B6 05 ?? ?? ?? ?? 69 C0 90 01 00 00 8A 88 ?? ?? ?? ?? 84 C9 75 4E");
                return m && Set(g_tweaks[t], m + 21);
            };
        }
        // The list of controls: the keys start at 270 of 640, their highlight at 260, right over the end of the longest names
        // ("Previous target"): 290 and 280
        size_t r = add("Controls list: room for the names", true);
        list[r].Locate = [r](const Image& img) { uint32_t m = img.One("68 00 00 87 43 8B CF E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 68 FF 00 00 00"); return m && Set(g_tweaks[r], m + 1); };
        list[r].Apply = [](const Tweak& t) {
            uint32_t hits = 0, at = 0;
            for (uint32_t a = t.Address; a < t.Address + 0x600; a++)
                if (*(uint8_t*)(uintptr_t)a == 0x68 && *(uint32_t*)(uintptr_t)(a + 1) == 0x43820000) { hits++; at = a + 1; }
            return WriteCode(t.Address, F32Bytes(290.0f)) && (hits != 1 || WriteCode(at, F32Bytes(280.0f)));
        };
        // Cameras: the closest one in cars for a new game. The zoom's start value (2) isn't in code, so it is set once while the main menu
        // is up and no game was loaded; a loaded save brings its own.
        size_t c = add("Closest car camera in a new game", true);
        list[c].Locate = [c](const Image& img) {
            uint32_t m = img.One("8B 15 ?? ?? ?? ?? 89 96 BC 00 00 00 A1 ?? ?? ?? ?? 89 86 C0 00 00 00");
            return m && img.Has(img.U32(m + 2), 4) && Set(g_tweaks[c], img.U32(m + 2));
        };
        list[c].Apply = [](const Tweak& t) { int v = 0; if (Peek(t.Address, &v, 4) && v == 2 && !PlayerPed()) { v = 1; Poke(t.Address, &v, 4); } return true; };
    }

    if (g_cityLife > 0)
    {
        size_t i = add("Calm drivers", true);
        list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocateCalm(Pristine())) || LocateCalm(img)) && Set(g_tweaks[i], g_calm.pool); };
        list[i].Apply = [](const Tweak&) { return g_calmOn = true; };
    }
    if (!sa && g_cityLife > 0)
    {
        size_t k = add("Every kind of car right after a spawn", true);
        list[k].Locate = [k](const Image& img) { return ((!Pristine().Data.empty() && LocateStock(Pristine())) || LocateStock(img)) && Set(g_tweaks[k], g_stock.pick); };
        list[k].Apply = [](const Tweak&) { return g_stockOn = true; };
        size_t i = add("Cars and people from farther away", true);
        list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocateFar(Pristine())) || LocateFar(img)) && Set(g_tweaks[i], g_farJump); };
        list[i].Apply = [](const Tweak&) { return ApplyFar(); };
        list[i].Keep = []() { FarKeep(); };
    }
    if (!sa)
    {
        size_t i = add("Lamps light cars and people softly", true);
        list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocateLamps(Pristine())) || LocateLamps(img)) && Set(g_tweaks[i], g_lightsFn); };
        list[i].Apply = [](const Tweak&) { return ApplyLamps(); };
    }
    { size_t i = add("Light on the ground doesn't flash", true);
      list[i].Locate = [i](const Image& img) { return ((!Pristine().Data.empty() && LocatePools(Pristine())) || LocatePools(img)) && Set(g_tweaks[i], g_poolFrameFn); };
      list[i].Apply = [](const Tweak&) { return ApplyPools(); }; }
    { size_t i = add("Buildings and textures load in time", true);
      list[i].Locate = [i](const Image& img) { return LocateLoader(img) && Set(g_tweaks[i], g_load.call); };
      list[i].Apply = [](const Tweak&) { return ApplyLoader(); }; }

    size_t g2 = add("Colours under the HUD", true);
    g_underHud = g2;
    list[g2].Locate = [g2, sa](const Image& img) {
        uint32_t m = sa ? img.One("68 96 00 00 00 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? EB")
                        : img.One("68 96 00 00 00 E8 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? E8 ?? ?? ?? ?? E9");
        return m && Set(g_tweaks[g2], m + (sa ? 25 : 20));
    };
    list[g2].Apply = [](const Tweak& t) {
        uint8_t* at = (uint8_t*)(uintptr_t)t.Address;
        if (at[0] != 0xE8) return false;
        o2d = (VoidFn)(uintptr_t)(t.Address + 5 + *(int32_t*)(at + 1));   // whatever a mod put there runs as before
        std::vector<uint8_t> w; Add32(w, (uint32_t)(uintptr_t)&Before2d - (t.Address + 5));
        if (!WriteCode(t.Address + 1, w)) return false;
        g_preHud = true;
        return true;
    };

    // The moon (owner: too big in all three): CClouds::Render draws it 10 x the unit size, ours is 6. VC and SA: CCoronas::MoonSize x 2 + 4,
    // starts at 3 (a sniper shot at the moon still changes it); III: two reads of a 10.0, or 4.0 once it was shot.
    size_t mo = add("Smaller moon", true);
    if (iii)
    {
        list[mo].Locate = [mo](const Image& img) {
            uint32_t m = img.One("D9 05 ?? ?? ?? ?? D8 4C 24 70 88 D8 88 D9 68 FF 00 00 00");
            return m && img.B(m + 0x25) == 0xD9 && img.B(m + 0x26) == 0x05 && img.U32(m + 0x27) == img.U32(m + 2) && img.U32(img.U32(m + 2)) == 0x41200000 /* 10.0 */ && Set(g_tweaks[mo], m);
        };
        list[mo].Apply = [](const Tweak& t) { static const float size = 6.0f; return WriteCode(t.Address + 2, Ptr32(&size)) && WriteCode(t.Address + 0x27, Ptr32(&size)); };
    }
    else
    {
        list[mo].Write = { 1, 0, 0, 0 };
        list[mo].Locate = [mo, vc](const Image& img) {
            uint32_t m = img.One(vc ? "A1 ?? ?? ?? ?? 40 83 E0 07 A3 ?? ?? ?? ??" : "8B 15 ?? ?? ?? ?? 42 83 E2 07 89 15 ?? ?? ?? ??");
            uint32_t at = m ? img.U32(m + (vc ? 1 : 2)) : 0;
            return at && at == img.U32(m + (vc ? 10 : 12)) && img.Has(at, 4) && img.U32(at) == 3 && Set(g_tweaks[mo], at);
        };
    }
    if (sa)
    {
        // The nearest car camera is 0.6 m farther: as far as III's and VC's (OnString: the car's size + 1.5 m, x 0.81 = 5.5 m for a usual car; SA
        // had the car's length + 1.0 - 1.0 = 4.9 m). CCamera's zoom table, first view, cars; the distance itself never depends on the speed.
        size_t z = add("Nearest car camera as far as III's and VC's", true);
        list[z].Write = F32Bytes(-0.4f);
        list[z].Locate = [z](const Image& img) {
            uint32_t m = img.One("8B 0C 85 ?? ?? ?? ?? 89 8E C4 00 00 00 C6 46 39 01");
            uint32_t at = m ? img.U32(m + 3) : 0;
            return at && img.Has(at, 4) && img.U32(at) == 0xBF800000 /* -1.0 */ && Set(g_tweaks[z], at);
        };
    }

    size_t b = add("Brightness drawn by the plugin", true);
    list[b].Locate = [b](const Image& img) { return LocateBrightness(img) && Set(g_tweaks[b], g_brightAt); };
    list[b].Apply = [](const Tweak&) { g_brightOn = ApplyBrightness(); return g_brightOn; };

    if (sa && g_quickSlot > 0)
    {
        size_t f = add("Quick load: films never opened", false);
        list[f].Locate = [f](const Image& img) { uint32_t a = LocateFilms(img); return a && Set(g_tweaks[f], a); };
        list[f].Apply = [](const Tweak& t) {
            uint32_t was = *(uint32_t*)(uintptr_t)t.Address;
            if (!was) return false;
            oCoCreate = (CoCreateFn)(uintptr_t)was;
            return WriteCode(t.Address, Ptr32((const void*)&NoFilms));
        };
    }
    (void)iii;
}
