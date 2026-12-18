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
struct MenuAt
{
    uint32_t menu = 0, pageOff = 0, activeOff = 0, optionOff = 0, open = 0, close = 0, switchPage = 0;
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
    m.menu = q.menu; m.pageOff = q.pageOff; m.activeOff = q.activeOff; m.loadPage = q.loadPage; m.bytePage = sa;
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
static void __fastcall MusicMode(void* self, void*, int mode)
{
    int want = mode & 0xFF;
    // the cutscene's own mode is enough: between two parts of a scene no cutscene is "running" (III's intro lost its music on alt-tab)
    bool scene = ((uint8_t*)self)[g_musicModeOff] == 2;
    g_music = (uint8_t*)self;
    if (g_radioHeld)
    {
        ReleaseRadio();
        if (want == 1) return;       // back in the game: the radio goes on where it was
    }
    else if (want == 0 && !scene && HoldRadio()) return;
    if (want == 0 && scene) { PauseTrack(true); g_musicHeld = true; return; }
    if (g_musicHeld)
    {
        g_musicHeld = false;
        PauseTrack(false);
        static bool told;
        if (want == 1 && scene) { if (!told) { told = true; Log("Cutscene sound: went on after a pause"); } return; }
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
// III and Vice City: the car stops by itself in a marker, as in SA
// ------------------------------------------------------------------
// CRunningScript::LocatePlayerCommand (III 0x44FE10, VC 0x463B30), "is the player stopped in this area?" (commands E6..E8 and
// F8..FA): when the area is one with a visible marker, the player is in it in a vehicle and only still rolling, the car is
// slowed down (by a third each time the script asks) and then counts as stopped. Once it has stopped there, it is left alone until the player has been outside.
static uint32_t g_locateFn, g_params;
static void (__fastcall* oLocatePlayer)(void*, void*, int, uint32_t*);
static uint32_t SpeedOff() { return g_key == "gta3" ? 0x78 : g_key == "gtavc" ? 0x70 : 0x44; }
static uint8_t* PlayerCar(uint8_t* ped)
{
    if (!ped) return nullptr;
    if (g_key == "gtasa") return (ped[0x46D] & 1) ? *(uint8_t**)(ped + 0x58C) : nullptr;
    return ped[g_as.inVeh] ? *(uint8_t**)(ped + g_as.inVeh - 4) : nullptr;
}
static float CarSpeed(uint8_t* car) { float* v = (float*)(car + SpeedOff()); return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static bool (__cdecl* oIsStopped)(void*);
static bool g_countsAsStopped;
static bool __cdecl IsStopped(void* player) { return g_countsAsStopped || oIsStopped(player); }
static void __fastcall LocatePlayer(void* self, void*, int cmd, uint32_t* ip)
{
    bool three = cmd >= 0xF8 && cmd <= 0xFA;
    bool stopped = three || (cmd >= 0xE6 && cmd <= 0xE8);
    if (!stopped || cmd == 0xE7 || cmd == 0xF9) { oLocatePlayer(self, nullptr, cmd, ip); return; }   // (E7, F9: on foot only)
    uint8_t before[0x88];                     // the script as it was, to ask again below
    memcpy(before, self, sizeof before);
    oLocatePlayer(self, nullptr, cmd, ip);
    const float* p = (const float*)(uintptr_t)g_params;
    const int* n = (const int*)(uintptr_t)g_params;
    if (!n[three ? 7 : 5]) return;            // no marker shown there
    uint8_t* car = PlayerCar(PlayerPed());
    if (!car) return;
    float x = p[1], y = p[2], dx = p[three ? 4 : 3], dy = p[three ? 5 : 4];
    const float* at = (const float*)(car + 0x34);
    bool in = fabsf(at[0] - x) <= dx && fabsf(at[1] - y) <= dy && (!three || fabsf(at[2] - p[3]) <= p[6]);
    static float doneX, doneY; static bool done;
    bool same = done && doneX == x && doneY == y;
    if (!in) { if (same) done = false; return; }
    if (same) return;
    float* v = (float*)(car + SpeedOff());
    float speed = CarSpeed(car), keep = speed < 0.06f ? 0.0f : 0.7f;
    for (int i = 0; i < 6; i++) if (i != 2) v[i] *= keep;   // the turn speed comes right after the move speed; falling stays
    if (keep > 0) return;
    // as good as stopped (the accelerator may still be held): the script gets its "yes"
    done = true; doneX = x; doneY = y;
    memcpy(self, before, sizeof before);
    g_countsAsStopped = true;
    oLocatePlayer(self, nullptr, cmd, ip);
    g_countsAsStopped = false;
}
static uint32_t g_stoppedFn;
static bool LocateMarkers(const Image& img)
{
    g_locateFn = img.One("53 56 57 55 83 EC 30 8B 7C 24 44 8B 74 24 48 C6 44 24 04 00 8D 87 0B FF FF FF");
    if (!g_locateFn || img.B(g_locateFn + 0x4A) != 0x8B || img.B(g_locateFn + 0x4B) != 0x35) return false;
    g_params = img.U32(g_locateFn + 0x4C);
    if (img.B(g_locateFn + 0x70) != 0x56 || img.B(g_locateFn + 0x71) != 0xE8) return false;   // push esi / call IsPlayerStopped
    g_stoppedFn = CallTo(img, g_locateFn + 0x71);
    return img.Has(g_params, 64);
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
static void (__fastcall* oAddComment)(void*, void*, void*);
static void __fastcall AddComment(void* self, void*, void* comment)
{
    if (!VoiceFree()) return;
    VoiceUsed();
    oAddComment(self, nullptr, comment);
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
    // owner, 2026-12-18: III a little too bright (1.12 -> 1.08), SA still too dim (1.2 -> 1.35); VC's brightness is right
    float base = g_key == "gtavc" ? 1.28f : g_key == "gtasa" ? 1.35f : 1.08f;
    return 1.0f / (base * powf(1.67f, (step - 8) / 8));
}
// Washed out (owner, 2026-12-18, III, VC and SA, on an OLED and an office IPS screen; again in v0.21: "vibrant colours, natural contrast,
// everything visible at night, SA not oversaturated"): the brightness lift flattens the picture, so it also gets a black level (the PS2
// colour filter lifts the blacks), an S-curve that leaves the darkest part alone (crt.hlsl), and vibrance (grey-ish colours more,
// strong ones hardly). Only the game's picture: the HUD, radar, map and menus are drawn after it, as the game made them.
void PictureGrade(float& contrast, float& vibrance, float& black)   // crt.cpp
{
    contrast = vibrance = black = 0;
    if (!g_brightOn) return;
    contrast = g_key == "gtasa" ? 0.35f : 0.4f;
    vibrance = g_key == "gtasa" ? 0.25f : g_key == "gta3" ? 0.15f : 0.35f;   // owner, 2026-12-18: III too saturated with 0.35
    black = g_key == "gtasa" ? 0.015f : 0.02f;
}

// The call to Render2dStuff right after TheCamera.RenderMotionBlur in Idle: the picture is graded there, before the HUD
void CrtBeforeHud();   // crt.cpp
extern bool g_preHud;
typedef void(__cdecl* VoidFn)();
static VoidFn o2d;
static void __cdecl Before2d() { CrtBeforeHud(); o2d(); }

// ------------------------------------------------------------------
// Quick load: only the loading screen is seen
// ------------------------------------------------------------------
// From the start until the save is loading the frames are black (splash screens, a flash of the menu); the first frames shown
// are the loading screen's. San Andreas: its two films never open (Windows isn't asked for the film player), and the loading
// screen starts with its first picture and the bar instead of the copyright picture, which a fast disk never got past.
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
    if (!g_qlArmed) return false;
    if (!g_qlSet) return true;
    return g_coverLeft-- > 0;
}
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
const wchar_t* OverlayText()
{
    if (!MenuOpen()) return nullptr;
    int page = MenuPage();
    if (page == g_menu.mapPage && g_key == "gta3")
        return L"Move: left mouse or arrows     Zoom: wheel     Marker: right mouse or T     Back: Esc";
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
    if (now && now != last) g_fillFrom = GetTickCount() | 1;
    last = now;
}

// ------------------------------------------------------------------
// III and Vice City: scenes the games don't let you skip (owner, 2026-12-17)
// ------------------------------------------------------------------
// Dialogue scenes played by the mission script, with black bars but no cutscene: Enter, Space or the left mouse button ends the line being
// spoken (its sound track goes to its end, so the script goes on by itself) and lets time run as fast as the game allows until the
// bars are gone. The script itself runs untouched, so nothing it sets up is missed.
static uint32_t g_bars, g_timeScale;
static void SkipScene(bool menu)
{
    static bool on, held;
    static DWORD since;
    if (!g_bars || !g_timeScale || !g_streams) return;
    float* scale = (float*)(uintptr_t)g_timeScale;
    bool scene = !menu && PlayerPed() && *(uint8_t*)(uintptr_t)g_bars && !(g_csRunning && *(uint8_t*)(uintptr_t)g_csRunning);
    bool key = GetForegroundWindow() == g_window && ((GetAsyncKeyState(VK_RETURN) | GetAsyncKeyState(VK_SPACE) | GetAsyncKeyState(VK_LBUTTON)) & 0x8000);
    bool press = key && !held && !SkipBlocked();
    held = key;
    static DWORD began;
    if (!scene) { began = 0; if (on) { on = false; *scale = 1.0f; } return; }
    DWORD now = GetTickCount();
    if (!began) began = now;
    if (!on && press && now - began > 400 && *scale == 1.0f) { on = true; since = now; static bool told; if (!told) { told = true; Log("Scene skipped"); } }
    if (!on) return;
    if (now - since > 60000) { on = false; *scale = 1.0f; return; }   // a scene that waits for something else
    *scale = 2.0f;   // CTimer takes 60 ms a frame at most: nearly twice as fast
    static int (__stdcall* status)(void*);
    static void (__stdcall* where)(void*, int*, int*);
    static void (__stdcall* go)(void*, int);
    if (!go)
    {
        HMODULE m = GetModuleHandleA("mss32.dll");
        if (!m) return;
        status = (int (__stdcall*)(void*))GetProcAddress(m, "_AIL_stream_status@4");
        where = (void (__stdcall*)(void*, int*, int*))GetProcAddress(m, "_AIL_stream_ms_position@12");
        go = (void (__stdcall*)(void*, int))GetProcAddress(m, "_AIL_set_stream_ms_position@8");
        if (!status || !where || !go) { g_timeScale = 0; *scale = 1.0f; Log("Scene skip: mss32's stream calls not found"); return; }
    }
    for (int i = 1; i <= (g_key == "gtavc" ? 2 : 1); i++)   // stream 0 is the music
    {
        void* s = *(void**)(uintptr_t)(g_streams + 4 * i);
        int total = 0, at = 0;
        if (!s || status(s) != 4) continue;
        where(s, &total, &at);
        if (total > 200 && at > 60 && at < total - 150) go(s, total - 100);
    }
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
static int __cdecl Car3(void* zone, void* pos, int* cls) { int m = -1; for (int i = 0; i < 8; i++) { m = oCar3(zone, pos, cls); if (!g_cars.Has(m)) break; } return g_cars.pick = m; }
static int (__cdecl* oCar2)(void*, int*);
static int __cdecl Car2(void* zone, int* cls) { int m = -1; for (int i = 0; i < 8; i++) { m = oCar2(zone, cls); if (!g_cars.Has(m)) break; } return g_cars.pick = m; }
static int (__cdecl* oCar1)(int*);
static int __cdecl Car1(int* cls) { int m = -1; for (int i = 0; i < 8; i++) { m = oCar1(cls); if (!g_cars.Has(m)) break; } return g_cars.pick = m; }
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
    if (g_radioHeld && (!open || MenuPage() == 3)) { if (open) { ReleaseRadio(); oMusicMode(g_music, nullptr, 0); } else if (GetTickCount() - g_menuTick > 500) ReleaseRadio(); }
    PlayerSeen();
    SkipScene(open);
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
// g_camCloser.
struct StringAt { uint32_t src = 0, max = 0, zoom = 0; };
static StringAt g_str;
static const float g_camLift = 0.27f, g_camNear = 1.4f, g_camCloser = 0.81f;
typedef void(__fastcall* StringFn)(uint8_t*, void*, float*, float);
static StringFn oString;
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
    if (len > 0.001f && *max > 1.0f && *max < 60.0f) { src[0] = target[0] + dx / len * *max; src[1] = target[1] + dy / len * *max; }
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

static void BuildPlay(std::vector<Tweak>& list)
{
    auto idx = [&]() { return list.size() - 1; };
    auto add = [&](const char* name, bool late) { list.push_back(Tweak()); list.back().Name = name; list.back().Late = late; return idx(); };
    auto hook = [&](const char* name, std::function<uint32_t(const Image&)> find, void* to, void** original) {
        size_t i = add(name, true);
        list[i].Locate = [i, find](const Image& img) { uint32_t a = find(img); return a && Set(g_tweaks[i], a); };
        list[i].Apply = [to, original](const Tweak& t) { return HookFn(t.Address, to, original); };
    };
    bool iii = g_key == "gta3", vc = g_key == "gtavc", sa = g_key == "gtasa";

    { size_t i = add("Pause menu on alt-tab", true);
      list[i].Locate = [i](const Image& img) { return LocateMenu(img) && Set(g_tweaks[i], g_menu.menu); };
      list[i].Apply = [](const Tweak&) { g_menuKnown = true; return true; }; }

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
        size_t k = add("Cars stop by themselves in markers", true);
        list[k].Locate = [k](const Image& img) { return LocateMarkers(img) && Set(g_tweaks[k], g_locateFn); };
        list[k].Apply = [](const Tweak& t) { return HookFn(g_stoppedFn, (void*)&IsStopped, (void**)&oIsStopped) && HookFn(t.Address, (void*)&LocatePlayer, (void**)&oLocatePlayer); };
        hook("Fewer voices at once", [](const Image& img) { return img.One("53 56 89 CB 57 83 EC 10 8B 74 24 20 0F B6 93 8A 04 00 00"); }, (void*)&AddComment, (void**)&oAddComment);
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
        size_t sk = add("Scenes without a skip can be skipped", true);
        list[sk].Locate = [sk, vc](const Image& img) {
            uint32_t bars = vc ? g_wideReal : Var(img, 0x6FACF8 + 0x70, 2), scale = Var(img, vc ? 0x97F264 : 0x8F2C20, 3);
            if (!bars || !scale || *(float*)(uintptr_t)scale != 1.0f) return false;
            g_bars = bars; g_timeScale = scale;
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

    size_t g2 = add("Colours under the HUD", true);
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
