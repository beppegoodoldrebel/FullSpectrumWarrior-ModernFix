"""List direct calls (E8 rel32) to a function in FSW.DLL, also through its incremental-link thunk,
and disassemble a few instructions after each call.
Usage: python -I tools/callers.py FSW.DLL 0xVA [after_bytes]"""
import struct, sys
sys.path.insert(0, __file__.rsplit('\\', 1)[0].rsplit('/', 1)[0])
from xref import load, va2off, off2va
import capstone

b, base, secs = load(sys.argv[1])
target = int(sys.argv[2], 16)
after = int(sys.argv[3]) if len(sys.argv) > 3 else 24
text = [s for s in secs if s[0] == '.text'][0]
t0, t1 = text[3], text[3] + text[4]
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
targets = {target}
# thunks: E9 rel32 jumping to the target
for i in range(t0, t1 - 5):
    if b[i] == 0xE9 and off2va(secs, base, i) + 5 + struct.unpack_from('<i', b, i + 1)[0] == target:
        targets.add(off2va(secs, base, i))
print('targets', [hex(t) for t in targets])
for i in range(t0, t1 - 5):
    if b[i] != 0xE8: continue
    va = off2va(secs, base, i)
    if va + 5 + struct.unpack_from('<i', b, i + 1)[0] in targets:
        print(f'-- call at {va:08x}')
        for ins in md.disasm(b[i:i + 5 + after], va):
            print(f'     {ins.address:08x} {ins.mnemonic} {ins.op_str}')
