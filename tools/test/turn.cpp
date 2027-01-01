// Test: a turn with the key held, and left and right in turn, on the games' own wheel code (III, VC): a made-up Idaho (the numbers of its line in handling.cfg) on four
// springs, its body free to lean. How much of the turn is lost from one step to the next while the key stays down: the owner's "turns a bit, then
// smudges, then continues" (2027-01-01). Before v0.36.0 up to half of it at 20 km/h. Built and run like loader.cpp: turn.exe gta3|gtavc <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char*, ...) {}
static int bad;
template <class T> static T& At(uint32_t a) { return *(T*)(uintptr_t)a; }
static uint8_t ped[0x1000], car[0x1000], h[0x200];
typedef float V3[3];
static float dot(const float* a, const float* b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
static void cross(const float* a, const float* b, float* o) { float r[3] = { a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0] }; memcpy(o, r, 12); }
struct Ride1 { float turns, fall, lowest; int air; };
static bool g_power, g_steady = true; static float g_tail;   // the gas down all the time; how far the car stood sideways at most
static Ride1 Ride(bool ours, float kmh, float road, bool swap)
{
    bool vc = g_key == "gtavc"; float step = At<float>(g_dr.step);
    int md = vc ? 0xB8 : 0xC0;
    car[g_dr.hand] = 0; float mass = ours ? 3200 : 1600, turn = mass * (1.9f*1.9f + 5*5) / 12, com = 0.25f - (ours ? 0.15f : 0), mult = 0.75f * (ours ? 1.2f : 1), loss = 0.7f * (ours ? 0.85f : 1), spring = ours ? 1.4f : 1, damp = 0.1f * (ours ? 1.6f : 1), travel = 0.52f;
    *(uint8_t**)(car + (vc ? 0x120 : 0x128)) = h; *(float*)(h + 4) = mass; *(float*)(h + 0xA4) = loss; *(float*)(h + 0x24) = com;
    memset(g_tyre, 0, sizeof g_tyre); for (float& t : g_tyre) t = 1; *(float*)(car + md) = mass; *(float*)(car + md + 4) = turn; *(float*)(car + md + 8) = 1; float* cm = (float*)(car + md + (vc ? 0x14 : 0x14)); cm[2] = com;
    float* R = (float*)(car + 4); memset(R, 0, 64); R[0] = R[5] = R[10] = 1; float* pos = R + 12;
    float* mv = (float*)(car + SpeedOff()), *w = mv + 3; for (int i = 0; i < 6; i++) mv[i] = 0; mv[1] = kmh / 180;
    float stand = 1 / (4 * spring); pos[2] = 0; // where a wheel's lowest point is when it hangs: ground is set so that it stands level
    float hang = -0.75f, ground = hang + travel * stand;
    V3 wh[4] = { { -0.8f, 1.5f, 0 }, { -0.8f, -1.5f, 0 }, { 0.8f, 1.5f, 0 }, { 0.8f, -1.5f, 0 } };
    int state[4] = {}; float turns[4] = {}, timer[4] = {}, in = 0, want = mv[1]; 
    std::vector<float> rate; float lastWay = 0; float clear = 9; int air = 0;
    for (int n = 0; n < 200; n++)
    {
        float key = n > 20 ? (swap && ((n - 21) / 24) & 1 ? -1.0f : 1.0f) : 0, was = in; in += (key - in) * 0.2f * step; if (ours && fabsf(in) > fabsf(was)) in = was + (in - was) * TurnIn; float a = 0.5236f * in * fabsf(in); *(float*)(h + 0x30) = mult; if (ours) { *(float*)(car + g_dr.angle) = a; HoldLock(car); if (g_steady) Steady(car); a = *(float*)(car + g_dr.angle); }
        // move: like the game, a whole step at once
        mv[2] -= 0.008f * step; 
        V3 at[4]; float comp[4]; bool on[4]; V3 up = { R[8], R[9], R[10] };
        for (int k = 0; k < 4; k++)
        {
            float z = pos[2] + R[2]*wh[k][0] + R[6]*wh[k][1] + R[10]*hang; comp[k] = (std::min)(1.0f, (ground - z) / travel); on[k] = comp[k] > 0; if (!on[k]) { comp[k] = 0; if (n > 20) air++; }
            for (int i = 0; i < 3; i++) at[k][i] = R[i]*wh[k][0] + R[4+i]*wh[k][1] + up[i]*(hang + comp[k]*travel);
        }
        auto force = [&](const float* dir, float imp, const float* p) { float com3[3] = { up[0]*com, up[1]*com, up[2]*com }, r[3], F[3], t[3]; for (int i = 0; i < 3; i++) { r[i] = p[i] - com3[i]; F[i] = dir[i]*imp; mv[i] += F[i]/mass; } cross(r, F, t); for (int i = 0; i < 3; i++) w[i] += t[i]/turn; };
        auto vel = [&](const float* p, float* o) { float com3[3] = { up[0]*com, up[1]*com, up[2]*com }, r[3]; for (int i = 0; i < 3; i++) r[i] = p[i] - com3[i]; cross(w, r, o); for (int i = 0; i < 3; i++) o[i] += mv[i]; };
        for (int k = 0; k < 4; k++) if (on[k]) force(up, 0.008f * mass * step * spring * comp[k], at[k]);
        V3 sp[4]; for (int k = 0; k < 4; k++) vel(at[k], sp[k]);
        for (int k = 0; k < 4; k++) if (on[k]) { V3 b; vel(at[k], b); float A = dot(sp[k], up), B = dot(b, up), imp = -damp * (A + B) / 2 * mass * step * 0.53f, r2 = dot(at[k], at[k]), lim = (std::min)(1.0f, turn / ((r2 + 1) * 2 * mass)), q = fabsf(imp / (B * mass + 1e-9f)); if (lim < q) imp *= lim / q; force(up, imp, at[k]); }
        int ground4 = 0; for (int k = 0; k < 4; k++) { if (on[k]) timer[k] = 4; else timer[k] = (std::max)(0.0f, timer[k] - step); if (timer[k] > 0) ground4++; }
        for (int k = 0; k < 4; k++) vel(at[k], sp[k]);
        float thrust = (std::max)(0.0f, (std::min)(0.0022f, (want - sqrtf(mv[0]*mv[0]+mv[1]*mv[1])) * 0.3f + 0.0006f)) * step / 2; if (g_power) thrust = 0.0026f * step / 2;
        if (n == 0) g_tail = 0; g_tail = (std::max)(g_tail, fabsf(atan2f(mv[0]*R[0]+mv[1]*R[1], mv[0]*R[4]+mv[1]*R[5])) * 57.3f);
        static const int order[4] = { 0, 2, 1, 3 };
        for (int q = 0; q < 4; q++)
        {
            int k = order[q]; if (timer[k] <= 0) continue; bool front = k == 0 || k == 2; float ca = front ? cosf(a) : 1, sa_ = front ? sinf(a) : 0;
            V3 fw, rt; for (int i = 0; i < 3; i++) { fw[i] = -sa_*R[i] + ca*R[4+i]; rt[i] = ca*R[i] + sa_*R[4+i]; }
            float grip = 0.004f * mult / 4 * road * (front ? 1.04f : 0.96f);
            (ours ? (WheelFn)&Wheel : oWheel)(car, nullptr, fw, rt, sp[k], at[k], ground4, front ? 0 : thrust, 0, grip, k, &turns[k], &state[k], 0);
        }
        for (int i = 0; i < 3; i++) pos[i] += mv[i] * step;
        for (int ax = 0; ax < 3; ax++) { float d[3]; cross(w, R + ax*4, d); for (int i = 0; i < 3; i++) R[ax*4+i] += d[i] * step; }
        float l = sqrtf(dot(R+4, R+4)); for (int i = 0; i < 3; i++) R[4+i] /= l; float d = dot(R, R+4); for (int i = 0; i < 3; i++) R[i] -= d*R[4+i]; l = sqrtf(dot(R, R)); for (int i = 0; i < 3; i++) R[i] /= l; cross(R, R+4, R+8);
        float lowest = 9; for (int sx = -1; sx <= 1; sx += 2) for (int sy = -1; sy <= 1; sy += 2) lowest = (std::min)(lowest, pos[2] + R[2]*0.95f*sx + R[6]*2.4f*sy + R[10]*-0.45f - ground); if (n > 20) clear = (std::min)(clear, lowest);
        // the way he goes (the camera follows that), in degrees a second
         float way = atan2f(-mv[0], mv[1]); float dw = way - lastWay; if (dw > 3.14f) dw -= 6.283f; if (dw < -3.14f) dw += 6.283f; lastWay = way; rate.push_back(dw * 57.3f * 30);
    }
    Ride1 r = { 0, 0, clear, air }; int n = 0;
    for (size_t i = 24; i < 140; i++)
    {
        int phase = ((int)i - 21) % 24; float way = swap && (((int)i - 21) / 24) & 1 ? -1.0f : 1.0f; if (!swap) phase = (int)i - 21;
        if (i > 60) { r.turns += rate[i] * way; n++; }
        if (phase < 2 || (swap && phase > 20)) continue;
        if (rate[i - 1] * way > 0) r.fall = (std::max)(r.fall, (rate[i - 1] - rate[i]) * way);
    }
    r.turns /= n; return r;
}
int main(int, char** v)
{
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew); Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0); auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old; if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) return 1; memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1]; bool vc = g_key == "gtavc"; g_handling = 2; if (!LocateAutosave(img, vc) || !LocateAim(img) || !LocateDrive(img)) { printf("not found\n"); return 1; }
    MH_Initialize(); At<float>(g_dr.step) = 1.6667f; At<uint8_t>(g_as.focus) = 0; At<uint32_t>(g_as.players) = (uint32_t)(uintptr_t)ped; ped[g_as.inVeh] = 1; *(uint8_t**)(ped + g_as.inVeh - 4) = car;
    if (!ApplyDrive()) { printf("not hooked\n"); return 1; }
    for (float road : { 0.75f, 1.0f, 1.4f }) for (float kmh : { 20.0f, 30.0f, 50.0f, 80.0f, 110.0f })
    {
        At<uint8_t>(g_dr.skid) = 0; Ride1 game = Ride(false, kmh, road, false), held = Ride(true, kmh, road, false), swap = Ride(true, kmh, road, true); float fall = (std::max)(held.fall, swap.fall);
        bool ok = fall < held.turns * 0.27f && held.turns > game.turns && held.lowest > 0.1f && !held.air; if (!ok) bad++;
        printf("%s %3.0f km/h, grip %.2f: %2.0f degrees a second (the game %2.0f), falls by %.1f at most, body %.2f m over the road\n", ok ? "ok " : "BAD", kmh, road, held.turns, game.turns, fall, held.lowest);
    }
    g_power = true;   // the gas held all the way through, wet: the tail follows
    for (float road : { 0.75f, 1.0f }) for (float kmh : { 30.0f, 50.0f, 80.0f }) for (int swap = 0; swap < 2; swap++)
    {
        At<uint8_t>(g_dr.skid) = 0; Ride1 his = Ride(false, kmh, road, swap != 0); float game = g_tail; g_steady = false; Ride1 old = Ride(true, kmh, road, swap != 0); float before = g_tail; g_steady = true; Ride1 held = Ride(true, kmh, road, swap != 0); float ours = g_tail; bool ok = swap ? ours < 12 : ours < 20 && held.turns > his.turns * 2; if (!ok) bad++;
        printf("%s gas held, %2.0f km/h, grip %.2f%s: at most %.0f degrees sideways (the game %.0f; unsteadied %.0f), turns %.0f a second (%.0f; %.0f)\n", ok ? "ok " : "BAD", kmh, road, swap ? ", left and right" : "", ours, game, before, held.turns, his.turns, old.turns);
    }
    printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
}
