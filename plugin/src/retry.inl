// Part of tweaks.cpp. Retry mission (owner, 2026-12-31: always, no question; as he was when it started, his car too; never a hospital or police
// station after a mission).
//
// However a mission fails (wasted, busted, or the script says M_FAIL), he's back in its marker a moment later and it starts again. The only
// way out of a mission is to load a save (or the launcher's switch).
//
// The way back is the games' own fourth player state, "failed critical mission" (III's 8-Ball uses it): fade out, wake up, load the world there; unlike
// wasted and busted it takes no money, no weapons and no time (read in all three .exe files). It asks
// CRestart::FindClosestPoliceRestartPoint for the place: ours is the answer. Ammunition, weapons, armour, money, the time of day and his car
// come back after it (state.inl); a mission begun in a car: he sits in it.
//
// Before the first mission of a new game he isn't on one yet, but it's no different for him (owner, 2026-12-31: busted in VC on the way to the
// hotel, police station): III and VC, while no mission has been passed, the place is where the opening let him go.
//
// Not touched: taxi, ambulance, vigilante and the like (begun in a vehicle, and no M_FAIL). A mission that restarts itself (state 3 set by
// its script) keeps its own place.
struct Crumb { float x, y, z; int level; };
struct RetryAt
{
    uint32_t police = 0, overridden = 0;
    uint32_t area = 0;               // VC, SA: CGame::currArea (0 = outdoors)
    uint32_t level = 0, sort = 0;    // III: CGame::currLevel, CCollision::SortOutCollisionAfterLoad (the ground of another island)
    uint32_t time = 0;               // CTimer's milliseconds
    uint32_t since = 0;              // III, VC: offset of m_nWBTime in the player's info
    uint32_t saState = 0, saSince = 0, darkel = 0;
    uint32_t big = 0, text = 0, get = 0;   // CMessages::AddBigMessage, TheText, CText::Get
    uint32_t give = 0, request = 0, load = 0, info = 0;   // CPed::GiveWeapon, CStreaming::RequestModel / LoadAllRequestedModels, GetWeaponInfo
    int guns = 0, slots = 0, size = 0, armour = 0, model = 0;
};
static RetryAt g_rt;
static bool g_retry = true, g_retryOn;                // CTE_RETRY; applied
static Crumb g_lastOut; static bool g_haveOut;        // where he was last, outdoors
static Crumb g_start; static float g_heading;         // where it started
static Moment g_then;                                 // time and money then
static CarState g_carThen;
static bool g_haveStart, g_wasOnMission, g_inCar;
static bool g_early;                                  // no mission passed yet, and a place to go back to
static bool g_failSaid;                               // M_FAIL was shown in this mission
enum { RetryNone, RetryEnds, RetryGo };               // nothing; failed, its script is still ending; on the way back
static int g_rtStep; static bool g_rtDown;            // down = dead or busted
static DWORD g_rtSince;
static struct { int type, clip, total; } g_guns[13]; static float g_armour;

static void ForgetWay() { g_haveOut = false; }
static uint8_t* Info() { return (uint8_t*)(uintptr_t)(g_as.players + *(uint8_t*)(uintptr_t)g_as.focus * g_as.stride); }
static int* Gun(uint8_t* ped, int i) { return (int*)(ped + g_rt.guns + i * g_rt.size); }   // type, state, clip, total

// III, VC: from the moment he's taken back until the mission runs again the games' own faded-out picture stays, and the game runs twice as fast: no
// second of him standing in the marker (owner, 2026-12-31). In III a fade to black ends on its loading picture (CCamera::SetFadeColour with 0, 0, 0),
// in VC on black; v0.29.0 put black over both, which broke III's transition ("too janky"). So: CDraw::FadeValue stays at 255 while the fade is
// drawn, and gets its own value back at the end of the frame (left at 255 the games would never clear it). Afterwards it goes over into the fade the
// game has by then. Given up after 3.5 s: then the mission doesn't start by itself.
static uint32_t g_fade;                                  // CDraw::FadeValue, a byte
static uint8_t g_fadeOwn; static bool g_fadeSet; static DWORD g_fadeLetGo;
static bool FadeHolds() { return g_fade && g_preHud; }   // the call before the HUD is ours: that's where it's set
static void HoldFade()
{
    if (!g_fade || g_fadeSet) return;
    uint8_t& now = *(uint8_t*)(uintptr_t)g_fade;
    int least = 0;
    if (g_blackSince) least = 255;
    else if (g_fadeLetGo) { DWORD t = GetTickCount() - g_fadeLetGo; if (t < 500) least = 255 - (int)(t * 255 / 500); else g_fadeLetGo = 0; }
    if (now >= least) return;
    g_fadeOwn = now; g_fadeSet = true; now = (uint8_t)least;
}
static void FadeBack() { if (g_fadeSet) { g_fadeSet = false; *(uint8_t*)(uintptr_t)g_fade = g_fadeOwn; } }
static bool g_scripted;                               // the mission's script itself sends him back (state 3)
static DWORD g_blackEnds;
static void Black(bool on)
{
    if (on == (g_blackSince != 0)) return;
    g_blackSince = on ? Stamp(GetTickCount()) : 0; g_blackEnds = 0; g_fadeLetGo = on ? 0 : Stamp(GetTickCount());
    if (g_timeScale) *(float*)(uintptr_t)g_timeScale = on ? 2.0f : 1.0f;
}
static void BlackFrame(bool mission)
{
    if (!g_blackSince) return;
    DWORD now = GetTickCount();
    if (mission && !g_blackEnds) g_blackEnds = (now + 120) | 1;       // its own black picture is there by now
    if ((g_blackEnds && (LONG)(now - g_blackEnds) >= 0) || now - g_blackSince > 3500) Black(false);
    else if (g_timeScale) *(float*)(uintptr_t)g_timeScale = 2.0f;
}
static void MissionStarts(uint8_t* me, bool inCar)
{
    g_failSaid = false; g_inCar = inCar;
    for (int i = 0; i < g_rt.slots; i++) { int* w = Gun(me, i); g_guns[i].type = w[0]; g_guns[i].clip = w[2]; g_guns[i].total = w[3]; }
    g_armour = *(float*)(me + g_rt.armour);
    if (!g_haveOut && !(g_rt.area && *(int*)(uintptr_t)g_rt.area != 0))   // begun in the first moment after a load: where he is now
    {
        const float* p = PlaceOf(inCar ? PlayerCar(me) : me);
        g_lastOut = { p[0], p[1], p[2] - (inCar ? 0.4f : 0.8f), g_rt.level ? *(int*)(uintptr_t)g_rt.level : 0 }; g_haveOut = true;
    }
    g_haveStart = g_haveOut;
    if (!g_haveOut) return;
    g_start = g_lastOut;
    if (!inCar && g_asked.at && GetTickCount() - g_asked.at < 5000 && fabsf(g_asked.x - g_start.x) < 6 && fabsf(g_asked.y - g_start.y) < 6)
    { g_start.x = g_asked.x; g_start.y = g_asked.y; }       // the middle of its marker
    g_heading = HeadingOf(inCar ? PlayerCar(me) : me);
    if (g_step) Now(g_then, me);
    g_carThen = g_car; if (!Near(g_car, g_start.x, g_start.y)) g_carThen.known = 0;
    if (!g_carThen.known && Opening()) { if (uint8_t* parked = ParkedCar(g_start.x, g_start.y, 25)) SeeCar(parked, g_carThen); }
}
static int HandOf(uint8_t* me)
{
    if (!g_rt.slots) return -1;
    int i = me[g_as.sa ? 0x718 : g_as.iiiReturns ? 0x498 : 0x504];   // m_nActiveWeaponSlot, m_currentWeapon
    return i < g_rt.slots ? Gun(me, i)[0] : -1;
}
static void TakeWeapon(uint8_t* me, int type)
{
    bool has = type == 0;
    for (int i = 0; i < g_rt.slots; i++) has = has || Gun(me, i)[0] == type;
    if (!has || HandOf(me) == type) return;
    uint32_t ped = 0;
    if (!g_as.sa) Run(0x1B8, { 0, (uint32_t)type });                                     // SET_CURRENT_PLAYER_WEAPON
    else if (Run(0x1F5, { 0 }, &ped)) Run(0x1B9, { ped, (uint32_t)type });               // SET_CURRENT_CHAR_WEAPON
}
// What he had when the mission started, if it's less now
static void GiveBack(uint8_t* me)
{
    if (*(float*)(me + g_rt.armour) < g_armour) *(float*)(me + g_rt.armour) = g_armour;
    for (int i = 0; i < g_rt.slots; i++)
    {
        int* w = Gun(me, i); const auto& had = g_guns[i];
        if (had.type <= 0 || had.total < 0) continue;
        if (w[0] != had.type)
        {
            uint8_t* what = g_as.sa ? ((uint8_t* (__cdecl*)(int, int))(uintptr_t)g_rt.info)(had.type, 1) : ((uint8_t* (__cdecl*)(int))(uintptr_t)g_rt.info)(had.type);
            bool asked = false;
            for (int m = 0; g_rt.model && m < 2; m++)
            {
                int id = *(int*)(what + g_rt.model + 4 * m);
                if (id > 0) { ((void (__cdecl*)(int, int))(uintptr_t)g_rt.request)(id, 0x14); asked = true; }   // the scripts' own flags would keep it for a mission
            }
            if (asked) ((void (__cdecl*)(int))(uintptr_t)g_rt.load)(0);
            if (g_key == "gta3") ((int (__fastcall*)(void*, void*, int, int))(uintptr_t)g_rt.give)(me, nullptr, had.type, had.total);
            else ((int (__fastcall*)(void*, void*, int, int, int))(uintptr_t)g_rt.give)(me, nullptr, had.type, had.total, 1);
            if (w[0] != had.type) continue;
        }
        if (w[3] < had.total) { w[3] = had.total; w[2] = had.clip; if (w[1] == 3) w[1] = 0; }   // 3 = out of ammunition, 0 = ready
    }
}
// Whole again, and nobody after him (owner, 2026-12-31 and 2027-01-01): after Retry mission and after every load, unless switched off (g_fresh). The
// most he can have: III 100, VC and SA the player's own maximum (their side missions and training raise it).
static void Whole(uint8_t* me)
{
    if (!me || !g_rt.armour) return;
    bool vc = g_key == "gtavc"; uint8_t* info = Info();
    float *armour = (float*)(me + g_rt.armour), *health = armour - (g_as.sa ? 2 : 1);          // SA has the maximum in between
    float most = g_as.sa ? health[1] : vc ? info[0x143] : 100, vest = g_as.sa ? info[0x150] : vc ? info[0x144] : 100;
    if (!(most >= 100 && most <= 250)) most = 100;
    if (!(vest >= 100 && vest <= 250)) vest = 100;
    if (*health < most) *health = most;
    if (*armour < vest) *armour = vest;
    Run(0x110, { 0 });                                                                        // CLEAR_WANTED_LEVEL
}
static uint32_t Now() { return *(uint32_t*)(uintptr_t)g_rt.time; }
static uint32_t& DownSince() { return g_as.sa ? *(uint32_t*)(uintptr_t)g_rt.saSince : *(uint32_t*)(Info() + g_rt.since); }
// The fade to the hospital comes 2048 ms (SA 3000 ms) after he went down: that moment stays ahead
static void HoldDown() { uint32_t most = g_as.sa ? 2500 : 1900, now = Now(); if (now - DownSince() > most) DownSince() = now - most; }
static void GoBack()
{
    g_rtStep = RetryGo; g_rtSince = GetTickCount();
    if (!g_rtDown) ((void (__cdecl*)())(uintptr_t)g_rt.darkel)();   // a rampage ends, as the games do for every other way
    Info()[g_as.wb] = 3;
    if (g_as.sa) *(uint8_t*)(uintptr_t)g_rt.saState = 3;
    DownSince() = Now() - (g_as.sa ? 2950 : 2000);          // the fade starts right away
}
static void AllBack(uint8_t* me)
{
    GiveBack(me); if (g_fresh) Whole(me);
    if (!g_step || !g_haveStart) return;
    uint32_t money = 0;
    if (Run(0x10B, { 0 }, &money) && (int)money < g_then.money) Run(0x109, { 0, (uint32_t)(g_then.money - (int)money) });
    Run(0xC0, { (uint32_t)g_then.hour, (uint32_t)g_then.minute });
    g_car = g_carThen;
    MakeCar(g_carThen, g_inCar);
    HandBack(g_then.hand);
}
// Once a frame, on the game's thread
static void RetryFrame()
{
    if (!g_retryOn) return;
    uint8_t* me = PlayerPed();
    if (!me) { Black(false); ForgetWay(); g_haveStart = g_wasOnMission = g_failSaid = g_early = false; g_rtStep = RetryNone; return; }
    bool on = ((char (__cdecl*)())(uintptr_t)g_as.onMission)() != 0;
    uint8_t state = Info()[g_as.wb];   // 0 = playing, 1 = wasted, 2 = busted, 3 = failed critical mission
    uint8_t* car = PlayerCar(me);
    DWORD tick = GetTickCount();
    BlackFrame(on);

    bool none = g_as.missions && *(int*)(uintptr_t)g_as.missions == 0;
    if (!none) g_early = false;
    bool ended = !on && g_wasOnMission && !g_failSaid && !state;      // (the opening is a mission too)
    bool early = g_early && !on && !g_wasOnMission;

    if (on && !g_wasOnMission && !state)
    {
        MissionStarts(me, car != nullptr);
        if (g_rtStep != RetryGo) g_rtStep = RetryNone;     // a new one
    }
    static bool early0;
    static bool gaveUp;                          // this time as the game has it; the script itself sends him back (state 3)
    if (!state) { gaveUp = false; if (g_scripted) { g_scripted = false; GiveBack(me); if (g_fresh) Whole(me); if (g_haveStart) HandBack(g_then.hand); } }
    else if (state == 3 && g_rtStep != RetryGo && (on || g_wasOnMission)) g_scripted = true;
    // the script ends in the same frame or a little after he went down: the frame before counts too
    if (g_rtStep == RetryNone && (on || g_wasOnMission || early) && (state == 1 || state == 2) && !gaveUp) { g_rtStep = RetryEnds; g_rtDown = true; g_rtSince = tick; early0 = early; }
    else if (g_rtStep == RetryNone && !on && g_wasOnMission && g_failSaid && !state) { g_rtStep = RetryEnds; g_rtDown = false; g_rtSince = tick; }
    g_wasOnMission = on;

    if (g_rtStep == RetryEnds)
    {
        if (g_rtDown && state != 1 && state != 2) g_rtStep = RetryNone;       // the game went on by itself
        else if (!g_rtDown && state) { g_rtDown = state != 3; if (state == 3) g_rtStep = RetryNone; }   // killed meanwhile: it still counts
        if (g_rtDown && g_rtStep) HoldDown();
    }
    if (g_rtStep == RetryEnds && on && tick - g_rtSince > 8000) { g_rtStep = RetryNone; gaveUp = true; Log("Retry mission: the mission goes on, left to the game"); }
    if (g_rtStep == RetryEnds && !on && tick - g_rtSince > 1000)              // long enough to read "WASTED" or "MISSION FAILED!"
    {
        bool own = *(uint8_t*)(uintptr_t)g_rt.overridden != 0;
        if (g_inCar && !g_failSaid && !early0) g_rtStep = RetryNone;                     // taxi and the like: as the game has it
        else if (g_haveStart || (g_rtDown && own)) GoBack();                  // no start known: the mission's own place (III's first one)
        else { g_rtStep = RetryNone; Log("Retry mission: not possible, no place to go back to"); }
    }
    if (g_rtStep == RetryGo && !Info()[g_as.wb])   // read again: GoBack has just changed it
    {
        g_rtStep = RetryNone;
        AllBack(me);
        if (g_early) TuneAgain();
        Log("Retry mission: back at the start%s", g_carThen.known ? ", car included" : "");
    }

    if (on || state || g_rtStep == RetryGo || (g_rt.area && *(int*)(uintptr_t)g_rt.area != 0)) return;
    if (car && !OnWheels(car)) { ForgetWay(); return; }        // boats, helicopters, planes, trains: no ground known
    const float* p = PlaceOf(car ? car : me);
    Crumb now = { p[0], p[1], p[2] - (car ? 0.4f : 0.8f), g_rt.level ? *(int*)(uintptr_t)g_rt.level : 0 };   // the ground; the games add a metre
    g_lastOut = now; g_haveOut = true;
    static DWORD letGo;
    if (none && g_rtStep == RetryNone && (!g_early || ended)) { MissionStarts(me, car != nullptr); g_early = g_haveStart; letGo = tick; }
    else if (g_early && !g_carThen.known && !g_car.known && tick - letGo < 5000 && Opening()) { if (uint8_t* parked = ParkedCar(g_start.x, g_start.y, 25)) SeeCar(parked, g_carThen); }
}
static void RetryPlace(float* place, float* heading)
{
    ForgetWay();
    if (g_rtStep != RetryGo) { if (g_scripted && !g_as.sa) Black(true); return; }
    // San Andreas takes fat, muscle and respect from somebody who comes back with no health left
    if (g_as.sa) { float* health = (float*)(PlayerPed() + 0x540); if (*health <= 0) *health = 1; }
    if (!g_haveStart) return;
    if (!g_as.sa && !g_early && !g_inCar) Black(true);
    const Crumb& c = g_start;
    place[0] = c.x; place[1] = c.y; place[2] = c.z; *heading = g_heading;
    if (g_rt.level && c.level && *(int*)(uintptr_t)g_rt.level != c.level)
    {
        *(int*)(uintptr_t)g_rt.level = c.level;
        ((void (__cdecl*)())(uintptr_t)g_rt.sort)();
        Log("Retry mission: another island, its ground is loaded");
    }
}
// III, VC: (const CVector&, CVector*, float*); SA: (CVector, CVector&, float&). All cdecl. The games' own answer first: it also uses up the
// mission's "wake him here next time"
static void (__cdecl* oPolice)(const float*, float*, float*);
static void (__cdecl* oPoliceSa)(float, float, float, float*, float*);
static void __cdecl Police(const float* at, float* to, float* h) { oPolice(at, to, h); RetryPlace(to, h); }
static void __cdecl PoliceSa(float x, float y, float z, float* to, float* h) { oPoliceSa(x, y, z, to, h); RetryPlace(to, h); }
// "MISSION FAILED!": every mission shows it with the same text
static void (__cdecl* oBig)(void*, uint32_t, int);
static void __cdecl Big(void* text, uint32_t ms, int style)
{
    if (g_retryOn && text && text == ((void* (__fastcall*)(void*, void*, const char*))(uintptr_t)g_rt.get)((void*)(uintptr_t)g_rt.text, nullptr, "M_FAIL")) g_failSaid = true;
    oBig(text, ms, style);
}

// img: the .exe as it is on disk. In memory the Widescreen Fix jumps over the first bytes of III's SortOutCollisionAfterLoad once the game has
// started, and that was enough for "not applied" on the owner's PC (v0.25.0 to v0.26.1). The functions are called and hooked where they are:
// through that jump.
static bool LocateRetry(const Image& img)
{
    if (!g_as.onMission || !g_as.players) return false;
    RetryAt r;
    bool vc = g_key == "gtavc";
    if (g_as.sa)
    {
        r.police = Fn(img, 0x460A50, 2); r.area = Var(img, 0xB72914, 50);
        // CPlayerInfo::PlayerFailedCriticalMission: state, CGameLogic's state and time, then CDarkel; KillPlayer: the text and its message
        uint32_t f = img.One("8A 81 DC 00 00 00 84 C0 75 1C B0 03 88 81 DC 00 00 00 A2 ?? ?? ?? ?? A1 ?? ?? ?? ?? A3 ?? ?? ?? ?? E9");
        uint32_t k = img.One("C6 81 DC 00 00 00 01 E8 ?? ?? ?? ?? 68 ?? ?? ?? ?? B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? 6A 02 68 A0 0F 00 00 50 E8");
        if (!r.police || !r.area || !f || !k || img.B(r.police) != 0xA0) return false;
        r.overridden = img.U32(r.police + 1);
        r.saState = img.U32(f + 19); r.time = img.U32(f + 24); r.saSince = img.U32(f + 29);
        r.darkel = CallTo(img, k + 7); r.text = img.U32(k + 18); r.big = CallTo(img, k + 35);
        r.get = CallTo(img, k + 22);
        r.give = Fn(img, 0x5E6080, 40); r.request = Fn(img, 0x4087E0, 100); r.load = Fn(img, 0x40EA10, 30); r.info = Fn(img, 0x743C60, 100);
        r.guns = 0x5A0; r.slots = 13; r.size = 0x1C; r.armour = 0x548; r.model = 0x0C;
    }
    else
    {
        r.police = Fn(img, vc ? 0x442A10 : 0x436450, 2);
        // CPlayerInfo::ArrestPlayer: state and time, then CDarkel, the text and its message
        uint32_t f = vc ? img.One("80 B9 CC 00 00 00 00 75 43 C6 81 CC 00 00 00 02 A1 ?? ?? ?? ?? 89 81 D0 00 00 00")
                        : img.One("80 B9 D8 00 00 00 00 75 3C C6 81 D8 00 00 00 02 A1 ?? ?? ?? ?? 89 81 DC 00 00 00");
        if (!r.police || !f || img.B(r.police) != 0x53 || img.B(r.police + 0x11) != 0x80 || img.B(r.police + 0x12) != 0x3D) return false;
        r.overridden = img.U32(r.police + 0x13);
        r.time = img.U32(f + 17); r.since = img.U32(f + 23);
        uint32_t t = f + (vc ? 0x22 : 0x1B);
        r.darkel = CallTo(img, t); r.text = img.U32(t + 6); r.big = CallTo(img, t + 28);
        if (g_as.wb != (vc ? 0xCCu : 0xD8u) || img.B(t) != 0xE8 || img.B(t + 5) != 0xB9 || img.B(t + 28) != 0xE8) return false;
        r.get = CallTo(img, t + 15);
        if (vc) { r.area = Var(img, 0x978810, 30); if (!r.area) return false; }
        else
        {
            r.level = Var(img, 0x941514, 30); r.sort = Fn(img, 0x40B900, 4);
            if (!r.level || !r.sort || img.U32(r.sort + 1) != r.level) return false;
        }
        r.give = Fn(img, vc ? 0x4FFA30 : 0x4CF9B0, 20); r.request = Fn(img, vc ? 0x40E310 : 0x407EA0, 50); r.load = Fn(img, vc ? 0x40B5F0 : 0x40A440, 15);
        r.info = Fn(img, vc ? 0x5D5710 : 0x564FD0, 40);
        r.guns = vc ? 0x408 : 0x35C; r.slots = vc ? 10 : 13; r.size = 0x18; r.armour = vc ? 0x358 : 0x2C4; r.model = vc ? 0x54 : 0;   // III's weapons are always in memory
    }
    if (!img.Has(r.overridden, 1) || !img.Has(r.time, 4) || !r.darkel || !r.big || !r.get || !r.give || !r.request || !r.load || !r.info) return false;
    if (Keyed(r.police, 5) || Keyed(r.big, 5)) return false;
    if (!g_as.sa) g_fade = Var(img, vc ? 0xA10B16 : 0x95CD68, 8);
    g_rt = r;
    return true;
}
static bool ApplyRetry()
{
    bool ok = g_as.sa ? HookFn(g_rt.police, (void*)&PoliceSa, (void**)&oPoliceSa) : HookFn(g_rt.police, (void*)&Police, (void**)&oPolice);
    return g_retryOn = ok && HookFn(g_rt.big, (void*)&Big, (void**)&oBig);
}
