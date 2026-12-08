"""FSW.DLL string id (0x103e6d80): CRC-32 (MSB-first table at 0x106e09e0) over characters mapped
through the table at 0x106e0de0 (case folding). Computes ids and finds them in FSW.DLL's code.
Usage: python -I tools/fswhash.py FSW.DLL string [string...]"""
import struct, sys
sys.path.insert(0, __file__.rsplit('\\', 1)[0].rsplit('/', 1)[0])
from xref import load, va2off, off2va

def tables(b, base, secs):
    o = va2off(secs, base, 0x106e09e0)
    crc = struct.unpack_from('<256I', b, o)
    m = b[va2off(secs, base, 0x106e0de0):][:256]
    return crc, m

def fsw_id(s, crc, m, seed=0):
    h = ~seed & 0xffffffff
    for ch in s.encode():
        h = ((h << 8) & 0xffffffff) ^ crc[m[ch] ^ (h >> 24)]
    return ~h & 0xffffffff

if __name__ == '__main__':
    b, base, secs = load(sys.argv[1])
    crc, m = tables(b, base, secs)
    for s in sys.argv[2:]:
        h = fsw_id(s, crc, m)
        refs = []
        i = b.find(struct.pack('<I', h))
        while i >= 0:
            refs.append(f'{off2va(secs, base, i):08x}')
            i = b.find(struct.pack('<I', h), i + 1)
        print(f'{s!r}: {h:08x}  found at {refs}')
