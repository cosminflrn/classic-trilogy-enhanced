# Reads the owner's three game .exe files (never committed: CTE_EXES = their folder) for pattern work.
# Usage: python3 -c "from img import G; print(G['vc'].dis(0x49A01C, 20))"
import pefile, re, sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_32
class Img:
    def __init__(s, path):
        pe = pefile.PE(path, fast_load=True); s.base = pe.OPTIONAL_HEADER.ImageBase
        size = pe.OPTIONAL_HEADER.SizeOfImage; s.d = bytearray(size)
        hdr = pe.get_memory_mapped_image()[:0x1000]; s.d[:len(hdr)] = hdr
        for sec in pe.sections:
            raw = sec.get_data(); n = min(len(raw), sec.Misc_VirtualSize or len(raw))
            s.d[sec.VirtualAddress:sec.VirtualAddress+n] = raw[:n]
        s.md = Cs(CS_ARCH_X86, CS_MODE_32); s.md.detail = False
    def find(s, pat):
        rx = b''.join(b'.' if t in ('?', '??') else re.escape(bytes([int(t, 16)])) for t in pat.split())
        return [s.base + m.start() for m in re.finditer(rx, bytes(s.d), re.S)]
    def u32(s, a): return int.from_bytes(s.d[a-s.base:a-s.base+4], 'little')
    def dis(s, a, n=30):
        out = []
        for i in s.md.disasm(bytes(s.d[a-s.base:a-s.base+n*8]), a):
            out.append("%08X  %-24s %s %s" % (i.address, i.bytes.hex(), i.mnemonic, i.op_str)); 
            if len(out) >= n: break
        return "\n".join(out)
    def calls_to(s, target):
        res = []
        for m in re.finditer(b'\xE8', bytes(s.d)):
            a = s.base + m.start(); rel = int.from_bytes(s.d[m.start()+1:m.start()+5], 'little', signed=True)
            if (a + 5 + rel) & 0xFFFFFFFF == target: res.append(a)
        return res
import os
EXES = os.environ.get('CTE_EXES', 'exes')
G = {k: Img(os.path.join(EXES, '%s.exe' % v)) for k, v in [('iii','gta3'),('vc','gta-vc'),('sa','gta_sa')]}
