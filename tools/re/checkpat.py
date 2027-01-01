# Checks every code pattern used for a single match in plugin/src/tweaks.cpp and play.inl against the three .exe files (run before every push).
import re, os, sys
here = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, here)
from img import G
src = ''.join(open(os.path.join(here, '..', '..', 'plugin', 'src', f)).read() for f in ('tweaks.cpp', 'play.inl'))
pats = sorted(set(re.findall(r'(?<!Find\()"((?:[0-9A-F]{2}|\?\?)(?: (?:[0-9A-F]{2}|\?\?)){7,})"', src)))
bad = 0
for p in pats:
    c = {k: len(G[k].find(p)) for k in ('iii', 'vc', 'sa')}
    if not any(v == 1 for v in c.values()) or any(v > 1 for v in c.values()):
        print(c, p[:90]); bad += 1
print(len(pats), 'patterns,', bad, 'not unique-somewhere or ambiguous (9 expected: 3 only exist in memory after mods, 6 are looked for and counted several at a time)')
# gta_sa.exe reads some of its own code bytes as keys ("not reg / xor reg, [code]"): no fixed function address may sit on one
d = bytes(G['sa'].d); keys = [int.from_bytes(d[i+2:i+6], 'little') for i in range(2, len(d) - 6)
        if d[i] == 0x33 and (d[i+1] & 0xC7) == 5 and d[i-2] == 0xF7 and (d[i-1] & 0xF8) == 0xD0]
for a in sorted(set(int(x, 16) for x in re.findall(r'return Fn\(img, (0x[0-9A-Fa-f]+)', src))):
    if any(a < k + 4 and k < a + 5 for k in keys): print('on a key (hook its calls instead):', hex(a))
