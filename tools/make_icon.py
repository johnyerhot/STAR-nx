# STAR's icon: the sign the game is known by, drawn anew (no data of the game's is used): a long spike with three arms on
# each side, white with a green glow, on a dark square.
# Draws every size by itself and writes them into one Windows icon file; only numpy is needed. The file is in the
# repository (src/star/star.ico): this is run again only when the drawing is changed.
#   python tools/make_icon.py [src/star/star.ico] [--sheet <a picture with all sizes, .png>]
# The small sizes are drawn on their own pixel grid (spike and arms on whole pixels), not scaled from the big one.
import os
import struct
import sys
import zlib

import numpy as np

WHITE, GREEN = (0xF2, 0xFF, 0xF4), (0x2E, 0xD8, 0x6E)
NEAR, FAR = (0x10, 0x33, 0x24), (0x05, 0x0A, 0x09)  # the square: behind the sign, and at its corners

# In units of a grid: the square (margin, corner), the spike (top, widest place, foot, width at the top, there and at the
# foot), the arms from the inner to the outer (how far out the tip is, its height, the height of the joint, width at the
# tip and at the joint), how far the glow reaches and how much of an arm is its point.
LARGE = dict(grid=256, margin=6, corner=46, spike=(13, 168, 245, 2, 12, 1.5), glow=15, point=.16,
             arms=((40, 106, 158, 14, 7), (70, 103, 176, 14, 7.5), (103, 96, 195, 17, 9)))
PX48 = dict(grid=48, margin=0, corner=9, spike=(2, 32, 46.5, 1, 3, .8), glow=3.2, point=.12,
            arms=((7, 20, 29.5, 2.6, 2), (13, 19.5, 33.5, 2.6, 2), (19.5, 18.5, 37.5, 3, 2.2)))
PX40 = dict(grid=40, margin=0, corner=8, spike=(1.5, 27, 39, 1, 2.6, .8), glow=2.8, point=.1,
            arms=((6, 16.5, 24.5, 2.2, 1.7), (11, 16, 28, 2.2, 1.8), (16.2, 15, 31.5, 2.5, 1.9)))
PX32 = dict(grid=32, margin=0, corner=6, spike=(1, 21, 31.5, 1, 2.2, .8), glow=2.2, point=.08,
            arms=((4.5, 13, 19, 1.8, 1.5), (8.5, 12.5, 22.2, 1.8, 1.5), (12.8, 12, 25.6, 2, 1.6)))
PX24 = dict(grid=24, margin=0, corner=5, spike=(.5, 15, 23.6, 1, 2, .8), glow=1.7, point=0,
            arms=((3.5, 9, 13.6, 1.25, 1.2), (6.5, 8.6, 16.4, 1.25, 1.2), (9.6, 8.4, 19.4, 1.4, 1.3)))
PX20 = dict(grid=20, margin=0, corner=4, spike=(.5, 13, 19.8, 1, 2, .9), glow=1.4, point=0,
            arms=((4.3, 7, 12.6, 1.35, 1.3), (8, 6.8, 16.2, 1.5, 1.4)))
PX16 = dict(grid=16, margin=0, corner=3, spike=(.3, 10, 15.9, 1.1, 2, 1), glow=1.2, point=0,
            arms=((3.5, 5.6, 10, 1.2, 1.1), (6.4, 5.2, 13, 1.3, 1.2)))
SIZES = ((16, PX16), (20, PX20), (24, PX24), (32, PX32), (40, PX40), (48, PX48), (64, LARGE), (128, LARGE), (256, LARGE))


def strokes(d):
    """The sign as short pieces: (x, y, half width) at both ends, x counted from the middle."""
    top, wide, foot, w_top, w_wide, w_foot = d["spike"]
    out = [((0, top, w_top / 2), (0, wide, w_wide / 2)), ((0, wide, w_wide / 2), (0, foot, w_foot / 2))]
    for reach, tip, joint, w_tip, w_joint in d["arms"]:
        rise = joint - tip
        p = ((0, joint), (reach * .47, joint - rise * .06), (reach * .74, joint - rise * .34), (reach, tip))
        line = []
        for k in range(41):
            t = k / 40
            c = ((1 - t) ** 3, 3 * t * (1 - t) ** 2, 3 * t * t * (1 - t), t ** 3)
            line.append((sum(a * q[0] for a, q in zip(c, p)), sum(a * q[1] for a, q in zip(c, p)), (w_joint + (w_tip - w_joint) * min(t / .8, 1)) / 2))
            if t > 1 - d["point"]:  # the tip: a blade's, its point on the outer side
                px, py, r = line[-1]
                less = r * (t - 1 + d["point"]) / d["point"] * .92
                line[-1] = (px + less * .75, py - less * .1, r - less)
        for a, b in zip(line, line[1:]):
            out.append((a, b))
    return out


def draw(size, d):
    """One size: an array (size, size, 4) of red, green, blue, alpha, 0 to 255."""
    fine = 4 if size >= 128 else 8 if size >= 40 else 16  # looks per pixel and direction
    grid = d["grid"]
    at = (np.arange(size * fine) + .5) * grid / (size * fine)
    x, y = np.meshgrid(at, at)
    middle = grid / 2

    half, corner = middle - d["margin"], d["corner"]
    dx, dy = np.maximum(np.abs(x - middle) - (half - corner), 0), np.maximum(np.abs(y - middle) - (half - corner), 0)
    alpha = (dx * dx + dy * dy <= corner * corner).astype(np.float32)

    away = np.clip(np.hypot(x - middle, y - grid * .58) / (grid * .62), 0, 1)[..., None]
    picture = np.array(NEAR) * (1 - away) + np.array(FAR) * away

    side = np.abs(x - middle)  # both sides alike
    outside = np.full(x.shape, 1e9)  # how far each place is from the sign's edge
    for (x0, y0, r0), (x1, y1, r1) in strokes(d):
        vx, vy = x1 - x0, y1 - y0
        t = np.clip(((side - x0) * vx + (y - y0) * vy) / (vx * vx + vy * vy), 0, 1)
        np.minimum(outside, np.hypot(side - (x0 + t * vx), y - (y0 + t * vy)) - (r0 + t * (r1 - r0)), out=outside)
    glow = (np.clip(1 - outside / d["glow"], 0, 1) ** 1.8 * .9)[..., None]
    picture = picture * (1 - glow) + np.array(GREEN) * glow
    picture[outside <= 0] = WHITE

    def small(a):
        return a.reshape(size, fine, size, fine, -1).mean(axis=(1, 3))
    cover = small(alpha[..., None])
    colour = small(picture * alpha[..., None]) / np.maximum(cover, 1e-6)
    return np.clip(np.concatenate([colour, cover * 255], axis=-1) + .5, 0, 255).astype(np.uint8)


def png(rgba):
    h, w = rgba.shape[:2]
    rows = np.concatenate([np.zeros((h, 1), np.uint8), rgba.reshape(h, w * 4)], axis=1).tobytes()

    def part(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))
    return (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows, 9)) + part(b"IEND", b""))


def bitmap(rgba):
    """The older form inside an icon file: 32 bits a pixel from the bottom up, then the 1-bit mask."""
    h, w = rgba.shape[:2]
    colours = rgba[::-1, :, [2, 1, 0, 3]].tobytes()
    row = (w + 31) // 32 * 4
    mask = b"".join(np.packbits(line == 0).tobytes().ljust(row, b"\0") for line in rgba[::-1, :, 3])
    return struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, len(colours) + len(mask), 0, 0, 0, 0) + colours + mask


def main():
    arguments = sys.argv[1:]
    sheet = None
    if "--sheet" in arguments:
        i = arguments.index("--sheet")
        sheet = arguments[i + 1]
        del arguments[i:i + 2]
    target = arguments[0] if arguments else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "star", "star.ico")
    pictures = [draw(size, d) for size, d in SIZES]
    entries = [png(p) if p.shape[0] >= 256 else bitmap(p) for p in pictures]
    head, at = struct.pack("<HHH", 0, 1, len(entries)), 6 + 16 * len(entries)
    for p, data in zip(pictures, entries):
        side = p.shape[0] % 256  # 0 stands for 256
        head += struct.pack("<BBBBHHII", side, side, 0, 0, 1, 32, len(data), at)
        at += len(data)
    with open(target, "wb") as f:
        f.write(head + b"".join(entries))
    print(f"{target}: {len(entries)} sizes, {at} bytes")
    if sheet:  # dark and light, every size as it is and the small ones six times larger
        page = np.zeros((2 * 560, 1180, 3), np.float32)
        for half, shade in enumerate((0x20, 0xE9)):
            page[half * 560:half * 560 + 560] = shade
            left, below = 16, 16
            for p in reversed(pictures):
                put(page, p, left, half * 560 + 16)
                if p.shape[0] <= 48:
                    put(page, np.repeat(np.repeat(p, 6, 0), 6, 1), below, half * 560 + 290 - (18 if p.shape[0] == 48 else 0))
                    below += p.shape[0] * 6 + 12
                left += p.shape[0] + 16
        rgba = np.full(page.shape[:2] + (4,), 255, np.uint8)
        rgba[..., :3] = np.clip(page + .5, 0, 255)
        with open(sheet, "wb") as f:
            f.write(png(rgba))


def put(page, picture, left, top):
    h, w = picture.shape[:2]
    h, w = min(h, page.shape[0] - top), min(w, page.shape[1] - left)
    if w <= 0 or h <= 0:
        return
    part, cover = picture[:h, :w, :3].astype(np.float32), picture[:h, :w, 3:].astype(np.float32) / 255
    page[top:top + h, left:left + w] = page[top:top + h, left:left + w] * (1 - cover) + part * cover


main()
