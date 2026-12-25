"""recipes.py - what is done with which texture: hd_materials.tsv (sorted by eye) and hd_rules.tsv (exceptions, with the reason).

Provenance: original.
"""
import os

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
COLORZERO = 0x00080000                    # WORLD_FF_COLORZERO: index 0 is a hole
SEE_THROUGH = COLORZERO | 0x2 | 0x4


def _tsv(name):
    p = os.path.join(HERE, name)
    rows = [l.rstrip('\n').split('\t') for l in open(p) if l.strip() and l[0] != '#'] if os.path.exists(p) else []
    return {r[0]: r[1:] for r in rows}


MATERIALS, RULES = _tsv('hd_materials.tsv'), _tsv('hd_rules.tsv')


def holes(t):
    """Does the game see through it? Elsewhere index 0 is simply black."""
    return bool(t.flags & SEE_THROUGH) and bool((t.index == 0).any())


def image(t):
    im = t.rgba.copy()
    if not holes(t):
        im[..., 3] = 255
    return im


def material(t):
    return MATERIALS.get(t.name, [''])[0]


def route(t):
    """skip | smooth | plain"""
    if t.name in RULES:
        return RULES[t.name][0]
    return {'liquid': 'smooth', 'light': 'smooth', 'screen': 'smooth', 'none': 'skip'}.get(material(t), 'plain')


def soft(t):
    """Blur, in texels, before the network, for dithered colours it would take for a weave."""
    r = RULES.get(t.name, [])
    return float(r[1]) if len(r) > 1 and r[1] else 0.
