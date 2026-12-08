"""Minimal x86 minidump reader: exception, modules, unloaded modules, faulting thread's
registers and a heuristic stack scan (dwords that point into loaded modules' code).
Usage: python tools/dumpinfo.py file.dmp [stack_dwords]"""
import struct, sys

data = open(sys.argv[1], "rb").read()
nscan = int(sys.argv[2]) if len(sys.argv) > 2 else 400
sig, ver, nstreams, dir_rva = struct.unpack_from("<4sIII", data, 0)
streams = {}
for i in range(nstreams):
    t, size, rva = struct.unpack_from("<III", data, dir_rva + i * 12)
    streams[t] = (rva, size)

def mstr(rva):
    n = struct.unpack_from("<I", data, rva)[0]
    return data[rva + 4:rva + 4 + n].decode("utf-16le")

mods = []
rva, _ = streams[4]
n = struct.unpack_from("<I", data, rva)[0]
for i in range(n):
    o = rva + 4 + i * 108
    base, size, cks, ts, name_rva = struct.unpack_from("<QIIII", data, o)
    mods.append((base, size, mstr(name_rva).split("\\")[-1], ts))
mods.sort()
unl = []
if 14 in streams:
    rva, _ = streams[14]
    hs, es, cnt = struct.unpack_from("<III", data, rva)
    for i in range(cnt):
        base, size, cks, ts, name_rva = struct.unpack_from("<QIIII", data, rva + hs + i * es)
        unl.append((base, size, mstr(name_rva)))

def where(a):
    for b, s, nm, _ in mods:
        if b <= a < b + s: return "%s+0x%x" % (nm, a - b)
    for b, s, nm in unl:
        if b <= a < b + s: return "UNLOADED %s+0x%x" % (nm, a - b)
    return None

# memory ranges
mem = []
if 9 in streams:
    rva, _ = streams[9]
    cnt, base_rva = struct.unpack_from("<QQ", data, rva)
    off = base_rva
    for i in range(cnt):
        start, size = struct.unpack_from("<QQ", data, rva + 16 + i * 16)
        mem.append((start, size, off)); off += size
if 5 in streams:
    rva, _ = streams[5]
    cnt = struct.unpack_from("<I", data, rva)[0]
    for i in range(cnt):
        start, size, drva = struct.unpack_from("<QII", data, rva + 4 + i * 16)
        mem.append((start, size, drva))

def read(a, n):
    for s, sz, off in mem:
        if s <= a and a + n <= s + sz: return data[off + a - s: off + a - s + n]
    return None

print("== modules")
for b, s, nm, ts in mods: print("  %08x %08x %s" % (b, s, nm))
print("== unloaded")
for b, s, nm in unl: print("  %08x %08x %s" % (b, s, nm))

rva, _ = streams[6]
tid, _a = struct.unpack_from("<II", data, rva)
code, flags, rec, addr, nparams = struct.unpack_from("<IIQQI", data, rva + 8)
params = struct.unpack_from("<15Q", data, rva + 8 + 32)
ctx_size, ctx_rva = struct.unpack_from("<II", data, rva + 8 + 152)
print("== exception thread %d code %08x addr %08x (%s) params %s" % (tid, code, addr, where(addr), [hex(p) for p in params[:nparams]]))
ctx = data[ctx_rva:ctx_rva + ctx_size]
regs = dict(zip(["edi", "esi", "ebx", "edx", "ecx", "eax", "ebp", "eip", "cs", "eflags", "esp"],
                struct.unpack_from("<11I", ctx, 0x9c)))
print("  " + " ".join("%s=%08x" % (k, v) for k, v in regs.items()))
for k in ("eip", "eax", "ecx", "edx", "esi", "edi", "ebx", "ebp"):
    w = where(regs[k])
    if w: print("  %s -> %s" % (k, w))
print("== stack scan from esp")
esp = regs["esp"]
for i in range(nscan):
    b = read(esp + i * 4, 4)
    if b is None: print("  (stack not in dump at %08x)" % (esp + i * 4)); break
    v = struct.unpack("<I", b)[0]
    w = where(v)
    if w: print("  [esp+%03x] %08x %s" % (i * 4, v, w))

# all threads: eip
rva, _ = streams[3]
cnt = struct.unpack_from("<I", data, rva)[0]
print("== threads")
for i in range(cnt):
    o = rva + 4 + i * 48
    t_id = struct.unpack_from("<I", data, o)[0]
    csz, crva = struct.unpack_from("<II", data, o + 40)
    c = data[crva:crva + csz]
    eip, esp_t = struct.unpack_from("<I", c, 0xb8)[0], struct.unpack_from("<I", c, 0xc4)[0]
    print("  tid %5d eip %08x %s" % (t_id, eip, where(eip)))
