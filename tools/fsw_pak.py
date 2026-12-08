"""Full Spectrum Warrior (PC) .PAK lister / extractor.

A PAK is a memory image saved by the engine: a 0x800-byte header, then the image (its pointers
are absolute addresses of the machine that built it), then other blocks. The game reads the
named files of a PAK through a directory: dword count, then count x (name hash, size, pointer).
Header +0x1A4 is the directory's address. The image base is page aligned, so the directory's
file offset is found by trying offset = 0x800 + (dir - base) for page-aligned bases and checking
the entries. Names are recovered by hashing every string found in the PAK, FSW.DLL and the
other PAKs with the engine's string hash (CRC-32, MSB-first, case-folded; see fswhash.py).
Unknown names are written as <hash>.bin.

Usage:
  python -I fsw_pak.py list    <game dir> <pak> [...]
  python -I fsw_pak.py extract <game dir> <out dir> <pak> [...]
"""
import os, re, struct, sys

def crc_tables(dll):
    b = open(dll, 'rb').read()
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    nsec = struct.unpack_from('<H', b, pe + 6)[0]
    optsz = struct.unpack_from('<H', b, pe + 20)[0]
    base = struct.unpack_from('<I', b, pe + 52)[0]
    def off(va):
        for i in range(nsec):
            o = pe + 24 + optsz + i * 40
            vsz, rva, rsz, raw = struct.unpack_from('<IIII', b, o + 8)
            if base + rva <= va < base + rva + rsz: return raw + va - base - rva
    crc = struct.unpack_from('<256I', b, off(0x106e09e0))
    fold = b[off(0x106e0de0):off(0x106e0de0) + 256]
    # sanity check against a known id ("APPLY_CHEAT" -> 0xb8739aa8, compared in FSW.DLL's menu code)
    if fsw_hash(b'APPLY_CHEAT', crc, fold) != 0xb8739aa8:
        sys.exit('FSW.DLL tables not found (unknown build?)')
    return crc, fold, b

def fsw_hash(s, crc, fold):
    h = 0xffffffff
    for ch in s:
        h = ((h << 8) & 0xffffffff) ^ crc[fold[ch] ^ (h >> 24)]
    return ~h & 0xffffffff

def entries_at(b, base, dirp):
    o = 0x800 + dirp - base
    if not 0x800 <= o <= len(b) - 4: return []
    n = struct.unpack_from('<I', b, o)[0]
    if not 1 <= n <= 100000 or o + 4 + 12 * n > len(b): return []
    ents = [struct.unpack_from('<3I', b, o + 4 + 12 * i) for i in range(n)]
    if any(h == 0 or not 0x800 <= q - base + 0x800 <= len(b) - s for h, s, q in ents): return []
    return [(h, s, q - base + 0x800) for h, s, q in ents]

def directory(b):
    """The (base, entries) candidate with the most entries that all make sense, for the main
    directory (header +0x1A4), plus the level directory (header +0x1A0) at the same base."""
    dirp = struct.unpack_from('<I', b, 0x1a4)[0]
    best = (None, [])
    for k in range(0, len(b), 0x1000):  # page-aligned bases from the directory's page downwards
        base = (dirp & ~0xfff) - k
        if base <= 0: break
        o = 0x800 + dirp - base
        if o + 4 > len(b): break
        n = struct.unpack_from('<I', b, o)[0]
        if not 1 <= n <= 100000 or n <= len(best[1]) or o + 4 + 12 * n > len(b): continue
        ents = [struct.unpack_from('<3I', b, o + 4 + 12 * i) for i in range(n)]
        if len({h for h, s, q in ents}) != n or any(h == 0 for h, s, q in ents): continue
        if all(0x800 <= q - base + 0x800 and q - base + 0x800 + s <= len(b) for h, s, q in ents):
            best = (base, [(h, s, q - base + 0x800) for h, s, q in ents])
    if best[0]:
        seen = {h for h, s, o in best[1]}
        best[1].extend(e for e in entries_at(b, best[0], struct.unpack_from('<I', b, 0x1a0)[0]) if e[0] not in seen)
    return best

STR = re.compile(rb'[\x21-\x7e][\x20-\x7e]{1,120}')

def candidate_names(blobs):
    names = set()
    for blob in blobs:
        for m in STR.finditer(blob):
            s = m.group()
            names.add(s)
            for part in re.split(rb'[|"\\/ ,=:;]', s):  # names inside paths and lists
                if len(part) > 1: names.add(part)
    return names

def main():
    if len(sys.argv) < 4: sys.exit(__doc__)
    cmd, game = sys.argv[1], sys.argv[2]
    out = sys.argv[3] if cmd == 'extract' else None
    paks = sys.argv[4:] if cmd == 'extract' else sys.argv[3:]
    crc, fold, dll = crc_tables(os.path.join(game, 'FSW.DLL'))
    datas = {p: open(p, 'rb').read() for p in paks}
    want = set()
    dirs = {}
    for p, b in datas.items():
        base, ents = directory(b)
        dirs[p] = (base, ents)
        want |= {h for h, s, o in ents}
    names = {}
    for blob in [dll] + list(datas.values()):
        for s in candidate_names([blob]):
            h = fsw_hash(s, crc, fold)
            if h in want and h not in names: names[h] = s.decode('latin-1')
        if want <= names.keys(): break
    for p, (base, ents) in dirs.items():
        b = datas[p]
        print(f'{os.path.basename(p)}: {len(ents)} files' + (f' (image base {base:08x})' if base else ' (directory not found)'))
        for h, s, o in ents:
            name = names.get(h, f'{h:08x}.bin')
            print(f'  {name:40} {s:10} bytes  at 0x{o:x}')
            if out:
                d = os.path.join(out, os.path.splitext(os.path.basename(p))[0])
                os.makedirs(d, exist_ok=True)
                with open(os.path.join(d, re.sub(r'[<>:"/\\|?*]', '_', name)), 'wb') as f:
                    f.write(b[o:o + s])

if __name__ == '__main__':
    main()
