"""try_soft.py - the same upscale after a slight blur, for textures that the network misreads. Runs below gpu_job.py like up.py.

  try_soft.py BLUR name...    writes WORK/raw_softBLUR/NAME.npy

Provenance: original.
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import art           # noqa: E402
import recipes       # noqa: E402
import remaster      # noqa: E402
import sr            # noqa: E402

T, net = art.load(), sr.SR(os.path.join(os.path.dirname(art.WORK), 'models'))
for b in sys.argv[1].split(','):
    d = os.path.join(art.WORK, 'raw_soft' + b)
    os.makedirs(d, exist_ok=True)
    for n in sys.argv[2:]:
        if not os.path.exists(f'{d}/{n}.npy'):
            sr.wait_for_quiet()
            np.save(f'{d}/{n}.npy', remaster.upscale(recipes.image(T[n]), T[n].modes, net, 8, 1024, float(b)).astype(np.float16))
            print(b, n, sr.hot_spot(), 'degrees', flush=True)
