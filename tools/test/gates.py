# Test: does a new car get through every distance check of the game's own car-making code (III, VC)? Emulates that code (pip install unicorn), as it
# is in the .exe and as changed by the plugin (far_image.bin and far_values.txt from far.exe). Usage: CTE_EXES=... python3 gates.py gta3|gtavc
import os, sys, struct, random
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 're'))
from img import G
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE, UcError
from unicorn.x86_const import *
vc = sys.argv[1] == 'gtavc'; g = G['vc' if vc else 'iii']
f32 = lambda *v: struct.pack('<%df' % len(v), *v)
STACK, CAR, CAM, STOP = 0x70000000, 0x71000000, 0x71001000, 0x71002000
# where the checks start (in view / out of view), where a car survives, where it is deleted; the player's place on the stack, camera
if vc: IN, OUT, ALIVE, DEAD, PX, CAMP, FLAG, MULT = 0x428AE5, 0x428BE0, (0x428BB0, 0x428C73), (0x428B1C, 0x428B8F, 0x428C53), 0x16C, None, 0x18, 0x7E477C
else: IN, OUT, ALIVE, DEAD, PX, CAMP, FLAG, MULT = 0x417A93, 0x417B82, (0x417BE4,), (0x417AF8, 0x417B65, 0x417BC7), 0x130, 0x18, 0x14, 0x6FADE8
def machine(changed):
    u = Uc(UC_ARCH_X86, UC_MODE_32); size = (len(g.d) + 0xFFFF) & ~0xFFFF
    u.mem_map(g.base, size); u.mem_write(g.base, bytes(g.d)); u.mem_map(STACK, 0x20000); u.mem_map(CAR, 0x10000)
    if changed:
        u.mem_write(g.base + 0x1000, open('far_image.bin', 'rb').read())
        seen = set()
        for l in open('far_values.txt'):
            a, v = l.split(); a = int(a); page = a & ~0xFFF
            for q in (page, page + 0x1000):
                if q not in seen and not g.base <= q < g.base + size: u.mem_map(q, 0x1000)
                seen.add(q)
            u.mem_write(a, f32(float(v)))
    u.mem_write(MULT, f32(1.0))
    return u
def survives(u, d, view):
    esp = STACK + 0x10000
    u.mem_write(CAR + 0x34, f32(d, 0, 0)); u.mem_write(CAR + 0x1FA, b'\0'); u.mem_write(CAM + 0x30, f32(0, 0, 0))
    u.mem_write(esp, b'\0' * 0x400); u.mem_write(esp + PX, f32(0, 0, 0))
    if CAMP: u.mem_write(esp + CAMP, struct.pack('<I', CAM))
    start = b'\xDB\xE3' + b'\xD9\xEE' * (3 if vc else 2) + b'\xE9'
    u.mem_write(STOP, start + struct.pack('<i', (IN if view else OUT) - (STOP + len(start) + 4)))
    if vc and view:   # VC: the distance and the car's own factor are already worked out: st2 = distance, st1 = 1
        u.mem_write(STOP + 0x40, f32(d)); u.mem_write(STOP, b'\xDB\xE3\xD9\x05' + struct.pack('<I', STOP + 0x40) + b'\xD9\xE8\xD9\xEE\xE9' + struct.pack('<i', IN - (STOP + 17)))
    u.reg_write(UC_X86_REG_ESP, esp); u.reg_write(UC_X86_REG_EBP if vc else UC_X86_REG_EBX, CAR)
    u.reg_write(UC_X86_REG_EDX, CAR + 0x34)
    u.mem_write(0x7E46B8, f32(0, 0, 0)) if vc else None   # VC reads the camera's place here
    end = []
    def step(u, a, n, _):
        if a in ALIVE or a in DEAD: end.append(a in ALIVE); u.emu_stop()
    h = u.hook_add(UC_HOOK_CODE, step)
    u.emu_start(STOP, 0, count=400); u.hook_del(h)
    return end[0]
def spans(u, view):
    ok = [d for d in range(5, 400) if survives(u, d, view)]
    return '%d to %d m' % (ok[0], ok[-1]) if ok and len(ok) == ok[-1] - ok[0] + 1 else str(ok[:3]) + '...'
def spots(u, dist, tries=3000):
    # III only: the game's own search for a road spot at a distance, on a grid of streets 60 m apart, nodes every 20 m
    this = 0x8F6754; n = {}; 
    for a in range(-30, 31):
        for b in range(-30, 31):
            if a % 3 == 0 or b % 3 == 0: n[(a, b)] = len(n)
    links = []
    for (a, b), i in n.items():
        near = [n[q] for q in ((a + 1, b), (a - 1, b), (a, b + 1), (a, b - 1)) if q in n and (q[1] == b and b % 3 == 0 or q[0] == a and a % 3 == 0)]
        u.mem_write(this + i * 32, f32(a * 20.0, b * 20.0, 0)); u.mem_write(this + i * 32 + 0x18, struct.pack('<hbB', len(links), len(near), 0)); links += near
    u.mem_write(this + 0x3434A, struct.pack('<%dh' % len(links), *links)); u.mem_write(this + 0x45BDC, struct.pack('<I', len(n)))
    u.mem_write(0x5A41D0, b'\xA1' + struct.pack('<I', STOP + 0x80) + b'\xC3')   # rand()
    found = []
    for _ in range(tries):
        out = STOP + 0x100; esp = STACK + 0x10000
        u.mem_write(STOP + 0x80, struct.pack('<I', random.randrange(65536)))
        u.mem_write(esp, struct.pack('<I', STOP + 0x200) + f32(0, 0, 1, 0, dist, 0.707) + struct.pack('<6I', 1, out, out + 16, out + 20, out + 24, 0))
        u.reg_write(UC_X86_REG_ESP, esp); u.reg_write(UC_X86_REG_ECX, this)
        u.emu_start(0x42BF10, STOP + 0x200, count=200000)
        if u.reg_read(UC_X86_REG_EAX) & 255: x, y = struct.unpack('<2f', u.mem_read(out, 8)); found.append((x * x + y * y) ** .5)
    return found
random.seed(1)
for changed in (False, True):
    u = machine(changed); print(sys.argv[1], 'as changed' if changed else 'as the game was')
    print('   a new car stays in view:', spans(u, True), '| out of view:', spans(u, False))
    if not vc:
        for d in ((240.0, 65.0) if changed else (120.0, 40.0)):
            s = spots(u, d); near = d < 100
            keep = sum(1 for q in s if survives(u, int(q + .5), not near))
            print('   road spots asked for at %d m: %d of 3000 tries found one, %d to %d m; %d of them stay' % (d, len(s), min(s or [0]), max(s or [0]), keep))
