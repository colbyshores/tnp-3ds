"""up.py - the plain upscale of chosen textures; the only part of these tools that uses the graphics card.

  python3 /mnt/nas/Development/turok2-3DS/tools/gpu_job.py tools/hd/up.py [--minutes 18] name...     (or @file with names)

Writes WORK/raw/NAME.npy (float16 RGBA, 8 times the original's size, at most 1024). What is there already is left alone, so a run
that was stopped goes on where it was. No new texture is begun after --minutes.

Provenance: original; the network and the runner's rules are in sr.py.
"""
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art           # noqa: E402
import recipes       # noqa: E402
import remaster      # noqa: E402
import sr            # noqa: E402

TOP, SCALE = 1024, 8


def main():
    a, minutes = sys.argv[1:], 18.
    if a[:1] == ['--minutes']:
        minutes, a = min(float(a[1]), 18.), a[2:]
    names = [n for x in a for n in (open(x[1:]).read().split() if x[0] == '@' else [x])]
    os.makedirs(os.path.join(art.WORK, 'raw'), exist_ok=True)
    out = lambda n: os.path.join(art.WORK, 'raw', n + '.npy')
    todo = [n for n in names if not os.path.exists(out(n))]
    print(len(names), 'wanted,', len(todo), 'to do', flush=True)
    if not todo:
        return
    T, t0 = art.load(), time.time()
    net = sr.SR(os.path.join(os.path.dirname(art.WORK), 'models'))
    for i, n in enumerate(todo):
        if time.time() - t0 > minutes * 60:
            print('time is up;', len(todo) - i, 'left', flush=True)
            break
        sr.wait_for_quiet()
        t, s = T[n], time.time()
        y = remaster.upscale(recipes.image(t), t.modes, net, SCALE, TOP, recipes.soft(t))
        np.save(out(n) + '.part.npy', y.astype(np.float16))
        os.replace(out(n) + '.part.npy', out(n))
        print(f'{i + 1}/{len(todo)} {n} {t.w}x{t.h} -> {y.shape[1]}x{y.shape[0]} {time.time() - s:.1f} s, {sr.hot_spot()} degrees', flush=True)


if __name__ == '__main__':
    main()
