// Part of tweaks.cpp. Car handling, the part handling.cfg can't do (owner, 2026-12-31): only the player's own car, only with Car handling on.
//
// - Braking (CVehicle::ProcessWheel, once per wheel): in III and Vice City a full brake locks the wheels, and a locked wheel doesn't steer. Now as
//   with ABS: the brake stays under what the tyre holds, the rest is left for steering; tyres hold more while braking, so the car stops sooner.
//   The handbrake (a brake of 20000) still locks.
// - Diving: the brakes push at the road, half a metre and more under the car's centre of mass, which turns the nose down: long cars scraped their front
//   over the road at every hard stop, stiffer springs or not (owner, 2026-12-31 and 2027-01-01, the Idaho). While braking the push now works nearly at the
//   height of the centre of mass: a quarter of the turn is left, the stop itself is the same.
// - Sliding, III and VC: the games remember "a wheel is skidding" in ONE variable for every wheel of every car and never clear it (0x64D060 /
//   0x77F9D8): after the first skid of anybody, all cars have the reduced grip of a sliding tyre for good. Cleared for the player's wheels.
// - Letting go in one step, III and VC: a tyre that starts to slide lost 30 to 40% of its grip from one picture to the next (the Idaho: 0.70, x0.85 with Car
//   handling) and had all of it again the moment it stopped: every turn began with a bite, a stumble and then the turn (owner, 2027-01-01: "turns a bit,
//   then smudges, then continues"; his video's road shows the car itself never stops or scrapes). Now a sliding tyre of his car keeps 80%, and gets there
//   and back over a quarter of a second. Not while braking (the brakes' own sums above) and not for the handbrake.
// - As far as the tyres hold, III and VC: the full key is always the whole lock (30 degrees), but at 80 km/h a tyre slides from 5 or so on, so the front
//   wheels slid from the first moment of every turn. As in GTA IV and V the wheels turn less the faster the car goes: what the bend at the limit of its
//   grip needs (wheelbase x grip / speed squared) and a little more; slow, with the handbrake and while the car is sideways (to catch it) up to the whole lock.
// - Planted, III and VC (owner, 2027-01-01: "idaho still doesnt feel right"; his video: on a wet road and on grass the tail stood out 20 to 40 degrees at every
//   turn with the gas held): the back tyres hold a little more than the front ones, the engine gives less while the car is sideways, and it never turns in
//   faster than its tyres can take it round the bend, so the tail follows instead of swinging out. With the handbrake it slides as before.
// - Keys before the mouse, III and VC: with the games' mouse steering on, any movement of the mouse made them forget the keys. Left or right held: the
//   keys steer. And if a key is held for a second and nothing reaches the car, the log says what stood in the way (once; owner, 2027-01-01).
// - Steering (CAutomobile::ProcessControlInputs): turning in takes twice as long, letting go stays quick: small corrections with a key are possible.
// - Damage (CAutomobile::VehicleDamage): crashes count half. Lying on the roof doesn't set the car on fire (the player's "upside down" counter).
// - On its side or roof and almost still: left and right roll it, as in GTA V.
struct DriveAt { uint32_t wheel = 0, control = 0, damage = 0, step = 0, skid = 0; int turnIn = 0, angle = 0, hit = 0, handling = 0, roof = 0, hand = 0; };
static DriveAt g_dr;
static const float DriveGrip = 1.1f, BrakeGrip = 1.4f, BrakeForce = 1.6f, BrakeShare = 0.8f, TurnIn = 0.5f, CrashShare = 0.5f, RollSpeed = 0.045f, Dive = 0.25f, SlideGrip = 0.8f, SlideStep = 0.016f, TailGrip = 1.15f;
static float g_tyre[4] = { 1, 1, 1, 1 };                 // each wheel's grip now, 1 = all of it
static uint32_t g_mouseSteerOff;                          // CVehicle::m_bDisableMouseSteering
static bool Mine(const void* car) { uint8_t* me = PlayerPed(); return me && car && PlayerCar(me) == car; }

static float Sideways(const uint8_t* car)                 // how far it goes another way than it points, in radians; 0 when slow, backwards or with the handbrake
{
    const float *m = (const float*)(car + 4), *v = (const float*)(car + SpeedOff());
    if (car[g_dr.hand] & 0x20) return 0;
    float along = v[0] * m[4] + v[1] * m[5] + v[2] * m[6], across = v[0] * m[0] + v[1] * m[1] + v[2] * m[2];
    return along < 0.05f ? 0 : atan2f(across, along);
}
typedef void(__fastcall* WheelFn)(uint8_t*, void*, float*, float*, float*, float*, int, float, float, float, int, float*, int*, int);
static WheelFn oWheel;
static void __fastcall Wheel(uint8_t* car, void*, float* fwd, float* right, float* speed, float* at, int wheels, float thrust, float brake, float grip, int id, float* turns, int* state, int status)
{
    float higher[3];
    if (Mine(car))
    {
        if (g_dr.skid) *(uint8_t*)(uintptr_t)g_dr.skid = 0;
        if (brake > 0 && brake < 1000)
        {
            grip *= BrakeGrip; brake *= BrakeForce;
            float loss = *state ? *(float*)(*(uint8_t**)(car + g_dr.handling) + 0xA4) : 1;       // it slid a moment ago: that's what it holds now
            float most = grip * *(float*)(uintptr_t)g_dr.step * (loss > 0.3f && loss < 1 ? loss : 1) * BrakeShare;
            if (brake > most) brake = most;
        }
        else if (brake == 0) grip *= DriveGrip;
        if (!g_as.sa && brake < 1000 && !(car[g_dr.hand] & 0x20))
        {
            if (id == 1 || id == 3) grip *= TailGrip;
            if (thrust > 0) thrust *= 1 - 0.85f * (std::max)(0.0f, (std::min)(1.0f, (fabsf(Sideways(car)) - 0.05f) / 0.18f));
        }
        if (g_dr.skid && brake == 0 && id >= 0 && id < 4)
        {
            float step = *(float*)(uintptr_t)g_dr.step; if (!(step > 0 && step < 5)) step = 1.67f;
            float &now = g_tyre[id], to = *state ? SlideGrip : 1, most = SlideStep * step;
            now += (std::max)(-most, (std::min)(most, to - now));
            float& loss = *(float*)(*(uint8_t**)(car + g_dr.handling) + 0xA4); float own = loss;
            loss = 1;                                                                              // no step of the game's own: ours is in the grip
            oWheel(car, nullptr, fwd, right, speed, at, wheels, thrust, brake, grip * now, id, turns, state, status);
            loss = own;
            return;
        }
        if (id >= 0 && id < 4) g_tyre[id] = 1;
        const uint8_t* m = g_as.sa ? *(uint8_t**)(car + 0x14) : car + 4;
        if (brake > 0 && m)
        {
            const float* up = (const float*)(m + 0x20);                                            // at: from the car's middle to where the wheel stands
            float middle = *(float*)(*(uint8_t**)(car + g_dr.handling) + (g_as.sa ? 0x1C : 0x24)), under = middle - (at[0] * up[0] + at[1] * up[1] + at[2] * up[2]);
            if (under > 0 && under < 3) { for (int i = 0; i < 3; i++) higher[i] = at[i] + up[i] * under * (1 - Dive); at = higher; }
        }
    }
    oWheel(car, nullptr, fwd, right, speed, at, wheels, thrust, brake, grip, id, turns, state, status);
}

typedef void(__fastcall* ControlFn)(uint8_t*, void*, int);
static ControlFn oControl;
static void Righting(uint8_t* car, float steer)
{
    const uint8_t* m = g_as.sa ? *(uint8_t**)(car + 0x14) : car + 4;
    if (!m) return;
    const float *fwd = (const float*)(m + 0x10), *up = (const float*)(m + 0x20);
    float* v = (float*)(car + SpeedOff()); float* w = v + 3;                                     // move speed, turn speed
    if (up[2] > 0.5f || fabsf(steer) < 0.1f || CarSpeed(car) > 0.15f) return;
    float step = *(float*)(uintptr_t)g_dr.step; if (!(step > 0 && step < 5)) step = 1.67f;
    float now = w[0] * fwd[0] + w[1] * fwd[1] + w[2] * fwd[2], want = -steer * RollSpeed;         // steer: left is positive; around the car's length, right side down is positive
    float add = (want - now) * (std::min)(1.0f, 0.3f * step);
    for (int i = 0; i < 3; i++) w[i] += fwd[i] * add;
    if (v[2] < 0.03f) v[2] += 0.008f * step;                                                      // its weight, while it rolls
}
static uint8_t* Pad0(); static uint32_t PadOff();          // play.inl
static void SteerCheck(uint8_t* car, float in)
{
    static DWORD since; static bool said;
    if (said || !g_mouseSteerOff) return;
    bool a = (GetAsyncKeyState('A') & 0x8000) != 0, d = (GetAsyncKeyState('D') & 0x8000) != 0; DWORD now = GetTickCount(), pid = 0;
    if (a == d || fabsf(in) > 0.1f || CarSpeed(car) < 0.06f || !GetWindowThreadProcessId(GetForegroundWindow(), &pid) || pid != GetCurrentProcessId()) { since = 0; return; }
    if (!since) since = Stamp(now);
    if (now - since < 1000) return;
    const uint8_t* p = Pad0(); const short* s = (const short*)p; said = true;
    Log("Steering: %s held for a second couldn't turn the car (stick %d, pad %d %d, controls held %d, mouse steering %s, wheels at %.2f)", a ? "A" : "D",
        p ? s[0] : 0, p ? s[10] : 0, p ? s[11] : 0, p ? p[PadOff()] : 0, *(uint8_t*)(uintptr_t)g_mouseSteerOff ? "off" : "on", in);
}
static float LockAt(float speed, float traction, float sideways)   // the most the front wheels turn, in radians; speed in metres a step (x180 = km/h)
{
    float hold = 0.004f * traction * DriveGrip;
    return 3.0f * hold / (std::max)(speed * speed, 0.0001f) + 0.06f + 1.5f * (std::max)(0.0f, sideways - 0.08f);
}
static void HoldLock(uint8_t* car)
{
    const uint8_t* h = *(uint8_t**)(car + g_dr.handling); const float *m = (const float*)(car + 4), *v = (const float*)(car + SpeedOff());
    if (!h || (car[g_dr.hand] & 0x20)) return;
    float along = v[0] * m[4] + v[1] * m[5] + v[2] * m[6], across = v[0] * m[0] + v[1] * m[1] + v[2] * m[2];
    if (along < 0.05f) return;                                                                    // under 9 km/h, and backwards
    float most = LockAt(along, *(const float*)(h + 0x30), atan2f(fabsf(across), along)), &angle = *(float*)(car + g_dr.angle);
    angle = (std::max)(-most, (std::min)(most, angle));
}
static void Steady(uint8_t* car)
{
    const uint8_t* h = *(uint8_t**)(car + g_dr.handling); const float *m = (const float*)(car + 4); float *v = (float*)(car + SpeedOff()), *w = v + 3;
    float away = Sideways(car), speed = CarSpeed(car); if (!h || away == 0 || m[10] < 0.8f) return;
    float step = *(float*)(uintptr_t)g_dr.step; if (!(step > 0 && step < 5)) step = 1.67f;
    float turn = w[0] * m[8] + w[1] * m[9] + w[2] * m[10], most = 1.1f * 0.004f * *(const float*)(h + 0x30) * DriveGrip / speed + 0.002f;
    if (turn * away <= 0) return;                                                                 // the tail isn't going out (turning left, it slides to the right)
    float over = fabsf(turn) - most * (1 - (std::min)(0.6f, 2 * (std::max)(0.0f, fabsf(away) - 0.08f))); if (over <= 0) return;
    float off = (turn > 0 ? -1 : 1) * over * (std::min)(1.0f, 0.2f * step);
    for (int i = 0; i < 3; i++) w[i] += m[8 + i] * off;
}
static void __fastcall Control(uint8_t* car, void*, int pad)
{
    float* in = (float*)(car + g_dr.turnIn); float was = *in;
    uint8_t* mouse = (uint8_t*)(uintptr_t)g_mouseSteerOff; const short* keys = mouse && !*mouse && Mine(car) ? (const short*)Pad0() : nullptr;
    if (keys && (keys[0] || keys[10] || keys[11])) { *mouse = 1; oControl(car, nullptr, pad); *mouse = 0; }   // the stick (A and D are on it), the pad's left and right
    else oControl(car, nullptr, pad);
    if (!Mine(car)) return;
    SteerCheck(car, *in);
    float now = *in;
    if (fabsf(now) > fabsf(was) && fabsf(now) > 0.001f)
    {
        float to = was + (now - was) * TurnIn;
        if (to * now > 0) { *(float*)(car + g_dr.angle) *= (to / now) * (to / now); *in = to; }   // the wheels follow the square of it
    }
    if (!g_as.sa) { HoldLock(car); Steady(car); }
    Righting(car, *in);
    *(int*)(Info() + g_dr.roof) = 0;
}

static void (__fastcall* oDamage)(uint8_t*, void*, float, int);
static void (__fastcall* oDamageSa)(uint8_t*, void*, float, int, void*, void*, void*, int);
template <class F> static void Softer(uint8_t* car, float hit, F call)
{
    if (!Mine(car)) { call(hit); return; }
    if (hit != 0) { call(hit * CrashShare); return; }
    float* own = (float*)(car + g_dr.hit); float full = *own, half = full * CrashShare;           // 0 = "take the crash you had"
    *own = half; call(0.0f);
    if (*own == half) *own = full;                                                                // the sound of it stays
}
static void __fastcall Damage(uint8_t* car, void*, float hit, int piece) { Softer(car, hit, [&](float h) { oDamage(car, nullptr, h, piece); }); }
static void __fastcall DamageSa(uint8_t* car, void*, float hit, int piece, void* by, void* where, void* way, int weapon) { Softer(car, hit, [&](float h) { oDamageSa(car, nullptr, h, piece, by, where, way, weapon); }); }

static bool LocateDrive(const Image& img)
{
    if (!g_as.players) return false;
    DriveAt d;
    auto is = [&](uint32_t a, std::initializer_list<uint8_t> want) { auto b = img.At(a, want.size()); return b.size() == want.size() && std::equal(want.begin(), want.end(), b.begin()); };
    if (g_as.sa)
    {
        d.wheel = Fn(img, 0x6D6C00, 4); d.control = 0x6AD690; d.damage = 0x6A7650; d.step = 0xB7CB5C;
        d.turnIn = 0x58C; d.angle = 0x494; d.hit = 0xD8; d.handling = 0x384; d.roof = 0xF0;
        if (!d.wheel || !is(d.wheel, { 0x83, 0xEC, 0x48 }) || !is(d.control, { 0x83, 0xEC, 0x18, 0x53, 0x8A, 0x5C }) || !is(d.damage, { 0x6A, 0xFF, 0x68 }) || img.U32(d.wheel + 0x7D) != d.step) return false;
    }
    else
    {
        bool vc = g_key == "gtavc";
        d.wheel = Fn(img, vc ? 0x5BA070 : 0x5512E0, 4); d.control = vc ? 0x588DE0 : 0x53B660; d.damage = Fn(img, vc ? 0x59B550 : 0x52F390, 1);
        d.step = Var(img, vc ? 0x975424 : 0x8E2CB4, 50); d.skid = vc ? 0x77F9D8 : 0x64D060;
        d.turnIn = vc ? 0x298 : 0x280; d.angle = vc ? 0x1EC : 0x1E8; d.hit = vc ? 0x104 : 0x10C; d.handling = vc ? 0x120 : 0x128; d.roof = vc ? 0xE8 : 0xF4; d.hand = vc ? 0x1F9 : 0x1F5;   // +0x20 of the byte: the handbrake
        // the first time it runs it clears the flag itself: "mov byte [flag], 0"
        if (!d.wheel || !d.damage || !d.step || img.B(d.wheel) != 0x53 || !is(d.control, { 0x53, 0x55, 0x89, 0xCD, 0x83, 0xEC, 0x30 })
            || !is(d.wheel + 0x33, { 0xC6, 0x05 }) || img.U32(d.wheel + 0x35) != d.skid || !is(d.damage, { 0xD9, 0x05 })) return false;
    }
    g_mouseSteerOff = 0;
    for (uint32_t a = d.control; !g_as.sa && a < d.control + 0x180 && !g_mouseSteerOff; a++)   // "mouse camera on? mouse steering not off?"
        if (is(a, { 0x80, 0x3D }) && is(a + 6, { 0x00, 0x0F, 0x84 }) && is(a + 13, { 0x80, 0x3D }) && is(a + 19, { 0x00, 0x0F, 0x85 })) g_mouseSteerOff = img.U32(a + 15);
    if (g_mouseSteerOff && !img.Has(g_mouseSteerOff, 1)) g_mouseSteerOff = 0;
    g_dr = d;
    return true;
}
static bool ApplyDrive()
{
    return HookFn(g_dr.wheel, (void*)&Wheel, (void**)&oWheel) && HookFn(g_dr.control, (void*)&Control, (void**)&oControl)
        && (g_as.sa ? HookFn(g_dr.damage, (void*)&DamageSa, (void**)&oDamageSa) : HookFn(g_dr.damage, (void*)&Damage, (void**)&oDamage));
}
