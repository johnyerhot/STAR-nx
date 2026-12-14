"""STAR.nro icon: an inverted stone tower sinking into an abyss, a star glowing at its foot. 256x256 JPEG.

python3 switch/make_icon.py switch/icon.jpg (needs Pillow and the DejaVu fonts; also writes icon_preview.png).
"""
import math
import random
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

S = 1024  # drawn at 4x, scaled down for smooth edges
out = sys.argv[1]
random.seed(7)

# Background: near-black at the top into a deep blue-green abyss, darkest at the edges.
bg = Image.new('RGB', (S, S))
px = bg.load()
for y in range(S):
    for x in range(S):
        t = y / S
        dx, dy = (x - S / 2) / (S / 2), (y - S * 0.62) / (S / 2)
        vignette = max(0.0, 1.0 - 0.55 * (dx * dx + dy * dy))
        glow = math.exp(-((x - S / 2) ** 2 + (y - S * 0.66) ** 2) / (2 * (S * 0.22) ** 2))
        r = (6 + 10 * t) * vignette + 30 * glow
        g = (8 + 26 * t) * vignette + 70 * glow
        b = (12 + 34 * t) * vignette + 80 * glow
        px[x, y] = (int(r), int(g), int(b))

# Faint motes drifting up out of the abyss.
motes = Image.new('L', (S, S), 0)
md = ImageDraw.Draw(motes)
for _ in range(90):
    x, y = random.gauss(S / 2, S * 0.22), random.uniform(S * 0.15, S * 0.85)
    r = random.uniform(2, 6)
    md.ellipse([x - r, y - r, x + r, y + r], fill=int(random.uniform(40, 140)))
motes = motes.filter(ImageFilter.GaussianBlur(3))
bg.paste(Image.new('RGB', (S, S), (150, 210, 200)), (0, 0), motes)

# The tower, upside down: stone courses that narrow as they go down, from the top edge into the dark.
tower = Image.new('RGBA', (S, S), (0, 0, 0, 0))
td = ImageDraw.Draw(tower)
top, bottom = -20, int(S * 0.60)
courses = 11
for i in range(courses):
    y0 = top + (bottom - top) * i / courses
    y1 = top + (bottom - top) * (i + 1) / courses - 6
    w0 = S * (0.46 - 0.30 * i / courses)
    w1 = S * (0.46 - 0.30 * (i + 1) / courses)
    shade = int(120 - 70 * i / courses)
    fill = (shade, shade + 6, shade + 10, 255)
    td.polygon([(S / 2 - w0, y0), (S / 2 + w0, y0), (S / 2 + w1, y1), (S / 2 - w1, y1)], fill=fill)
    # block joints, offset every other course
    blocks = 5 if i % 2 == 0 else 4
    for k in range(1, blocks):
        f = k / blocks
        xa = S / 2 - w0 + 2 * w0 * f
        xb = S / 2 - w1 + 2 * w1 * f
        td.line([(xa, y0), (xb, y1)], fill=(20, 24, 28, 255), width=5)
    # a lit edge on each course's top
    td.line([(S / 2 - w0, y0), (S / 2 + w0, y0)], fill=(shade + 50, shade + 58, shade + 60, 255), width=4)
# narrow windows down the middle, glowing faintly
for i in range(2, courses - 1, 2):
    yc = top + (bottom - top) * (i + 0.5) / courses
    td.rectangle([S / 2 - 9, yc - 22, S / 2 + 9, yc + 14], fill=(170, 230, 210, 255))
shadow = tower.split()[3].filter(ImageFilter.GaussianBlur(18))
bg.paste((0, 0, 0), (12, 18), shadow)
bg.paste(tower, (0, 0), tower)

# The star at the tower's foot: a four-pointed star with a soft halo.
cx, cy = S / 2, S * 0.69
halo = Image.new('L', (S, S), 0)
ImageDraw.Draw(halo).ellipse([cx - 150, cy - 150, cx + 150, cy + 150], fill=170)
halo = halo.filter(ImageFilter.GaussianBlur(60))
bg.paste((120, 255, 225), (0, 0), halo)
star = Image.new('L', (S, S), 0)
sd = ImageDraw.Draw(star)
long_, short = 150, 26
pts = []
for k in range(8):
    a = math.pi / 2 * (k // 2) + (math.pi / 4 if k % 2 else 0) - math.pi / 2
    r = long_ if k % 2 == 0 else short
    pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
sd.polygon(pts, fill=255)
bg.paste((235, 255, 250), (0, 0), star.filter(ImageFilter.GaussianBlur(2)))

# Lettering: STAR, spaced, in pale bone, with a dark drop.
try:
    font = ImageFont.truetype('DejaVuSerif-Bold.ttf', 170)
except OSError:
    font = ImageFont.load_default(size=170)
text = 'STAR'
d = ImageDraw.Draw(bg)
spacing = 34
widths = [d.textlength(c, font=font) for c in text]
total = sum(widths) + spacing * (len(text) - 1)
x = (S - total) / 2
y = S * 0.80
for c, w in zip(text, widths):
    d.text((x + 6, y + 8), c, font=font, fill=(0, 0, 0))
    d.text((x, y), c, font=font, fill=(226, 218, 196))
    x += w + spacing

bg.resize((256, 256), Image.LANCZOS).save(out, 'JPEG', quality=92)
bg.resize((512, 512), Image.LANCZOS).save(out.replace('.jpg', '_preview.png'))
print('wrote', out)
