"""Side-by-side zoomed crop of two 32-bit top-down BMPs (from test_d3d9 shot) into a PNG.
Usage: python tools/bmpcmp.py a.bmp b.bmp out.png x0 y0 w h zoom"""
import struct, sys, zlib

def load(p):
    d = open(p, "rb").read()
    off = struct.unpack_from("<I", d, 10)[0]
    w, h = struct.unpack_from("<ii", d, 18)
    h = abs(h)
    return w, h, d[off:]

a, b, out = sys.argv[1:4]
x0, y0, cw, ch, z = map(int, sys.argv[4:9])
wa, ha, pa = load(a)
wb, hb, pb = load(b)
changed = sum(1 for i in range(0, len(pa), 4) if pa[i:i + 3] != pb[i:i + 3])
print("changed pixels", changed)
W = (cw * z) * 2 + 10
rows = []
for y in range(ch * z):
    sy = y0 + y // z
    row = bytearray()
    for img, w in ((pa, wa), (pb, wb)):
        for x in range(cw * z):
            sx = x0 + x // z
            i = (sy * w + sx) * 4
            row += bytes((img[i + 2], img[i + 1], img[i]))
        if img is pa: row += bytes((255, 0, 0)) * 10
    rows.append(b"\0" + bytes(row))
raw = b"".join(rows)
def chunk(t, c): return struct.pack(">I", len(c)) + t + c + struct.pack(">I", zlib.crc32(t + c) & 0xffffffff)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, ch * z, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
open(out, "wb").write(png)
