"""preview.py - the banner as the HOME Menu's camera sees it: preview.png (with the oval the menu cuts it to, as far as it is known), preview.gif,
and preview_3d.png, for red and cyan glasses. The menu itself runs in no emulator here.

Provenance: original.
"""
import math

import numpy as np
from PIL import Image, ImageDraw

import build as b

W, H, FINE = 400, 240, 2


def draw(nodes, pics, t, eye=0.0):
    out = Image.new('RGB', (W * FINE, H * FINE), (200, 205, 215))
    for name, n in sorted(nodes.items(), key=lambda k: k[1]['layer']):
        at, _, uv, _ = n['mesh']
        dx, dy = b.place(n, t)
        wide, tall = b.half_view(n['z'])
        im = Image.fromarray(pics[n['picture']])
        # an eye a little to the side sees what is before the screen go the other way
        shift = eye * n['z'] / (b.CAMERA_Z - n['z'])
        for q in range(0, len(at), 4):
            p = [(((x + dx) / wide + 1) / 2 * W * FINE - shift * W * FINE, (1 - (y + dy - b.CAMERA_Y) / tall) / 2 * H * FINE) for x, y, _ in at[q:q + 4]]
            s = [(u * im.width, v * im.height) for u, v in uv[q:q + 4]]
            m = []
            for (X, Y), (u, v) in zip(p, s):
                m += [[X, Y, 1, 0, 0, 0], [0, 0, 0, X, Y, 1]]
            c = np.linalg.lstsq(np.array(m), np.array(s).reshape(-1), rcond=None)[0]
            piece = im.transform(out.size, Image.Transform.AFFINE, tuple(c), Image.Resampling.BILINEAR)
            mask = Image.new('L', out.size)
            ImageDraw.Draw(mask).polygon(p, fill=255)
            alpha = np.minimum(np.asarray(piece)[..., 3], np.asarray(mask))
            out.paste(piece.convert('RGB'), (0, 0), Image.fromarray(alpha))
    return out.resize((W, H), Image.Resampling.BOX)


def write(nodes, pics, out, moving=True):
    still = draw(nodes, pics, 8.0)
    big = still.resize((W * 2, H * 2), Image.Resampling.LANCZOS)
    big.save(out / 'preview_plain.png')
    ImageDraw.Draw(big).ellipse((0, 0, W * 2 - 1, H * 2 - 1), outline=(0, 255, 0))
    big.save(out / 'preview.png')
    left, right = (np.asarray(draw(nodes, pics, 8.0, e)) for e in (-.035, .035))
    Image.fromarray(np.dstack([left[..., 0], right[..., 1:]])).resize((W * 2, H * 2), Image.Resampling.LANCZOS).save(out / 'preview_3d.png')
    if not moving:
        return
    times = [i / 15 for i in range(int(3 * 15))] + [3 + i / 10 for i in range(int(13 * 10))]
    frames = [draw(nodes, pics, t).quantize(128, dither=Image.Dither.NONE) for t in times]
    frames[0].save(out / 'preview.gif', save_all=True, append_images=frames[1:], duration=[67] * 45 + [100] * (len(frames) - 45), loop=0)
