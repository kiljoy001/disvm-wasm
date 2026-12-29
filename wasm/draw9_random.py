#!/usr/bin/env python3
"""Random draw9 streams for run_draw9.py: every message the C engine takes."""
import random
import struct
import sys

W, H = 1024, 600


def rect(r, w, h, over=0):
    x0, y0 = r.randint(-over, w - 1), r.randint(-over, h - 1)
    return x0, y0, r.randint(x0 + 1, w + over), r.randint(y0 + 1, h + over)


def stream(seed: int) -> bytes:
    r = random.Random(seed)
    out = bytearray()
    size = {0: (W, H)}

    def alloc(i, w, h, repl, color):
        size[i] = (w, h)
        out.extend(b"b" + struct.pack("<IIBIB8iI", i, 0, 0, 0x08182848, repl,
                                      0, 0, w, h, 0, 0, w, h, color))

    alloc(1, 1, 1, 0, 0x3366CCFF)
    for i in range(2, 8):
        w, h = r.randint(1, 60), r.randint(1, 60)
        alloc(i, w, h, r.randint(0, 1), r.getrandbits(32))
        out.extend(b"w" + struct.pack("<I4i", i, 0, 0, w, h) + r.randbytes(w * h * 4))
    alloc(8, 200, 12, 1, 0)
    out.extend(b"y" + struct.pack("<I4i", 8, 0, 0, 200, 12) + r.randbytes(200 * 12 * 4))
    out.extend(b"i" + struct.pack("<IIB", 1, 20, 9))
    for c in range(60, 80):
        x = (c - 60) * 10
        p = (0, 0) if c % 2 else (r.randint(1, 5), 0)
        out.extend(b"l" + struct.pack("<IIH4i2ibb", 1, 8, c, x, 0, x + 9, 12, *p,
                                      r.randint(-3, 3), r.randint(4, 12)))
    for _ in range(300):
        k = r.choice("dddddLeEssxcbfO")
        img = r.randint(1, 7)
        if k == "O" or r.random() < .3:
            out.extend(b"O" + bytes([r.choice([0, 5, 10, 11])]))
        if k == "d":
            mask = r.choice([0, 0, 0, r.randint(1, 7)])
            dst = r.choice([0, 0, 0, 2])
            src = r.choice([1, 1, img, dst])
            if src not in size or dst not in size or (mask and mask not in size):
                continue
            out.extend(b"d" + struct.pack("<III4i2i2i", dst, src, mask,
                                          *rect(r, *size[dst], 20),
                                          *(r.randint(-30, 90) for _ in range(4))))
        elif k == "L" and img in size:
            out.extend(b"L" + struct.pack("<I2i2iIIIIii", 0,
                                          *(r.randint(-50, 1100) for _ in range(4)),
                                          0, 0, r.randint(0, 3), img, 0, 0))
        elif k in "eE" and img in size:
            out.extend(k.encode() + struct.pack("<II2iIII2iII", 0, img,
                                                r.randint(0, W), r.randint(0, H),
                                                r.randint(0, 60), r.randint(0, 60),
                                                r.randint(1, 20), 3, 5, 0, 0))
        elif k in "sx" and img in size:
            n = r.randint(0, 12)
            out.extend(k.encode() + struct.pack("<III2i4i2iH", 0, r.choice([0, 1, img]), 1,
                                                r.randint(-20, W), r.randint(0, H),
                                                0, 0, W, H, 2, 3, n))
            if k == "x":
                out.extend(struct.pack("<I2i", r.choice([0, 1]), 0, 0))
            out.extend(struct.pack("<%dH" % n, *(r.randint(55, 85) for _ in range(n))))
        elif k == "c":
            out.extend(b"c" + struct.pack("<IB4i", 0, 0, *(rect(r, W, H) if r.random() < .5 else (0, 0, W, H))))
        elif k == "b" and r.random() < .5:
            alloc(1, 1, 1, 0, r.getrandbits(32))
        elif k == "f" and img > 1 and r.random() < .3 and img in size:
            out.extend(b"f" + struct.pack("<I", img))
            del size[img]
    out.extend(b"v")
    return bytes(out)


if __name__ == "__main__":
    for s in range(int(sys.argv[2])):
        with open(f"{sys.argv[1]}/r{s}", "wb") as f:
            f.write(stream(s))
