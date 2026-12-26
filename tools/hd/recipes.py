"""recipes.py - what is done with which texture: hd_materials.tsv (sorted by eye) and hd_rules.tsv (exceptions, with the reason).

Provenance: original.
"""
import os

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))


def _tsv(name):
    p = os.path.join(HERE, name)
    rows = [l.rstrip('\n').split('\t') for l in open(p) if l.strip() and l[0] != '#'] if os.path.exists(p) else []
    return {r[0]: r[1:] for r in rows}


MATERIALS, RULES = _tsv('hd_materials.tsv'), _tsv('hd_rules.tsv')


def holes(t):
    """Does the game see through its index 0 anywhere (census.c)? On all other faces that is simply black."""
    return t.holes > 0 and bool((t.index == 0).any())


def image(t):
    im = t.rgba.copy()
    if not holes(t):
        im[..., 3] = 255
    return im


def material(t):
    return MATERIALS.get(t.name, [''])[0]


def route(t):
    """skip | smooth | relief (smooth with the grain of its material) | plain"""
    if t.name in RULES:
        return RULES[t.name][0]
    return {'liquid': 'skip', 'none': 'skip', 'light': 'smooth', 'glass': 'smooth', 'splash': 'smooth', 'plain': 'smooth'}.get(material(t), 'plain')


def lettering(t):
    """x0, y0, x1, y1 in texels of small writing on something else, which the network would misspell: resized there. None = there is none."""
    r = RULES.get(t.name, [])
    return [int(v) for v in r[3].split(',')] if len(r) > 3 and r[3] else None


def soft(t):
    """Blur, in texels, before the network, for dithered colours it would take for a weave."""
    r = RULES.get(t.name, [])
    return float(r[1]) if len(r) > 1 and r[1] else 0.
