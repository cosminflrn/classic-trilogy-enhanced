// Part of tweaks.cpp. Calm traffic (all three) and a street with every kind of car the moment he spawns (III, VC). With City life on.

// ------------------------------------------------------------------
// Calm drivers (owner, 2026-12-31: "no scared drivers breaking the rules, they drive into him")
// ------------------------------------------------------------------
// Every car starts out waiting for others and for red lights (style 0). A shot, a hit or a long wait turns that into "avoid cars" (2) or "plough
// through" (3), often at the car's top speed, and the games never turn it back: such a driver runs every light until he's gone, and the longer he
// plays in one place the more of them there are. Now: never "plough through", never faster than he drove before, and once he has driven
// freely for 3 seconds he follows the rules again. A car that was stuck still gets out of the jam the games' way first. Left alone: police,
// ambulances and fire engines on duty, cars of a mission or locked by a script, whoever chases or has a goal (only "cruise" is touched).
// The places in the car (style, mission right after it, then the short action; the cruise speed) come from CCarAI::UpdateCarAI's own "stood
// for 30 seconds" code: III 0x41544A, VC 0x41BB47, SA 0x41FD62.
// Junctions (owner, 2026-12-31: "I still occasionally see traffic jams in intersections", III): polite cars that stand across each other's way wait for
// each other. The games' way out: after 15 s, only for two cars facing each other; after 30 s for one car in eight. Now (III, VC): whoever
// is first in line (nobody ahead in his own lane, no red light, no open bridge) and has stood for 5 s may drive around the others, as the games
// do it, one car at a time every 3 s within 30 m, so the knot comes apart; still stuck 4 s later he backs up a little first. Never a car
// next to the player, whom he'd bump into. After 3 s of driving he waits for others again (above).
struct CalmAt { uint32_t light = 0, bridge = 0, wake = 0; uint32_t pool = 0; int style = 0, cruise = 0, by = 0, flags = 0, driver = 0, status = 0; };
static CalmAt g_calm;
static uint32_t g_calmClock;   // CTimer's milliseconds, as the reversing above is timed
static bool g_calmOn;
struct Driver { uint8_t id, cruise; float freely, stood; bool tried; };
static Driver g_drivers[1024];
static const float g_calmAfter = 3.0f;
static bool LocateCalm(const Image& img)
{
    bool sa = g_key == "gtasa", vc = g_key == "gtavc";
    uint32_t m = img.One(sa ? "80 BE ?? ?? 00 00 01 75 ?? 56 E8 ?? ?? ?? ?? 83 C4 04 84 C0 75 ?? 56 E8 ?? ?? ?? ?? C6 86 ?? ?? 00 00 02 C6 86 ?? ?? 00 00 03"
                            : "80 BB ?? ?? 00 00 01 75 ?? 53 E8 ?? ?? ?? ?? 84 C0 59 75 ?? 8A 43 50 53 24 07 0C 18 88 43 50 E8 ?? ?? ?? ?? C6 83 ?? ?? 00 00 02 C6 83 ?? ?? 00 00 02");
    if (!m) return false;
    CalmAt c;
    int mission = (int)img.U32(m + 2), temp;
    c.style = (int)img.U32(m + (sa ? 30 : 38)); temp = (int)img.U32(m + (sa ? 37 : 45));
    if (mission != c.style + 1 || temp != c.style + 2 || c.style != (sa ? 0x3B9 : vc ? 0x155 : 0x159)) return false;
    if (!sa)
    {
        c.light = Fn(img, vc ? 0x465C10 : 0x455350, 3); c.bridge = CallTo(img, m + 10); c.wake = CallTo(img, m + 31);   // CTrafficLights; SwitchVehicleToRealPhysics
        if (!c.light || !img.Has(c.bridge, 16) || !img.Has(c.wake, 16)) return false;
    }
    c.cruise = c.style + (sa ? 0x17 : 0x0B);
    c.by = sa ? 0x4A4 : vc ? 0x1F8 : 0x1F4; c.flags = sa ? 0x428 : vc ? 0x1F9 : 0x1F5; c.driver = sa ? 0x460 : vc ? 0x1A8 : 0x1A4; c.status = sa ? 0x36 : 0x50;
    if (sa)
    {
        uint32_t p = img.One("8B 4C 24 04 8B 15 ?? ?? ?? ?? 53 56 8B 72 04 8B C1 C1 F8 08 8A 1C 30 5E 3A D9 5B 75 0B 8B 0A 69 C0 18 0A 00 00");   // GetVehicle
        if (!p) return false;
        c.pool = img.U32(p + 6);
    }
    else { if (!g_ask[4].pool && !LocateMarkers(img)) return false; c.pool = g_ask[4].pool; }
    if (!sa) { g_calmClock = img.U32(m + 51); if (img.B(m + 50) != 0xA1 || !img.Has(g_calmClock, 4)) return false; }
    if (!img.Has(c.pool, 4)) return false;
    g_calm = c;
    return true;
}
static uint8_t* CarIn(uint8_t* pool, const uint8_t* ids, int i) { return ids[i] & 0x80 ? nullptr : g_as.sa ? *(uint8_t**)pool + i * 0xA18 : CarOf((uint32_t)i << 8 | ids[i]); }
static float Away(uint8_t* a, uint8_t* b) { const float *p = PlaceOf(a), *q = PlaceOf(b); return sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1])); }
static bool FirstInLine(uint8_t* car, uint8_t* pool, const uint8_t* ids, int size)
{
    const float *f = (const float*)(car + 0x14), *p = PlaceOf(car);                       // III, VC: the matrix: +14h forward
    for (int i = 0; i < size && i < 1024; i++)
    {
        uint8_t* o = CarIn(pool, ids, i); if (!o || o == car) continue;
        const float *g = (const float*)(o + 0x14), *q = PlaceOf(o); float x = q[0] - p[0], y = q[1] - p[1], ahead = x * f[0] + y * f[1], beside = fabsf(x * f[1] - y * f[0]);
        if (ahead > 0 && ahead < 14 && beside < 2.2f && fabsf(q[2] - p[2]) < 4 && f[0] * g[0] + f[1] * g[1] > 0.7f) return false;
    }
    return true;
}
static struct { float x, y, left; } g_letGo[16];
static void Unknot(Driver& d, uint8_t* car, uint8_t* pool, const uint8_t* ids, int size, float seconds)
{
    if (!g_calm.wake) return;
    uint8_t &style = car[g_calm.style], &act = car[g_calm.style + 2];
    if (CarSpeed(car) > 0.02f) { d.stood = 0; if (style == 0) d.tried = false; return; }
    if (style == 1 || style > 3 || act != 0 || !car[g_calm.cruise]) return;
    if (((char (__cdecl*)(void*, int))(uintptr_t)g_calm.light)(car, 0) || ((char (__cdecl*)(void*))(uintptr_t)g_calm.bridge)(car)) { d.stood = 0; return; }
    if ((d.stood += seconds) < (d.tried ? 4.0f : 5.0f)) return;
    uint8_t *me = PlayerPed(), *his = PlayerCar(me);
    if (!me || Away(car, his ? his : me) < 12 || !FirstInLine(car, pool, ids, size)) return;
    const float* p = PlaceOf(car); int free = -1;
    for (int i = 0; i < 16; i++)
    {
        auto& g = g_letGo[i];
        if (g.left <= 0) free = i; else if ((g.x - p[0]) * (g.x - p[0]) + (g.y - p[1]) * (g.y - p[1]) < 30 * 30) return;   // somebody was let go here just now
    }
    if (free < 0) return;
    g_letGo[free] = { p[0], p[1], 3.0f };
    if (car[g_calm.status] >> 3 == 2) car[g_calm.status] = (car[g_calm.status] & 7) | 0x18;                                  // off its rails, as the game does it
    ((void (__cdecl*)(void*))(uintptr_t)g_calm.wake)(car);
    style = 2; d.stood = 0;
    if (d.tried) { act = 2; *(uint32_t*)(car + g_calm.style + 3) = *(uint32_t*)(uintptr_t)g_calmClock + 700; }              // 2: back up, until then
    d.tried = true;
}
static void CalmTraffic(float seconds)
{
    uint8_t* pool = *(uint8_t**)(uintptr_t)g_calm.pool; if (!pool) return;
    const uint8_t* ids = *(const uint8_t**)(pool + 4); int size = *(int*)(pool + 8);
    for (auto& g : g_letGo) if (g.left > 0) g.left -= seconds;
    int wait = g_calm.style, mission = wait + 1, act = wait + 2;
    for (int i = 0; ids && i < size && i < 1024; i++)
    {
        Driver& d = g_drivers[i];
        if (ids[i] & 0x80) { d = Driver(); continue; }                                        // a free place
        if (d.id != ids[i] + 1) { d = Driver(); d.id = (uint8_t)(ids[i] + 1); }               // another car than last time
        uint8_t* car = g_as.sa ? *(uint8_t**)pool + i * 0xA18 : CarOf((uint32_t)i << 8 | ids[i]);
        if (!car || car[g_calm.by] != 1 || car[mission] != 1 || (car[g_calm.flags] & 0x0F) || !*(void**)(car + g_calm.driver)) { d.freely = 0; continue; }
        int kind = CarKind(car), status = car[g_calm.status] >> 3;
        if ((kind != 0 && kind != (g_as.sa ? 9 : 5)) || (status != 2 && status != 3)) { d.freely = 0; continue; }   // cars and bikes in traffic
        Unknot(d, car, pool, ids, size, seconds);
        uint8_t &style = car[wait], &cruise = car[g_calm.cruise];
        if (style != 2 && style != 3) { d.freely = 0; if (cruise > 0 && cruise <= 30) d.cruise = cruise; continue; }
        if (style == 3) style = 2;
        uint8_t usual = d.cruise ? d.cruise : 14;
        if (cruise > usual) cruise = usual;
        float speed = CarSpeed(car);
        if (speed < 0.02f || !cruise) d.freely = 0;                                           // stuck, or stopping for good
        else if (car[act] == 0 && speed > 0.08f && (d.freely += seconds) >= g_calmAfter) { style = 0; d.freely = 0; }   // 4 m/s and no manoeuvre
    }
}
static void CalmFrame()   // PlayFrame, not in the menu
{
    static DWORD last; DWORD now = GetTickCount(); float s = (now - last) / 1000.0f; last = now;
    if (g_calmOn && PlayerPed()) CalmTraffic((std::min)(s, 0.1f));
}

// ------------------------------------------------------------------
// III and Vice City: every kind of car right after a spawn (owner, 2026-12-31: "in the first seconds mostly taxis and some police cars")
// ------------------------------------------------------------------
// III's CCarCtrl::ChooseModel draws again until the model is loaded, and after a load only the taxi and the police car are; one more model is
// asked for every 500 frames (VC 350, and it makes nothing instead). So before the first cars are made, about a dozen models are loaded at once,
// a few of each kind, picked by the game's own "which model next" and kept to this island's cars as it does. The picture is still black then.
// From CStreaming::StreamVehiclesAndPeds: III 0x40AFF1, VC 0x4098D2.
struct StockAt { uint32_t pick = 0, count = 0, state = 0, level = 0, infos = 0, request = 0, load = 0; };
static StockAt g_stock;
static bool LocateStock(const Image& img)
{
    StockAt k; bool vc = g_key == "gtavc";
    if (vc)
    {
        uint32_t m = img.One("56 E8 ?? ?? ?? ?? 59 89 C1 8D 0C 89 80 3C 8D ?? ?? ?? ?? 00 75 ?? 8B 3C 85 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 0F BE 57 4A");
        if (!m) return false;
        k.pick = CallTo(img, m + 1); k.state = img.U32(m + 15); k.infos = img.U32(m + 25); k.level = img.U32(m + 31);
        if (img.B(k.pick + 9) != 0x8B) return false;
        k.count = img.U32(k.pick + 12);
    }
    else
    {
        uint32_t m = img.One("50 E8 ?? ?? ?? ?? FF 05 ?? ?? ?? ?? 83 3D ?? ?? ?? ?? 07 89 C3 59");
        if (!m || img.B(m + 0x27) != 0x80 || img.B(m + 0x31) != 0x8B || img.B(m + 0x3D) != 0x8B) return false;
        k.pick = CallTo(img, m + 1); k.state = img.U32(m + 0x2A); k.level = img.U32(m + 0x33); k.infos = img.U32(m + 0x40);
        if (img.B(k.pick + 0x21) != 0x83) return false;
        k.count = img.U32(k.pick + 0x24);
    }
    k.request = Fn(img, vc ? 0x40E310 : 0x407EA0, 50); k.load = Fn(img, vc ? 0x40B5F0 : 0x40A440, 15);
    if (!k.request || !k.load || !img.Has(k.pick, 16)) return false;
    for (uint32_t v : { k.count, k.state, k.level, k.infos }) if (!img.Has(v, 4)) return false;
    g_stock = k;
    return true;
}
static bool g_stockOn;
static int StockUp()   // how many it asked for
{
    if (!g_stockOn) return 0;
    bool vc = g_key == "gtavc";
    // III: poor, rich, exec, worker, special, big, taxi; VC: normal, poor, rich, exec, worker, big, taxi, moped, motorbike
    static const int iii[] = { 3, 2, 2, 2, 1, 1, 1 }, vice[] = { 3, 2, 2, 1, 1, 1, 1, 1, 1 };
    int island = *(int*)(uintptr_t)g_stock.level, asked = 0;
    if (island < 1 || island > 3) return 0;
    for (int kind = 0; kind < (vc ? 9 : 7); kind++)
    {
        int want = vc ? vice[kind] : iii[kind], seen[16], n = 0;
        if (*(int*)(uintptr_t)(g_stock.count + kind * 4) <= 0) continue;                      // none declared: the game's pick would never end
        for (int t = 0; t < 16 && want > 0; t++)
        {
            int id = ((int (__cdecl*)(int))(uintptr_t)g_stock.pick)(kind);
            if (id < 90 || id > 250 || std::find(seen, seen + n, id) != seen + n) continue;   // both games' cars lie in there
            seen[n++] = id;
            uint8_t* info = *(uint8_t**)(uintptr_t)(g_stock.infos + id * 4);
            uint32_t where = info ? vc ? info[0x4A] : *(uint32_t*)(info + 0x70) : 0;
            if (!(where & 1u << (island - 1))) continue;                                      // not a car of this island
            want--;
            if (*(uint8_t*)(uintptr_t)(g_stock.state + id * 20)) continue;                    // there already, or on its way
            ((void (__cdecl*)(int, int))(uintptr_t)g_stock.request)(id, 4); asked++;          // 4: as the game asks for them
        }
    }
    if (asked) ((void (__cdecl*)(int))(uintptr_t)g_stock.load)(0);
    return asked;
}
