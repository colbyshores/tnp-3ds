"""pack.py - finished pictures into a texture pack for the game (gpu_pack.c has the format).

  pack.py OUT.pak [--top 1024] [--original] [--rest] [--quality medium|high] [--tone] [--from DIR] [name... | @file]

Without names: every picture in WORK/done, or in DIR, where they are .webp (assets/hd in the repository). --original: the game's own textures instead, at their own size. --rest: those as well
where there is no picture yet. --tone: the tone the
game starts with (Light "Bright", gamma 80) goes into the pictures, for the 3DS, whose chip cannot do it for each texel.
Needs tex3ds (devkitPro). Encoded pictures are kept in WORK/etc by their content.

Provenance: original; encoding and its checks after the owner's ports of Turok and Turok 2 (build_hd_pack.py).
"""
import glob
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import threading
import zlib
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art           # noqa: E402
import pica_etc1     # noqa: E402
import recipes       # noqa: E402

TEX3DS = '/opt/devkitpro/tools/bin/tex3ds'


def tone_table():
    """The game's GAMMA at its starting values, as gpu_light.c makes it (GpuLight_Gamma .8, .5, .5)."""
    x = ((np.arange(256) + .5) / 255.5) ** .8 * 255 + .5
    t = np.rint(np.clip(x, 0, 255)).astype(np.uint8)
    if t.size != 256 or (np.diff(t.astype(int)) < 0).any():
        sys.exit('pack.py: this is no tone')
    return t


def chain(w, h, alpha):
    """(w, h) of the levels: down to 8 texels; an ETC1 texture that is not square ends where its short side is 16, because the chip
    misreads the next one."""
    out = []
    while min(w, h) >= 8:
        out.append((w, h))
        if not alpha and w != h and min(w, h) == 16:
            break
        w, h = w // 2, h // 2
    return out


def encode(im, alpha, quality):
    """uint8 RGBA, first row first -> the levels one behind another"""
    h, w = im.shape[:2]
    f = 'etc1a4' if alpha else 'etc1'
    d = os.path.join(art.WORK, 'etc')
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, hashlib.sha256(f'{f} {quality} {w}x{h} 1 '.encode() + im.tobytes()).hexdigest() + '.raw')
    if not os.path.exists(path):
        with tempfile.TemporaryDirectory() as t:
            Image.fromarray(im[::-1].copy(), 'RGBA').save(t + '/i.png', compress_level=1)       # the chip has the last row first
            subprocess.run([TEX3DS, '-f', f, '-q', quality, '-m', 'gaussian', '-z', 'none', '-r', '-o', t + '/o.raw', t + '/i.png'],
                           check=True, capture_output=True)
            raw = open(t + '/o.raw', 'rb').read()[4:]
        part = path + '.%d.part' % threading.get_ident()        # two textures may be the same picture
        with open(part, 'wb') as o:
            o.write(raw)
        os.replace(part, path)
    raw, n = open(path, 'rb').read(), sum(pica_etc1.level_bytes(a, b, alpha) for a, b in chain(w, h, alpha))
    if len(raw) < n:
        raise ValueError('tex3ds gave too little')
    return raw[:n]


def main():
    os.sched_setaffinity(0, sorted(os.sched_getaffinity(0))[-int(os.environ.get('CORES', 3)):])       # tex3ds takes all processors it finds
    a = sys.argv[1:]
    out, top, quality, original, rest, tone, names, stock = a.pop(0), 1024, 'medium', False, False, False, [], None
    while a:
        x = a.pop(0)
        if x == '--top': top = int(a.pop(0))
        elif x == '--quality': quality = a.pop(0)
        elif x == '--original': original = True
        elif x == '--tone': tone = True
        elif x == '--rest': rest = True
        elif x == '--from': stock = a.pop(0)
        else: names += open(x[1:]).read().split() if x[0] == '@' else [x]
    T = art.load()
    names = names or ([t.name for t in T.values() if t.maps] if original else
                      sorted(os.path.splitext(os.path.basename(f))[0] for f in glob.glob(stock + '/*.webp' if stock else os.path.join(art.WORK, 'done/*.png'))))
    made = set() if original else set(names)
    if rest:
        names += [t.name for t in T.values() if t.maps and t.name not in made]
    table = tone_table() if tone else np.arange(256, dtype=np.uint8)

    def one(n):
        t = T[n]
        im = recipes.image(t) if n not in made else np.asarray(Image.open(f'{stock}/{n}.webp' if stock else os.path.join(art.WORK, 'done', n + '.png')).convert('RGBA'))
        if min(im.shape[:2]) < 8 or any(n & (n - 1) for n in im.shape[:2]):
            return None
        while max(im.shape[:2]) > top and min(im.shape[:2]) > 8:
            im = np.asarray(Image.fromarray(im).resize((im.shape[1] // 2, im.shape[0] // 2), Image.BOX))
        im = np.dstack([table[im[..., :3]], im[..., 3]])
        alpha = bool(im[..., 3].min() < 255)
        return n, im.shape[1], im.shape[0], alpha, encode(np.ascontiguousarray(im), alpha, quality)

    with ThreadPoolExecutor(3) as p:
        done = [x for x in p.map(one, names) if x]
    done.sort(key=lambda x: art.name_key(x[0]))
    at, index, data, seen = 272 + 40 * len(done), [], [], {}
    for n, w, h, alpha, raw in done:
        t, c = T[n], zlib.crc32(raw)
        if raw not in seen:
            seen[raw] = at
            data.append(raw + bytes(-len(raw) % 16))
            at += len(data[-1])
        index.append(struct.pack('<QQHHHHBBHIII', art.name_key(n), t.key, w, h, t.w, t.h, alpha, len(chain(w, h, alpha)), 0, seen[raw], len(raw), c))
    with open(out + '.part', 'wb') as o:
        o.write(b'TNPTEX01' + struct.pack('<II', len(done), at) + table.tobytes() + b''.join(index) + b''.join(data))
    os.replace(out + '.part', out)
    print(out, len(done), 'textures,', round(at / 1e6, 1), 'MB')


if __name__ == '__main__':
    main()
