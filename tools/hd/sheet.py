"""sheet.py - contact sheets of the originals, to be sorted by eye.  sheet.py OUT.png first last  (by the area they cover)

Provenance: original.
"""
import sys

import numpy as np
from PIL import Image, ImageDraw

import art


def cell(t, size=150):
    im = Image.fromarray(t.rgba[..., :3], 'RGB')
    k = min(size / t.w, size / t.h)
    im = im.resize((max(1, round(t.w * k)), max(1, round(t.h * k))), Image.LANCZOS if k < 1 else Image.NEAREST)
    c = Image.new('RGB', (size + 6, size + 28), (40, 40, 40))
    c.paste(im, (3, 3))
    d = ImageDraw.Draw(c)
    hole = 'o' if (t.index == 0).mean() > .01 and t.flags & 0x80000 else ''
    d.text((3, size + 4), f'{t.name} {t.w}x{t.h}{hole}', fill=(255, 255, 0))
    d.text((3, size + 15), f'{len(t.maps)} maps {t.area / 1e6:.1f} {t.modes[1][0]}{t.modes[0][0]}{" LIQ" if t.liquid else ""}', fill=(180, 180, 180))
    return c


def main():
    out, a, b = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    ts = sorted((t for t in art.load().values() if t.maps), key=lambda t: -t.area)[a:b]
    cs = [cell(t) for t in ts]
    cols = 10
    w, h = cs[0].size
    s = Image.new('RGB', (cols * w, -(-len(cs) // cols) * h))
    for i, c in enumerate(cs):
        s.paste(c, (i % cols * w, i // cols * h))
    s.save(out)


if __name__ == '__main__':
    main()
