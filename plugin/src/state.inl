// Part of tweaks.cpp. What the games forget: the player's car, its radio, the wanted level. Used by Retry mission (back as he was when the mission
// started) and by the autosave (a small file beside it, "autosave.cte": the games' own saves hold no car outside a garage).
//
// Everything is done with the games' own mission-script commands, the same numbers in all three (create a car, colour it, put him in it, set the
// time...): one command at a time through CRunningScript::ProcessOneCommand, with a script of ours that only holds that command.

static uint32_t g_step, g_space;   // ProcessOneCommand; CTheScripts::ScriptSpace (III and VC count a script's place from there)
static bool Run(uint16_t op, std::initializer_list<uint32_t> in, uint32_t* out = nullptr)
{
    if (!g_step) return false;
    alignas(16) static uint8_t script[0x100]; static uint8_t code[64];
    memset(script, 0, sizeof script);
    uint32_t* local = (uint32_t*)(script + (g_as.sa ? 0x3C : 0x30));   // every value goes through the script's own variables: exact, unlike III's short numbers
    int n = 0, i = 0;
    code[n++] = (uint8_t)op; code[n++] = (uint8_t)(op >> 8);
    for (uint32_t v : in) { local[i] = v; code[n++] = 3; code[n++] = (uint8_t)i; code[n++] = 0; i++; }
    int first = i;
    if (out) for (int k = 0; k < (op == 0xBF ? 2 : 1); k++) { code[n++] = 3; code[n++] = (uint8_t)i; code[n++] = 0; i++; }
    if (g_as.sa) { *(uint8_t**)(script + 0x10) = code; *(uint8_t**)(script + 0x14) = code; } else *(uint32_t*)(script + 0x10) = (uint32_t)(uintptr_t)code - g_space;
    ((char (__fastcall*)(void*, void*))(uintptr_t)g_step)(script, nullptr);
    if (out) { out[0] = local[first]; if (op == 0xBF) out[1] = local[first + 1]; }
    return true;
}
static uint32_t g_fixFn;
static uint32_t Bits(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static bool LocateScript(const Image& img)
{
    bool vc = g_key == "gtavc";
    uint32_t f = g_as.sa ? 0x469EB0 : vc ? 0x44FBE0 : 0x439500;
    if (img.B(f) != 0x66 || img.B(f + 1) != 0xFF || img.B(f + 2) != 0x05) return false;
    if (g_as.sa) { if (img.B(f + 7) != 0x8B || img.B(f + 9) != 0x14) return false; }
    else { if (Fn(img, f, 1) == 0 || img.B(f + 7) != 0x8B || img.B(f + 9) != 0x10) return false; g_space = img.U32(f + 13); if (!img.Has(g_space, 4)) return false; }
    g_step = f;
    if (!g_as.sa)   // CAutomobile::Fix, as the spray shop does it
    {
        uint32_t fix = vc ? 0x588530 : 0x53C240; static const uint8_t is[] = { 0x53, 0x55, 0x89, 0xCB, 0x83, 0xEC, 0x48 };
        auto b = (Pristine().Data.empty() ? img : Pristine()).At(fix, sizeof is);
        g_fixFn = b.size() == sizeof is && !memcmp(b.data(), is, sizeof is) ? fix : 0;
    }
    return true;
}

struct CarState { int known, model, colour[2], health, radio, paint; float x, y, z, heading; short parts[15]; };
static int CarKind(uint8_t* car) { return *(int*)(car + (g_as.sa ? 0x594 : g_as.iiiReturns ? 0x284 : 0x29C)); }
static const float* PlaceOf(uint8_t* e)
{
    if (!g_as.sa) return (float*)(e + 0x34);
    uint8_t* m = *(uint8_t**)(e + 0x14);
    return (float*)(m ? m + 0x30 : e + 4);
}
static float HeadingOf(uint8_t* e)   // the games' degrees: 0 = north, 90 = west
{
    uint8_t* m = g_as.sa ? *(uint8_t**)(e + 0x14) : e + 4;
    if (!m) return *(float*)(e + 0x10) * 57.29578f;
    float* f = (float*)(m + 0x10);
    float d = atan2f(-f[0], f[1]) * 57.29578f;
    return d < 0 ? d + 360 : d;
}
static uint32_t g_paintFn;           // SA: CVehicle::GetRemapIndex
static void SeeCar(uint8_t* car, CarState& s)
{
    int k = CarKind(car);
    if (g_as.sa ? k == 6 : k == 2) { s.known = 0; return; }   // trains
    const float* p = PlaceOf(car);
    s.known = 1; s.x = p[0]; s.y = p[1]; s.z = p[2]; s.heading = HeadingOf(car);
    s.model = *(short*)(car + (g_as.sa ? 0x22 : 0x5C));
    uint8_t* c = car + (g_as.sa ? 0x434 : g_as.iiiReturns ? 0x19C : 0x1A0);
    s.colour[0] = c[0]; s.colour[1] = c[1];
    s.health = (int)*(float*)(car + (g_as.sa ? 0x4C0 : g_as.iiiReturns ? 0x200 : 0x204));
    s.radio = g_as.sa ? -1 : car[g_as.iiiReturns ? 0x229 : 0x23C];
    s.paint = -1;
    if (g_as.sa) memcpy(s.parts, car + 0x43A, sizeof s.parts); else memset(s.parts, 0xFF, sizeof s.parts);
}
static uint8_t* CarOf(uint32_t handle)   // III, VC
{
    if (g_as.sa || !g_ask[4].get || !g_ask[4].pool) return nullptr;
    return ((PoolGetFn)(uintptr_t)g_ask[4].get)(*(void**)(uintptr_t)g_ask[4].pool, nullptr, (int)handle);
}
// III, VC: the parked car nearest to a spot: nobody at the wheel, no farther than "within"
static uint8_t* ParkedCar(float x, float y, float within, uint32_t* handle = nullptr)
{
    if (g_as.sa || !g_ask[4].get || !g_ask[4].pool) return nullptr;
    uint8_t* pool = *(uint8_t**)(uintptr_t)g_ask[4].pool; if (!pool) return nullptr;
    const uint8_t* flags = *(const uint8_t**)(pool + 4); int size = *(int*)(pool + 8);
    uint8_t* best = nullptr; float d = within * within;
    for (int i = 0; flags && i < size && i < 1000; i++)
    {
        if (flags[i] & 0x80) continue;                                                    // a free place
        uint32_t h = (uint32_t)i << 8 | flags[i];
        uint8_t* car = CarOf(h);
        if (!car || CarKind(car) != 0 || *(void**)(car + (g_as.iiiReturns ? 0x1A4 : 0x1A8))) continue;   // the driver
        const float* p = PlaceOf(car); float e = (p[0] - x) * (p[0] - x) + (p[1] - y) * (p[1] - y);
        if (e < d) { d = e; best = car; if (handle) *handle = h; }
    }
    return best;
}
// "Fresh start" (the launcher's, CTE_FRESH; owner, 2027-01-01: "the games are hard and tedious without this"): after every load and every retry he has
// full health and armour, no police and a repaired car. Ammunition, money and time stay as they were saved.
static bool g_fresh = true;
static void MakeCar(const CarState& s, bool sit)
{
    if (!s.known || s.model <= 0) return;
    uint32_t there = 0;
    if (uint8_t* c = ParkedCar(s.x, s.y, 3, &there))   // it's still there. Never taken away and made again: the opening's script holds on to VC's first car
    {
        if (g_fresh && *(short*)(c + 0x5C) == s.model)
        {
            Run(0x224, { there, 1000 });
            if (g_fixFn && *(void**)(c + 0x4C)) ((void (__fastcall*)(void*, void*))(uintptr_t)g_fixFn)(c, nullptr);   // +0x4C: it has a model
        }
        uint32_t who = 0;
        if (sit) { Run(0x1F5, { 0 }, &who); Run(0x36A, { who, there }); }
        return;
    }
    uint32_t car = 0, me = 0;
    Run(0x247, { (uint32_t)s.model }); Run(0x38B, {});                                   // its model, now
    if (!Run(0xA5, { (uint32_t)s.model, Bits(s.x), Bits(s.y), Bits(s.z - 0.6f) }, &car) || !car || car == 0xFFFFFFFF) return;
    Run(0x175, { car, Bits(s.heading) });
    Run(0x229, { car, (uint32_t)s.colour[0], (uint32_t)s.colour[1] });
    Run(0x224, { car, (uint32_t)(g_fresh ? 1000 : s.health < 300 ? 300 : s.health) });    // under 250 it would burn
    if (g_as.sa)
    {
        for (short part : s.parts) if (part > 0) { uint32_t p = (uint32_t)part, was; Run(0x6E9, { p }); Run(0x38B, {}); Run(0x6E7, { car, p }, &was); Run(0x6EB, { p }); }
        if (s.paint >= 0) Run(0x6ED, { car, (uint32_t)s.paint });
    }
    if (uint8_t* c = CarOf(car)) if (s.radio >= 0) c[g_as.iiiReturns ? 0x229 : 0x23C] = (uint8_t)s.radio;
    if (sit) { Run(0x1F5, { 0 }, &me); Run(0x36A, { me, car }); }
    Run(0x1C3, { car }); Run(0x249, { (uint32_t)s.model });                               // an ordinary car again, not a mission's
}

// His last car: where he left it, for as long as he stays near
static CarState g_car;
static uint8_t* g_carIs; static uint8_t g_carId;
// The byte of a car's place in the vehicle pool: another number, or 80h set, once that car is gone
static const uint8_t* CarPlace(uint8_t* car)
{
    uint8_t* pool = *(uint8_t**)(uintptr_t)(g_as.sa ? 0xB74494 : g_ask[4].pool); if (!pool) return nullptr;
    int size = g_as.sa ? 0xA18 : g_as.iiiReturns ? 0x5A8 : 0x5DC, i = (int)(car - *(uint8_t**)pool);
    return i >= 0 && i % size == 0 && i / size < *(int*)(pool + 8) ? *(const uint8_t**)(pool + 4) + i / size : nullptr;
}
// Once he's out of it: a car that blew up or burns isn't his to come back to. Up to v0.32.0 it was only looked at while he sat in it, so Mike
// Lips' Idaho stood there again after the bomb (owner, 2026-12-31). Pushed away or damaged: as it is now.
static void LeftCar()
{
    if (!g_carIs || !g_car.known || (g_as.sa ? false : !g_ask[4].pool)) return;
    const uint8_t* place = CarPlace(g_carIs);
    if (!place || *place != g_carId) { g_carIs = nullptr; return; }                       // the game took it away: where he left it, then
    int status = g_carIs[g_as.sa ? 0x36 : 0x50] >> 3; float health = *(float*)(g_carIs + (g_as.sa ? 0x4C0 : g_as.iiiReturns ? 0x200 : 0x204));
    if (status == 5 || health < 250) { g_car.known = 0; g_carIs = nullptr; return; }
    int paint = g_car.paint; SeeCar(g_carIs, g_car); g_car.paint = paint;
}
static void WatchCar(uint8_t* car)
{
    if (!car) { LeftCar(); return; }
    if (const uint8_t* place = (g_as.sa || g_ask[4].pool) ? CarPlace(car) : nullptr) g_carId = *place;
    if (car) { SeeCar(car, g_car); g_carIs = car; if (g_as.sa && g_paintFn && g_car.known) { static int again; static uint8_t* of; static int paint = -1; if (car != of || !again--) { of = car; again = 30; paint = ((int (__fastcall*)(void*, void*))(uintptr_t)g_paintFn)(car, nullptr); } g_car.paint = paint; } }
}
static bool Near(const CarState& c, float x, float y) { return c.known && (c.x - x) * (c.x - x) + (c.y - y) * (c.y - y) < 60 * 60; }

// ---- beside the autosave ----
struct Moment { uint32_t magic, size; float x, y, z, heading; int hour, minute, money, wanted, inCar, radio; CarState car; int tuned, station, second; int hand; };   // (hand: since v0.33.0; a file without it still counts)
static const uint32_t MomentMagic = 0x32455443;   // "CTE2"
// Vice City's opening: before it lets him go the script tunes the radio ("station, from second ..."), once; and its car stands there, never driven yet.
// Neither is in a save, nor did they survive being busted (owner, 2026-12-31: the car gone, no Michael Jackson).
static struct { bool known; int station, second; } g_tuned;
static uint32_t g_tuneFn; static void* g_tuner;
static void (__fastcall* oTune)(void*, void*, int, int);
static void __fastcall Tune(void* self, void*, int station, int second) { g_tuner = self; g_tuned = { true, station, second }; oTune(self, nullptr, station, second); }
static void TuneAgain() { if (g_tuned.known && oTune && g_tuner) oTune(g_tuner, nullptr, g_tuned.station, g_tuned.second); }
static bool Opening() { return !g_as.sa && !g_as.iiiReturns && g_as.missions && *(int*)(uintptr_t)g_as.missions == 0; }
static bool g_plain;   // CTE_PLAIN: the save crashed while loading; this time only the save, without what lies beside it
static wchar_t g_savesW[MAX_PATH];
static bool MomentFile(wchar_t* to)
{
    if (!g_savesW[0]) return false;
    return _snwprintf(to, MAX_PATH - 1, L"%ls\\%ls\\autosave.cte", g_savesW, g_as.sa ? L"GTA San Andreas User Files" : g_as.iiiReturns ? L"GTA3 User Files" : L"GTA Vice City User Files") > 0;
}
// The weapon in his hand (owner, 2027-01-01: the autosave and Retry mission gave them all back, but left him with his fists). By the weapon's number, set with
// the scripts' own command. In a car the games may have put a drive-by gun there, or nothing: what counts then is what he held on foot for a while
// before he got in; and when he comes back sitting in a car, he gets it once he's out of it.
static int HandOf(uint8_t* me);               // retry.inl: -1 = not known
static int g_hand = -1, g_handTo = -1; static DWORD g_handAt; static bool g_handWaits;
static void TakeWeapon(uint8_t* me, int type);
static void HandBack(int type) { g_handTo = type; g_handAt = 0; g_handWaits = false; }
static void WatchHand(uint8_t* me)
{
    static int seen = -1; static DWORD since;
    DWORD now = GetTickCount(); bool in = PlayerCar(me) != nullptr;
    if (g_handTo >= 0)
    {
        if (in) { g_handWaits = true; g_handAt = 0; return; }
        if (g_handWaits && !g_handAt) g_handAt = Stamp(now);
        if (g_handWaits && now - g_handAt < 700) return;
        g_hand = g_handTo; g_handTo = -1; TakeWeapon(me, g_hand);
        return;
    }
    if (in) { seen = -1; return; }
    int hand = HandOf(me);
    if (hand != seen) { seen = hand; since = now; }
    if (hand >= 0 && (g_hand < 0 || now - since > 2500)) g_hand = hand;
}
static void Now(Moment& m, uint8_t* me)
{
    memset(&m, 0, sizeof m); m.magic = MomentMagic; m.size = sizeof m; m.radio = -1;
    uint8_t* car = PlayerCar(me);
    const float* p = PlaceOf(me);
    m.x = p[0]; m.y = p[1]; m.z = p[2]; m.heading = HeadingOf(me);
    uint32_t t[2] = {}, v = 0;
    Run(0xBF, {}, t); m.hour = (int)t[0]; m.minute = (int)t[1];
    if (Run(0x10B, { 0 }, &v)) m.money = (int)v;
    v = 0; if (Run(0x1C0, { 0 }, &v)) m.wanted = (int)v;
    if (g_as.sa && car && Run(0x51E, {}, &v)) m.radio = (int)v;
    m.inCar = car != nullptr;
    m.hand = g_handTo >= 0 ? g_handTo : car ? g_hand : HandOf(me);
    if (Near(g_car, m.x, m.y)) m.car = g_car;
    else if (Opening()) { if (uint8_t* parked = ParkedCar(m.x, m.y, 25)) SeeCar(parked, m.car); }
    if (Opening() && g_tuned.known) { m.tuned = 1; m.station = g_tuned.station; m.second = g_tuned.second; }
}
static void KeepMoment(uint8_t* me)
{
    wchar_t path[MAX_PATH] = L""; Moment m;
    if (!g_step || !MomentFile(path)) return;
    Now(m, me);
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { Log("Autosave: couldn't write its car and radio"); return; }
    DWORD n; WriteFile(f, &m, sizeof m, &n, nullptr); CloseHandle(f);
}
// After a game was loaded: is it that autosave (same place, same time, same money)? Then the rest comes back
static bool g_loaded = true;   // also at the start: a quick load can be done before our hook on it is there
static DWORD g_radioAt; static int g_radioTo;
static void GameBegins();   // reload.inl
static void Whole(uint8_t* me);   // retry.inl
static void StateLoaded() { g_loaded = true; g_hand = g_handTo = -1; g_tuned.known = false; g_carIs = nullptr; GameBegins(); g_doing = "loading a game"; }
// (from the game's own frame, after its scripts: never while a loading screen is up)
static void MomentBack()
{
    uint8_t* me = PlayerPed();
    if (!me) return;
    if (g_radioAt && GetTickCount() - g_radioAt > 1500) { g_radioAt = 0; if (PlayerCar(me)) Run(0x41E, { (uint32_t)g_radioTo }); }
    if (!g_loaded) return;
    static int frames; if (++frames < 3) return;
    frames = 0; g_loaded = false; g_car.known = 0; g_doing = "playing";
    if (g_fresh && g_thisSlot) Whole(me);            // (slot 0: a new game)
    wchar_t path[MAX_PATH] = L""; Moment was, now;
    if (g_plain || !g_step || !MomentFile(path)) return;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD n = 0; bool ok = ReadFile(f, &was, sizeof was, &n, nullptr) && n == was.size && was.magic == MomentMagic && (n == sizeof was || n == offsetof(Moment, hand)); CloseHandle(f);
    if (ok && n != sizeof was) was.hand = -1;
    if (!ok) return;
    Now(now, me);
    int minutes = (now.hour * 60 + now.minute) - (was.hour * 60 + was.minute);
    if (fabsf(now.x - was.x) > 2 || fabsf(now.y - was.y) > 2 || now.money != was.money || minutes < 0 || minutes > 2) return;
    g_doing = "putting his car and radio back";
    g_car = was.car;
    MakeCar(was.car, was.inCar != 0);
    uint32_t ped = 0;
    if (!was.inCar && Run(0x1F5, { 0 }, &ped)) Run(0x173, { ped, Bits(was.heading) });
    if (was.wanted > 0 && !g_fresh) Run(0x10D, { 0, (uint32_t)was.wanted });
    HandBack(was.hand);
    if (was.radio >= 0) { g_radioTo = was.radio; g_radioAt = Stamp(GetTickCount()); }
    if (was.tuned) { g_tuned = { true, was.station, was.second }; if (g_music && !g_tuner) g_tuner = g_music; TuneAgain(); }
    g_doing = "playing";
    Log("Autosave: back as it was%s", was.car.known ? ", car included" : "");
}
