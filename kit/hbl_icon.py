#!/usr/bin/env python3
"""Make a Homebrew Launcher entry image (256x96 PNG) from square art and a name.

    kit/hbl_icon.py ART.png "Name" OUT.png [--sub "small line"] [--crop X,Y,W,H]

The art fills a rounded square on the left; the name (and the optional small
line) sit on the right, over a dark background tinted with the art's colours.
Pass the result to wiiukit_setup(... HBL_ICON OUT.png), which copies it into
the app's folder as icon.png. Needs Pillow; the font is DejaVu Sans
(installer/font/, or the system's)."""
import argparse
import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 256, 96
KIT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = [
    os.path.join(KIT, 'installer', 'font', 'DejaVuSans-Bold.ttf'),
    '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf',
    os.path.join(KIT, 'installer', 'font', 'DejaVuSans.ttf'),
]


def font(size):
    for f in FONTS:
        if os.path.exists(f):
            return ImageFont.truetype(f, size)
    return ImageFont.load_default()


def average(img):
    small = img.convert('RGBA').resize((16, 16))
    px = [small.getpixel((x, y)) for y in range(16) for x in range(16)]
    px = [p for p in px if p[3] > 128]
    if not px:
        return (90, 90, 120)
    return tuple(sum(p[i] for p in px) // len(px) for i in range(3))


def fit(draw, text, max_w, start, smallest):
    size = start
    while size > smallest:
        f = font(size)
        if draw.textlength(text, font=f) <= max_w:
            return f
        size -= 1
    return font(smallest)


def wrap(draw, text, max_w, size):
    """One line if it fits at `size`, else two lines split at a space."""
    f = font(size)
    if draw.textlength(text, font=f) <= max_w or ' ' not in text:
        return [text]
    words = text.split()
    best = None
    for i in range(1, len(words)):
        a, b = ' '.join(words[:i]), ' '.join(words[i:])
        w = max(draw.textlength(a, font=f), draw.textlength(b, font=f))
        if best is None or w < best[0]:
            best = (w, [a, b])
    return best[1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('art')
    ap.add_argument('name')
    ap.add_argument('out')
    ap.add_argument('--sub', default='')
    ap.add_argument('--crop', help='X,Y,W,H of the art to use')
    a = ap.parse_args()

    art = Image.open(a.art).convert('RGBA')
    if a.crop:
        x, y, w, h = (int(v) for v in a.crop.split(','))
        art = art.crop((x, y, x + w, y + h))
    side = min(art.size)   # centre square
    art = art.crop(((art.width - side) // 2, (art.height - side) // 2,
                    (art.width - side) // 2 + side, (art.height - side) // 2 + side))

    r, g, b = average(art)
    img = Image.new('RGBA', (W, H))
    top = (max(18, r // 4), max(20, g // 4), max(32, b // 4 + 10))
    bottom = (top[0] // 2 + 6, top[1] // 2 + 6, top[2] // 2 + 10)
    d = ImageDraw.Draw(img)
    for y in range(H):
        t = y / (H - 1)
        d.line([(0, y), (W, y)], fill=tuple(int(top[i] * (1 - t) + bottom[i] * t) for i in range(3)) + (255,))

    # the art: a rounded square, with a soft shadow
    s = 84
    pic = art.resize((s, s), Image.LANCZOS)
    mask = Image.new('L', (s, s), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, s - 1, s - 1), radius=14, fill=255)
    alpha = Image.composite(pic.getchannel('A'), Image.new('L', (s, s), 0), mask)
    shadow = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    shadow.paste((0, 0, 0, 150), (8, 9), alpha)
    img = Image.alpha_composite(img, shadow.filter(ImageFilter.GaussianBlur(3)))
    img.paste(pic, (6, 6), alpha)

    # the name, and the small line
    d = ImageDraw.Draw(img)
    x0, max_w = 100, W - 100 - 6
    lines = wrap(d, a.name, max_w, 22)
    f = fit(d, max(lines, key=lambda l: d.textlength(l, font=font(22))), max_w, 26 if len(lines) == 1 else 22, 12)
    lh = f.size + 3
    sub_f = fit(d, a.sub, max_w, 12, 9) if a.sub else font(12)
    block = lh * len(lines) + (sub_f.size + 6 if a.sub else 0)
    y = (H - block) // 2 - 2
    for line in lines:
        d.text((x0 + 1, y + 2), line, font=f, fill=(0, 0, 0, 160))
        d.text((x0, y), line, font=f, fill=(255, 255, 255, 255))
        y += lh
    if a.sub:
        d.text((x0, y + 4), a.sub, font=sub_f, fill=(190, 200, 220, 255))

    img.convert('RGB').save(a.out)
    print(a.out)


if __name__ == '__main__':
    sys.exit(main())
