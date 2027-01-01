// Test, on the games' own code: (1) III, VC: when CHud::Draw shows the crosshair, its own lines run before and after. (2) III: until the first mission is
// passed everything asked for is loaded at once, and only then. (3) SA: how loud a voice and everything else is at the camera. (4) III, VC: the whole
// on-foot camera function, with no walls around: where the camera stands at each step of V, while aiming, looking up and down; and III's V.
// Built and run like loader.cpp: aim.exe gta3|gtavc|gtasa <path of the .exe>.
#include "../../plugin/src/tweaks.cpp"
#include <cstdarg>
volatile LONG g_deviceWindowed = -1; bool g_preHud; void CrtBeforeHud() {}
void Log(const char* f, ...) { va_list a; va_start(a, f); printf("   log: "); vprintf(f, a); printf("\n"); va_end(a); }
template <class T> static T& At(uint32_t a) { return *(T*)(uintptr_t)a; }
static int bad;
static void Say(const char* what, bool ok, const char* f, ...) { va_list a; va_start(a, f); printf("%s %-58s ", ok ? "ok " : "BAD", what); vprintf(f, a); printf("\n"); va_end(a); if (!ok) bad++; }
static uint32_t g_from, g_ped;
static bool Shown()   // from "which camera" to "is it drawn" (bl); esi (III) and ebp (VC) hold the player there, eax the camera's number x its size
{
    uint32_t out = 0;
    __asm__ volatile("pushl %%ebp\n pushl %%ebx\n movl %1, %%edx\n movl %2, %%esi\n movl %%esi, %%ebp\n xorl %%eax, %%eax\n xorl %%ebx, %%ebx\n call *%%edx\n movzbl %%bl, %%eax\n popl %%ebx\n popl %%ebp\n"
        : "=a"(out) : "m"(g_from), "m"(g_ped) : "ecx", "edx", "esi", "edi", "memory", "cc");
    return out != 0;
}
static int all, steps;
int main(int, char** v)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    FILE* f = fopen(v[2], "rb"); fseek(f, 0, 2); std::vector<uint8_t> file(ftell(f)); rewind(f); fread(file.data(), 1, file.size(), f); fclose(f);
    auto nt = (IMAGE_NT_HEADERS32*)(file.data() + ((IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    Image img; img.Base = nt->OptionalHeader.ImageBase; img.Data.assign(nt->OptionalHeader.SizeOfImage, 0);
    auto s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) { size_t n = std::min<size_t>(s[i].SizeOfRawData, s[i].Misc.VirtualSize ? s[i].Misc.VirtualSize : s[i].SizeOfRawData); if (s[i].PointerToRawData + n <= file.size() && s[i].VirtualAddress + n <= img.Data.size()) memcpy(&img.Data[s[i].VirtualAddress], &file[s[i].PointerToRawData], n); }
    DWORD old; if (!VirtualProtect((void*)(uintptr_t)(img.Base + 0x1000), img.Data.size() - 0x1000, PAGE_EXECUTE_READWRITE, &old)) return 1;
    memcpy((void*)(uintptr_t)(img.Base + 0x1000), img.Data.data() + 0x1000, img.Data.size() - 0x1000);
    g_key = v[1]; bool vc = g_key == "gtavc", sa = g_key == "gtasa";
    MH_Initialize(); BuildTweaks(g_key, 2);
    auto apply = [&](const char* name) { for (auto& t : g_tweaks) if (t.Name == name) return t.Locate(img) && t.Apply(t); return false; };
    if (sa)
    {
        uint32_t fn = 0; for (auto& t : g_tweaks) if (t.Name == "Voices louder" && t.Locate(img)) fn = t.Address;
        if (!fn) { printf("not found\n"); return 1; }
        static uint8_t sound[0x80]; sound[0x56] = 1;                     // in the player's ear: no camera needed
        auto level = [&](int place, float db) { *(int16_t*)sound = (int16_t)place; *(float*)(sound + 0x14) = db; *(float*)(sound + 0x6C) = 0; ((void (__fastcall*)(void*, void*))(uintptr_t)fn)(sound, nullptr); return *(float*)(sound + 0x60); };
        bool was = level(26, -10) == -10 && level(20, -10) == -10;
        if (!apply("Voices louder")) { printf("BAD not applied\n"); return 1; }
        Say("SA: a mission's voice at -10 dB", was && level(26, -10) == -4 && level(27, -10) == -4, "%.0f", level(26, -10));
        Say("SA: somebody in the street at -10 dB", level(20, -10) == -6 && level(25, -10) == -6, "%.0f", level(20, -10));
        Say("SA: a voice never turns others down more than before", level(26, -2) == 0 && level(26, 0) == 0 && level(26, 6) == 6 && level(20, 12) == 12, "-2 dB -> %.0f, +6 stays %.0f", level(26, -2), level(26, 6));
        Say("SA: silence, engines, doors, steps as they were", level(26, -100) == -100 && level(19, -10) == -10 && level(28, -10) == -10 && level(30, -10) == -10, "");
        printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
    }
    if (!LocateAutosave(img, vc) || !LocateAim(img)) { printf("not found\n"); return 1; }

    // (1) the crosshair
    static uint8_t ped[0x1000]; g_ped = (uint32_t)(uintptr_t)ped; At<uint8_t>(g_as.focus) = 0; At<uint32_t>(g_as.players) = g_ped;
    uint32_t mouse = img.U32(CallTo(img, g_aim.call) + 2), cam = img.U32(g_aim.call - 12), mode = cam + (vc ? 0x188 : 0x1A4) + 0xC, end = vc ? 0x55750E : 0x505424;
    int* gun = (int*)(ped + (vc ? 0x408 : 0x35C)); int pistol = vc ? 0x11 : 2;
    uint8_t* pad = Pad0(); short* state = (short*)pad; At<uint8_t>(end) = 0xC3; g_from = g_aim.call - 13;
    auto set = [&](bool withMouse, int m, int weapon, bool rmb, bool off) { At<uint8_t>(mouse) = withMouse; At<short>(mode) = (short)m; *gun = weapon; state[6] = rmb ? 255 : 0; pad[g_aim.off] = off; };
    auto shown = [&](int m, int weapon, bool rmb, bool off) { set(true, m, weapon, rmb, off); return Shown(); };
    bool before = shown(4, pistol, false, false) && shown(4, pistol, true, false) && !shown(4, 0, true, false);
    Say("as the game was: a pistol in his hand is enough", before, "");
    if (!apply("Crosshair only while aiming")) { printf("BAD not applied\n"); return 1; }
    Say("walking with a pistol", !shown(4, pistol, false, false), "no crosshair");
    Say("aiming", shown(4, pistol, true, false), "crosshair");
    Say("aiming with bare hands", !shown(4, 0, true, false), "no crosshair");
    Say("aim held while the game holds his controls", !shown(4, pistol, true, true), "no crosshair");
    Say("first person in a car", shown(vc ? 0x29 : 0x28, pistol, false, false), "as the game has it");
    set(false, 4, pistol, true, false); Say("without the mouse camera", !Shown(), "as the game has it");

    {
        short& fire = state[0x22 / 2]; fire = 255; bool on = shown(4, pistol, false, false); fire = 0; bool after = shown(4, pistol, false, false); Sleep(1050); bool later = shown(4, pistol, false, false);
        fire = 255; bool fists = shown(4, 0, false, false), held = shown(4, pistol, false, true); fire = 0; g_firedAt = 0;
        Say("shooting without aiming", on && after && !later, "crosshair, and for a second after the shot"); Say("hitting, and shooting while his controls are held", !fists && !held, "no crosshair");
    }

    // (5) in a car: the mouse
    {
        if (!LocateLook(img)) { printf("BAD the car camera isn't found\n"); return 1; }
        static uint8_t cam[0x400], car[0x1000]; static bool wall; static float mouse[2], sens = 0.0015f; static float at[3];
        g_look.mouse = (uint32_t)(uintptr_t)mouse; g_look.sensX = g_look.sensY = (uint32_t)(uintptr_t)&sens; *(float*)(cam + g_look.fov) = 70; *(uint8_t**)(cam + g_look.entity) = car;
        ped[g_as.inVeh] = 1; *(uint8_t**)(ped + g_as.inVeh - 4) = car; uint8_t off = 1; g_mouseSteerOff = (uint32_t)(uintptr_t)&off; for (int i = 0; i < 20; i++) state[i] = 0; pad[g_aim.off] = 0;
        At<uint8_t>(g_look.line) = 0xE9; At<uint32_t>(g_look.line + 1) = (uint32_t)(uintptr_t)+[](const float* a, const float* b, float* p) -> char { if (!wall) return 0; for (int i = 0; i < 3; i++) p[i] = a[i] + (b[i] - a[i]) * 0.5f; return 1; } - g_look.line - 5;
        oCarCam = +[](uint8_t* c, void*, const float*, float, float, float) __attribute__((fastcall)) {   // the game's: behind the car, 5.5 m, a little above; and it starts from where it was
            memcpy(at, c + g_look.src, 12); float* p = (float*)(c + g_look.point); p[0] = 10; p[1] = 20; p[2] = 3; float* s = (float*)(c + g_look.src); s[0] = 10; s[1] = 14.55f; s[2] = 3.7f; float* f = (float*)(c + g_look.front); f[0] = 0; f[1] = 0.99f; f[2] = -0.13f; };
        float* src = (float*)(cam + g_look.src), *front = (float*)(cam + g_look.front), *up = (float*)(cam + g_look.up); float* speed = (float*)(car + SpeedOff()); speed[1] = 0;
        auto frame = [&](float x, float y, int n = 1) { while (n--) { mouse[0] = x; mouse[1] = y; OnCarCam(cam, nullptr, at, 0, 0, 0); Sleep(33); } };
        auto yaw = [&]() { return atan2f(20 - src[1], 10 - src[0]) * 57.3f; }; auto dist = [&]() { return sqrtf((src[0]-10)*(src[0]-10) + (src[1]-20)*(src[1]-20) + (src[2]-3)*(src[2]-3)); };
        frame(0, 0, 5); Say("car camera, mouse still", fabsf(yaw() - 90) < 0.1f && !g_looks.on, "the game's own");
        frame(1, 0, 3); Say("a touch of the mouse", !g_looks.on, "nothing");
        frame(40, 0, 10); float side = yaw(); bool square = fabsf(front[0]*up[0] + front[1]*up[1] + front[2]*up[2]) < 0.001f && up[2] > 0.9f;
        Say("mouse to the right", side < 70 && side > -20 && fabsf(dist() - 5.49f) < 0.03f && square, "looks %.0f degrees to the right from the same distance (%.2f m)", 90 - side, dist());
        bool own = fabsf(at[1] - 14.55f) < 0.01f; Say("the game's camera goes on from its own place", own, "");
        frame(0, 0, 60); Say("standing: stays where he looks", fabsf(yaw() - side) < 0.1f, "");
        speed[1] = 0.3f; frame(5, 0, 2); float moved = yaw(); frame(0, 0, 25); float waits = yaw(); frame(0, 0, 130); Say("driving: 1.2 s, then back behind the car", fabsf(waits - moved) < 0.1f && fabsf(yaw() - 90) < 0.5f && !g_looks.on, "");
        frame(0, 60, 40); float high = src[2]; frame(0, -60, 80); Say("up and down have an end", high < 3.0f && high > 1.0f && src[2] > 7.5f && src[2] < 8.3f, "the camera between %.1f and %.1f m, the point is at 3", high, src[2]);
        wall = true; frame(20, 0, 1); float near_ = dist(); wall = false; frame(20, 0, 1); float out = dist(); frame(1, 0, 40); Say("a wall", near_ < 2.5f && out < 3.2f && dist() > 5.3f, "in to %.1f m at once, out again slowly", near_);
        state[7] = 255; frame(0, 0, 1); Say("looking aside with the key", !g_looks.on && fabsf(yaw() - 90) < 0.1f, "the game's own"); state[7] = 0;
        off = 0; frame(40, 0, 3); Say("mouse steering on", !g_looks.on, "the mouse steers"); off = 1; pad[g_aim.off] = 1; frame(40, 0, 3); Say("the game holds his controls", !g_looks.on, ""); pad[g_aim.off] = 0;
        float right = Swing(0, 1, 0.1f, 0.3f, 1.6667f), straight = Swing(0, 1, 0, 0.3f, 1.6667f), back = Swing(0, 1, 0, -0.3f, 1.6667f), still = Swing(0, 1, 0.01f, 0, 1.6667f), most = Swing(0, 1, 2, 0.1f, 1.6667f);
        Say("the swing: towards where the car goes", right < 0 && right > -0.01f && straight == 0 && fabsf(back) < 0.0001f && still == 0 && most >= -0.0834f, "%.2f degrees a step when sliding to the right", right * 57.3f);
        {   // San Andreas's own: an Idaho (2.9 m from its middle to its tail, 0.85 m high above it) standing, turning, sliding, and a wall
            static uint8_t info[0x40], col[0x40]; static float view[3] = { 1, 0, 0 }; float* b = (float*)(col + (vc ? 0x10 : 0x14)); float size[] = { -1, -2.9f, -0.7f, 1, 2.9f, 0.85f }; memcpy(b, size, sizeof size);
            *(void**)(info + 0x1C) = col; At<void*>((vc ? 0x92D4C8 : 0x83D408) + 4 * 110) = info; *(int16_t*)(car + 0x5C) = 110; g_modelsKnown = true; g_str.zoom = (uint32_t)(uintptr_t)(view + 2); g_str.max = 0x300;
            static float tick = 1.6667f; g_dr.step = (uint32_t)(uintptr_t)&tick; float* m = (float*)(car + 4); memset(m, 0, 64); m[0] = m[5] = m[10] = 1; m[12] = 10; m[13] = 20; m[14] = 3; speed[0] = speed[1] = 0;
            g_looks = Looks2(); g_sac = SaCam(); float want[] = { 6.505f, 8.505f, 13.505f }, lift = 0.85f * 1.3f - 0.4f; float* point = (float*)(cam + g_look.point);
            for (int z = 0; z < 3; z++)
            {
                view[0] = z + 1.0f; frame(0, 0, 60); float d = 0; for (int i = 0; i < 3; i++) d += (src[i] - point[i]) * (src[i] - point[i]); d = sqrtf(d);
                char w[40]; sprintf(w, "San Andreas's car camera, step %d", z + 1); Say(w, fabsf(d - want[z]) < 0.02f && fabsf(point[2] - 3 - lift) < 0.001f && fabsf(src[0] - 10) < 0.01f && src[1] < 20 && src[2] > point[2], "%.2f m behind, looks %.2f m above the car's middle, %.1f degrees down", d, point[2] - 3, asinf((src[2] - point[2]) / d) * 57.3f);
            }
            view[0] = 1; frame(0, 0, 60); float t = 0, most = 0, jump = 0, was = yaw(), lastStep = 0;
            for (int i = 0; i < 90; i++) { t += 0.02f; m[0] = m[5] = cosf(t); m[1] = sinf(t); m[4] = -sinf(t); speed[0] = m[4] * 0.3f; speed[1] = m[5] * 0.3f; m[12] += speed[0] * tick; m[13] += speed[1] * tick; frame(0, 0, 1);
                float y = atan2f(point[1] - src[1], point[0] - src[0]) * 57.3f, turned = Around((y - was) / 57.3f) * 57.3f; was = y; if (i > 3) jump = std::max(jump, fabsf(turned - lastStep)); lastStep = turned; float lag = fabsf(Around(y / 57.3f - 1.5708f - t)) * 57.3f; most = std::max(most, lag); }
            Say("turning: it follows, a little late, without jerks", most > 3 && most < 35 && jump < 0.5f, "at most %.0f degrees late, %.2f degrees from one picture to the next", most, jump);
            wall = true; frame(0, 0, 1); float in_ = sqrtf((src[0]-point[0])*(src[0]-point[0]) + (src[1]-point[1])*(src[1]-point[1])); wall = false; Say("its wall", in_ < 3.1f, "in to %.1f m", in_);
            *(int16_t*)(car + 0x5C) = vc ? 155 : 125; memset(at, 0, 12); frame(0, 0, 2); Say("a helicopter", src[1] == 14.55f && !g_sac.on, "the game's own"); g_modelsKnown = false; *(int16_t*)(car + 0x5C) = 0;
        }
        ped[g_as.inVeh] = 0; g_mouseSteerOff = 0; g_looks = Looks2();
    }

    // (4) the camera on foot
    {
        auto stub = [&](std::initializer_list<uint32_t> fns) { for (uint32_t a : fns) { At<uint8_t>(a) = 0x31; At<uint8_t>(a + 1) = 0xC0; At<uint8_t>(a + 2) = 0xC3; } };
        if (vc) stub({ 0x4D92D0, 0x4D3F40, 0x64A860, 0x501890 }); else stub({ 0x4AF970, 0x4B4710, 0x5A5070, 0x4CE7D0 });   // nothing in the way, no screen, he doesn't turn
        static uint8_t cam[0x400], screen[0x200]; *(float*)(screen + 0x80) = 0.9f; At<void*>(vc ? 0x8100BC : 0x72676C) = screen;
        int alpha = vc ? 0xAC : 0xA8, source = vc ? 0x174 : 0x14C, entity = vc ? 0x1B0 : 0x188;
        *(void**)(cam + entity) = ped; ped[0x50] = 3; static float him[3] = { 100, 200, 10 }; for (int i = 0; i < 3; i++) ((float*)(ped + 0x34))[i] = him[i];
        if (vc) At<float>(0x975424) = 50.0f / 30;                        // VC lets the camera out again by the game's own clock
        set(true, 4, pistol, false, false);
        uint32_t fn = 0, site = 0;
        auto run = [&](float angle) { *(float*)(cam + alpha) = angle; uint32_t to = site + 5 + At<uint32_t>(site + 1); ((void (__fastcall*)(void*, void*, const float*, float, float, float))(uintptr_t)to)(cam, nullptr, him, 0, 0, 0); };
        float far_ = 0, up = 0; auto look = [&](float angle, int frames) { for (int i = 0; i < frames; i++) { run(angle); Sleep(33); }
            const float* s = (const float*)(cam + source), *f = s - 3; float d = (him[0] - s[0]) * f[0] + (him[1] - s[1]) * f[1], flat = f[0] * f[0] + f[1] * f[1]; far_ = d / flat; up = s[2] + f[2] * far_ - him[2]; };
        if (!LocateFoot(img)) { printf("BAD the camera isn't found\n"); return 1; }
        site = g_foot.call; fn = CallTo(img, site); (void)fn;
        look(0, 40); Say("camera as the game was, level", fabsf(far_ - 3.7f) < 0.03f && fabsf(up - 0.8f) < 0.01f, "%.2f m away, looks %.2f m above his middle", far_, up);
        if (!apply("On foot: San Andreas's camera")) { printf("BAD not applied\n"); return 1; }
        const char* names[] = { "near", "middle", "far" }; float want[] = { 1.45f, 3.5f, 5.6f };
        Say("the middle step to begin with", g_pedZoom == 1, "");
        for (int z = 0; z < 3; z++) { g_pedZoom = z; look(0, 60); char w[40]; sprintf(w, "camera, %s", names[z]); Say(w, fabsf(far_ - want[z]) < 0.05f && fabsf(up - 0.6f) < 0.01f, "%.2f m, %.2f up", far_, up); }
        g_pedZoom = 1; look(0, 60); look(-1.0f, 60); Say("from above: the same distance", fabsf(far_ - 3.5f) < 0.05f, "%.2f m", far_);
        look(0.5f, 60); float high = far_; look(0.05f, 60); Say("looking up: comes in, without a jump", high > 1.65f && high < 2.2f && far_ > 3.3f, "%.2f m at 29 degrees, %.2f at 3", high, far_);
        g_pedZoom = 0; look(0.5f, 60); Say("looking up, near: never closer than that", fabsf(far_ - 1.45f) < 0.03f, "%.2f m", far_); g_pedZoom = 1; look(0, 60);
        set(true, 4, pistol, true, false); look(0, 2); float soon = far_; look(0, 60); Say("aiming", fabsf(far_ - 2.6f) < 0.05f && fabsf(up - 0.8f) < 0.01f && soon > 2.6f && soon < 3.5f, "%.2f m, %.2f up, on the way after 2 pictures (%.2f)", far_, up, soon);
        set(true, 4, 0, true, false); look(0, 60); Say("aim held with bare hands", fabsf(far_ - 3.5f) < 0.05f, "%.2f m", far_);
        set(true, 4, pistol, true, false); Sleep(600); look(0, 1); Say("back after something else: at once", fabsf(far_ - 2.6f) < 0.9f && fabsf(g_footFar - 2.6f) < 0.01f, "%.2f", g_footFar); set(true, 4, pistol, false, false);
        if (!vc)
        {
            uint8_t* the = (uint8_t*)(uintptr_t)g_foot.cam; the[0x5E] = 1; the[0x70] = the[0x73] = 0; At<int>(g_foot.style) = 0; At<uint8_t>(g_foot.replay) = 0; float& zoom = *(float*)(the + 0x160); zoom = 1;
            static bool pressed; oCycleIii = +[](void*, void*) __attribute__((fastcall)) -> bool { return pressed; };
            auto v_ = [&]() { pressed = true; if (CycleIii(pad, nullptr)) zoom = zoom == 4 ? 1.0f : 4.0f; return zoom == 4 ? 3 : g_pedZoom; };   // what the game does with a yes
            int a = v_(), b = v_(), c = v_(), d = v_(); pressed = false; CycleIii(pad, nullptr);
            Say("III's V: middle, far, from above, near, middle", a == 2 && b == 3 && c == 0 && d == 1 && g_pedZoom == 1, "%d %d %d %d", a, b, c, d);
            pressed = true; the[0x70] = 1; Say("III's V in a scene", CycleIii(pad, nullptr) && g_pedZoom == 1, "the game's own way"); the[0x70] = 0; At<int>(g_foot.style) = 1; Say("III's V with the old controls", CycleIii(pad, nullptr) && g_pedZoom == 1, "the game's own way"); At<int>(g_foot.style) = 0; zoom = 1;
        }
    }

    // (2) III: the first streets
    if (!vc)
    {
        if (!LocateLoader(img) || !apply("New game: the first streets complete")) { printf("BAD the loader\n"); return 1; }
        int& queue = At<int>(g_load.queue); int& error = At<int>(g_load.error); int& passed = At<int>(g_as.missions); static uint8_t scene; g_csRunning = (uint32_t)(uintptr_t)&scene;
        for (int c = 0; c < 2; c++) At<uint32_t>(g_load.states + c * g_load.stride) = 0;
        At<uint8_t>(g_loadAll) = 0xE9; At<uint32_t>(g_loadAll + 1) = (uint32_t)(uintptr_t)+[](int) { all++; *(int*)(uintptr_t)g_load.queue = 0; } - g_loadAll - 5;
        oLoadStep = +[]() { steps++; };
        auto frame = [&](bool held, int files) { pad[g_aim.off] = held; queue = files; all = steps = 0; LoadSteps(); g_loading = false; return all; };
        error = -1; passed = 0; scene = 1; bool film = frame(true, 30) == 0; scene = 0;
        Say("the filmed scene", film && steps > 0, "loads as before");
        Say("the game holds his controls, 30 files asked for", frame(true, 30) == 1 && queue == 0, "all there in that frame");
        Say("nothing asked for", frame(true, 0) == 0 && steps == 1, "nothing done");
        Say("he has just got control", frame(false, 5) == 1, "");
        error = 1; Say("a read error", frame(false, 5) == 0, "the game's own way"); error = -1;
        Sleep(3100); Say("3 s later", frame(false, 30) == 0, "loads as before");
        frame(true, 5); passed = 1; Say("the first mission passed", frame(true, 30) == 0, "loads as before"); passed = 0;
        At<uint32_t>(g_as.players) = 0; Say("no player", frame(true, 30) == 0, "");
    }
    printf(bad ? "%d WRONG\n" : "all right\n", bad); return bad;
}
