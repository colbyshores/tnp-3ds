"""store.py - the finished pictures into the repository, and nothing that did not change.

  store.py [name...]      WORK/done/NAME.png -> assets/hd/NAME.webp

The network's half of the work needs a graphics card and hours, so its results are kept: with them and your own copy of the game
"make -C src/pal/n3ds package" (or pack.py --from assets/hd) makes the packs on any machine. WebP at quality 95 is about 42 dB from the
picture it was made of, far closer than the ETC1 the chips read; transparency is kept exactly. One file for each texture: a pack as a
whole would be larger than GitHub takes, and new as a whole after every change.

Provenance: original.
"""
import glob
import io
import os
import sys
from concurrent.futures import ProcessPoolExecutor

from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art           # noqa: E402

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../assets/hd')


def one(name):
    b, to = io.BytesIO(), os.path.join(OUT, name + '.webp')
    im = Image.open(os.path.join(art.WORK, 'done', name + '.png')).convert('RGBA')
    if im.getextrema()[3][0] == 255:
        im = im.convert('RGB')
    im.save(b, 'WEBP', quality=95, alpha_quality=100, method=6, exact=True)
    if not os.path.exists(to) or open(to, 'rb').read() != b.getvalue():
        with open(to + '.part', 'wb') as f:
            f.write(b.getvalue())
        os.replace(to + '.part', to)
        return 1, b.tell()
    return 0, b.tell()


def main():
    names = sys.argv[1:] or sorted(os.path.basename(f)[:-4] for f in glob.glob(os.path.join(art.WORK, 'done/*.png')))
    os.makedirs(OUT, exist_ok=True)
    with ProcessPoolExecutor(3) as p:
        r = list(p.map(one, names, chunksize=8))
    print(f'{len(names)} pictures, {sum(n for n, _ in r)} new, {sum(b for _, b in r) / 1e6:.0f} MB')


if __name__ == '__main__':
    main()
