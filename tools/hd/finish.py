"""finish.py - from the upscale to the finished picture, on the processor.

  finish.py [--jobs N] name...      WORK/done/NAME.png (RGBA), notes to WORK/done/NAME.txt
  finish.py --compare OUT.png name...    original, a filtered resize, the result, and 2 x 2 of it, cut out at the same scale

Provenance: original; the steps are remaster.py's.
"""
import os
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art           # noqa: E402
import recipes       # noqa: E402
import remaster      # noqa: E402

TOP, SCALE = 1024, 8
# the relief of its material that the upscale lacks: (kind in remaster.surface, how much, how much deeper its own light and dark).
# "Extra detail on every texture" was rejected for Turok 2; ground and rock gained from it.
SURFACE = {'rock': ('rock', .10, .35), 'ground': ('rock', .10, .30), 'stone': ('stone', .07, .30), 'brick': ('stone', .07, .30),
           'concrete': ('stone', .06, .2), 'wood': ('wood', .08, .25), 'metal': ('metal', .06, .25), 'machinery': ('metal', .05, .25),
           'carved': ('stone', .04, .25)}


def seed(name):
    return art.name_key(name) & 0x7fffffff


def finish(t):
    """-> uint8 RGBA, notes"""
    im, m, notes = recipes.image(t), t.modes, []
    raw = os.path.join(art.WORK, 'raw', t.name + '.npy')
    if recipes.route(t) == 'plain' and os.path.exists(raw):
        y = np.load(raw).astype(np.float32)
        s = SURFACE.get(recipes.material(t), ('', 0., 0.))
        y = remaster.finish_plain(y, im, m, seed(t.name), *s)
        way = 'plain'
    else:
        y, way = remaster.smooth(im, m, SCALE, TOP), 'smooth'
    x = im.astype(np.float32) / 255
    e = remaster.seam_excess(y, x, m)
    if e and max(e) > 1.6:
        y = remaster.heal_seam(y, m)
        notes.append('seam %.2f healed to %.2f' % (max(e), max(remaster.seam_excess(y, x, m))))
    back = remaster.shrink(y, t.w, t.h)
    see = x[..., 3:] > .5
    err = np.sqrt((((back - x)[..., :3] * see) ** 2).sum() / max(see.sum() * 3, 1)) * 255
    if err > 12:
        notes.append('colour error %.1f' % err)
    if recipes.holes(t):
        a, b = back[..., 3] > .5, x[..., 3] > .5
        iou = (a & b).sum() / max((a | b).sum(), 1)
        if iou < .8:
            notes.append('outline %.2f' % iou)
            y = remaster.smooth(im, m, SCALE, TOP)
        if t.holes < t.faces:             # solid faces wear it, too, and show the holes black
            y[..., :3] *= np.clip(y[..., 3:] * 2, 0, 1)
    else:
        y[..., 3] = 1
    return (np.clip(y, 0, 1) * 255 + .5).astype(np.uint8), way, notes


def one(name):
    t = one.T[name] if hasattr(one, 'T') else one.__dict__.setdefault('T', art.load())[name]
    y, way, notes = finish(t)
    d = os.path.join(art.WORK, 'done')
    os.makedirs(d, exist_ok=True)
    Image.fromarray(y, 'RGBA').save(os.path.join(d, name + '.png'), compress_level=3)
    line = '%s\t%s\t%s\t%s' % (name, recipes.material(t), way, '; '.join(notes))
    open(os.path.join(d, name + '.txt'), 'w').write(line + '\n')
    return line


def compare(out, names, size=300):
    T, rows = art.load(), []
    over = lambda q: np.where(q[..., 3:] > 127, q[..., :3], np.uint8([60, 30, 60]))
    for n in names:
        t = T[n]
        im, y = recipes.image(t), np.asarray(Image.open(os.path.join(art.WORK, 'done', n + '.png')))
        k = y.shape[1] // t.w
        w = min(size // k, t.w, t.h) if size // k < min(t.w, t.h) else min(t.w, t.h)      # texels shown
        a = Image.fromarray(over(im[:w, :w])).resize((size, size), Image.NEAREST)
        b = Image.fromarray(over(im[:w, :w])).resize((size, size), Image.BICUBIC)
        c = Image.fromarray(over(y[:w * k, :w * k])).resize((size, size), Image.LANCZOS)
        two = Image.fromarray(np.tile(over(y), (2, 2, 1)))
        two.thumbnail((size, size), Image.LANCZOS)
        r = Image.new('RGB', (4 * size + 12, size + 16), (30, 30, 30))
        for i, p in enumerate((a, b, c, two)):
            r.paste(p, (i * (size + 4), 0))
        ImageDraw.Draw(r).text((4, size + 2), f'{n} {t.w}x{t.h} {recipes.material(t)} -> {y.shape[1]}x{y.shape[0]}: original, filtered, new, new 2 x 2', fill=(255, 255, 0))
        rows.append(r)
    s = Image.new('RGB', (rows[0].width, sum(r.height for r in rows)))
    at = 0
    for r in rows:
        s.paste(r, (0, at))
        at += r.height
    s.save(out)


def main():
    a, jobs = sys.argv[1:], 3
    if a[:1] == ['--compare']:
        return compare(a[1], a[2:])
    if a[:1] == ['--jobs']:
        jobs, a = int(a[1]), a[2:]
    T = art.load()
    names = [n for x in a for n in (open(x[1:]).read().split() if x[0] == '@' else [x]) if recipes.route(T[n]) != 'skip']
    with ProcessPoolExecutor(jobs) as p:
        for line in p.map(one, names, chunksize=4):
            print(line, flush=True)


if __name__ == '__main__':
    main()
