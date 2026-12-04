"""Mean colour of named regions in two same-size screenshots (original driver vs ours), and the ratio.

Usage: python tools/compare_regions.py a.png b.png      (regions are in 1280x720 coordinates)
"""
import struct
import sys
import zlib

REGIONS = {  # x0, y0, x1, y1 on the 1280x720 captures of the first level's start position
    "left wall": (20, 120, 200, 330),
    "graffiti wall": (330, 220, 520, 330),
    "far wall": (660, 240, 800, 330),
    "lit wall right": (1100, 240, 1260, 330),
    "floor left": (40, 450, 400, 600),
    "floor right": (750, 450, 1200, 620),
    "snowbank left": (20, 360, 300, 430),
    "van": (900, 300, 1040, 370),
    "building top": (760, 20, 900, 90),
    "HUD": (1130, 650, 1250, 705),
}


def load_png(path):
    data = open(path, "rb").read()
    pos, idat = 8, b""
    while pos < len(data):
        n, t = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if t == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
        elif t == b"IDAT":
            idat += body
        pos += 12 + n
    bpp = {2: 3, 6: 4}[ctype]
    raw = zlib.decompress(idat)
    stride = w * bpp
    img, prev = [], bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        img.append(line)
        prev = line
    return w, h, bpp, img


def mean(img, bpp, r):
    x0, y0, x1, y1 = r
    s, n = [0, 0, 0], 0
    for y in range(y0, y1):
        row = img[y]
        for x in range(x0, x1):
            for c in range(3):
                s[c] += row[x * bpp + c]
            n += 1
    return [v / n for v in s]


def main():
    wa, ha, ba, a = load_png(sys.argv[1])
    wb, hb, bb, b = load_png(sys.argv[2])
    assert (wa, ha) == (wb, hb)
    print("%-16s %-22s %-22s %s" % ("region", "A rgb", "B rgb", "B/A luma"))
    for name, r in REGIONS.items():
        ma, mb = mean(a, ba, r), mean(b, bb, r)
        la = 0.299 * ma[0] + 0.587 * ma[1] + 0.114 * ma[2]
        lb = 0.299 * mb[0] + 0.587 * mb[1] + 0.114 * mb[2]
        print("%-16s %-22s %-22s %.3f" % (name, "%5.1f %5.1f %5.1f" % tuple(ma), "%5.1f %5.1f %5.1f" % tuple(mb),
                                          lb / la if la else 0))


if __name__ == "__main__":
    main()
