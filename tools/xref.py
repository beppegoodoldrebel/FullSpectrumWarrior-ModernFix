"""Find code references to strings (or addresses) in FSW.DLL and disassemble around them.
Usage: python -I tools/xref.py FSW.DLL [--dis N] needle [needle...]
A needle is a string (exact, NUL-terminated in the file) or 0x<VA>. Needs capstone for --dis."""
import struct, sys

def load(path):
    b = open(path, 'rb').read()
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    nsec = struct.unpack_from('<H', b, pe + 6)[0]
    optsz = struct.unpack_from('<H', b, pe + 20)[0]
    base = struct.unpack_from('<I', b, pe + 24 + 28)[0]
    secs = []
    for i in range(nsec):
        o = pe + 24 + optsz + i * 40
        name = b[o:o + 8].rstrip(b'\0').decode()
        vsz, va, rsz, raw = struct.unpack_from('<IIII', b, o + 8)
        secs.append((name, va, vsz, raw, rsz))
    return b, base, secs

def off2va(secs, base, off):
    for n, va, vsz, raw, rsz in secs:
        if raw <= off < raw + rsz: return base + va + off - raw
def va2off(secs, base, v):
    for n, va, vsz, raw, rsz in secs:
        if base + va <= v < base + va + rsz: return raw + v - base - va

def main():
    args = sys.argv[1:]
    path = args.pop(0)
    dis = 0
    if args and args[0] == '--dis': args.pop(0); dis = int(args.pop(0))
    b, base, secs = load(path)
    if args and args[0] == '--at':  # --at 0xVA bytes: plain disassembly
        import capstone
        v, n = int(args[1], 16), int(args[2])
        o = va2off(secs, base, v)
        for ins in capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32).disasm(b[o:o + n], v):
            print(f'   {ins.address:08x} {ins.bytes.hex():<16} {ins.mnemonic} {ins.op_str}')
        return
    text = [s for s in secs if s[0] == '.text'][0]
    t0, t1 = text[3], text[3] + text[4]
    for n in args:
        if n.startswith('0x'): targets = [int(n, 16)]
        else:
            s = n.encode() + b'\0'
            targets, i = [], b.find(s)
            while i >= 0:
                if i == 0 or b[i - 1] == 0: targets.append(off2va(secs, base, i))
                i = b.find(s, i + 1)
        for t in targets:
            print(f'== {n} @ {t:08x}')
            pat = struct.pack('<I', t)
            i = b.find(pat, t0, t1)
            while i >= 0:
                va = off2va(secs, base, i)
                print(f'   ref at {va:08x} (opcode byte before: {b[i-1]:02x})')
                if dis:
                    import capstone
                    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
                    start = i - dis
                    for ins in md.disasm(b[start:i + dis], off2va(secs, base, start)):
                        mark = '>>' if ins.address <= va < ins.address + ins.size else '  '
                        print(f'   {mark} {ins.address:08x} {ins.mnemonic} {ins.op_str}')
                i = b.find(pat, i + 1, t1)

if __name__ == '__main__':
    main()
