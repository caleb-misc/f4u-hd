"""Draws f4uhd.ico (16, 32, 48 px, 32-bit BMP images, no extra library): a blue rounded square with white "HD"."""
import struct

H = ["X...X", "X...X", "X...X", "XXXXX", "X...X", "X...X", "X...X"]
D = ["XXXX.", "X...X", "X...X", "X...X", "X...X", "X...X", "XXXX."]


def image(s):
    px = [[(0, 0, 0, 0)] * s for _ in range(s)]   # B, G, R, A
    r = max(2, s // 5)
    for y in range(s):
        for x in range(s):
            dx = max(r - x, x - (s - 1 - r), 0)
            dy = max(r - y, y - (s - 1 - r), 0)
            if dx * dx + dy * dy <= r * r:
                t = y / s
                px[y][x] = (int(200 - 60 * t), int(110 - 40 * t), int(30 + 10 * t), 255)   # blue, darker at the bottom
    k = max(1, int(s * 0.74) // 11)
    w, h = 11 * k, 7 * k
    ox, oy = (s - w) // 2, (s - h) // 2
    for ci, glyph in enumerate((H, D)):
        for gy, row in enumerate(glyph):
            for gx, c in enumerate(row):
                if c != "X":
                    continue
                for yy in range(k):
                    for xx in range(k):
                        px[oy + gy * k + yy][ox + (ci * 6 + gx) * k + xx] = (255, 255, 255, 255)
    data = b"".join(struct.pack("<BBBB", *px[y][x]) for y in range(s - 1, -1, -1) for x in range(s))
    mask = b"\x00" * (((s + 31) // 32) * 4 * s)
    hdr = struct.pack("<IiiHHIIiiII", 40, s, s * 2, 1, 32, 0, len(data) + len(mask), 0, 0, 0, 0)
    return hdr + data + mask


sizes = (16, 32, 48)
imgs = [image(s) for s in sizes]
out = struct.pack("<HHH", 0, 1, len(sizes))
off = 6 + 16 * len(sizes)
for s, b in zip(sizes, imgs):
    out += struct.pack("<BBBBHHII", s, s, 0, 0, 1, 32, len(b), off)
    off += len(b)
open("f4uhd.ico", "wb").write(out + b"".join(imgs))
print("f4uhd.ico", len(out) + sum(len(b) for b in imgs), "bytes")
