"""art.py - the game's wall and floor textures as the HD tools need them.

  WORK (environment TNP_HD, default research/artifacts/hd-textures/work, which git ignores) holds
    art/TEXTURES/*.TEX   vpktool extract TNP.VPK WORK/art -e TEX
    usage.tsv            census TNP.VPK MAPS.VPK (census.c); without it hd_usage.tsv, which is that for the released game
  and everything made from them.

Provenance: original.
"""
import collections
import glob
import os
import struct

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
WORK = os.environ.get('TNP_HD') or os.path.join(ROOT, 'research/artifacts/hd-textures/work')

Tex = collections.namedtuple('Tex', 'name w h index rgba modes maps faces area across down flags liquid key holes')


def fnv(data, h=0xcbf29ce484222325):
    for b in data:
        h = (h ^ b) * 0x100000001b3 & 0xffffffffffffffff
    return h


def name_key(name):
    """What the engine looks a texture up by (gpu_pack.c): FNV-1a of its name in lower case."""
    return fnv(name.lower().encode('latin1'))


def from_game(name):
    """One of the game's files: from WORK/art, where packs.sh puts it, or the unpacked game."""
    at = [os.path.join(WORK, 'art', name), os.path.join(ROOT, 'unpacked/TNP', name)]
    return at[0] if os.path.exists(at[0]) else at[1]


def palette():
    b = open(from_game('VAMPIRE.PAL'), 'rb').read()
    return np.frombuffer(b[:768], np.uint8).reshape(256, 3)


def clamps():
    """CLAMP.TXT: name -> set of axes that do not repeat."""
    out = {}
    for l in open(from_game('CLAMP.TXT'), encoding='latin1'):
        l = l.split(';')[0].split()
        if len(l) >= 2:
            out[l[0].lower()] = l[1].upper()
    return out


def usage():
    """name -> (maps, faces, area, across, down, flags, liquid, faces with holes)"""
    out = {}
    own = os.path.join(WORK, 'usage.tsv')
    for l in open(own if os.path.exists(own) else os.path.join(HERE, 'hd_usage.tsv')):
        if l[0] == '#':
            continue
        m, n, faces, area, across, down, flags, liquid, holes = l.rstrip('\n').split('\t')
        u = out.setdefault(n.lower(), [set(), 0, 0., 0., 0., 0, 0, 0])
        u[0].add(m[:-4]); u[1] += int(faces); u[2] += float(area)
        u[3], u[4] = max(u[3], float(across)), max(u[4], float(down)); u[5] |= int(flags, 16); u[6] |= int(liquid); u[7] += int(holes)
    return out


def load():
    """name -> Tex, all of them. modes: (down, across), 'wrap' where some face shows more than one repeat or the edges meet, else 'edge'."""
    pal, cl, us, out = palette(), clamps(), usage(), {}
    for f in sorted(glob.glob(os.path.join(WORK, 'art/TEXTURES/*'))):
        name = os.path.basename(f)[:-4].lower()
        b = open(f, 'rb').read()
        w, h = struct.unpack('<hh', b[:4])
        at = struct.unpack('<i', b[4:8])[0]
        ix = np.frombuffer(b, np.uint8, w * h, at).reshape(h, w)
        rgba = np.dstack([pal[ix], np.where(ix == 0, 0, 255).astype(np.uint8)])
        rgba[ix == 0, :3] = 0
        u = us.get(name, [set(), 0, 0., 0., 0., 0, 0, 0])
        c = cl.get(name, '')
        x = rgba.astype(np.float32)
        modes = []
        for ax, most, letter in ((0, u[4], 'V'), (1, u[3], 'U')):
            q = np.moveaxis(x[..., :3], ax, 0)
            joint, near = np.abs(q[0] - q[-1]).mean(), (np.abs(q[1] - q[0]).mean() + np.abs(q[-1] - q[-2]).mean()) / 2
            modes.append('edge' if letter in c else 'wrap' if most > 1.02 or joint < 1.6 * near + 4 else 'edge')
        out[name] = Tex(name, w, h, ix, rgba, tuple(modes), sorted(u[0]), u[1], u[2], u[3], u[4], u[5], u[6],
                        fnv(ix.tobytes()) ^ w << 32 ^ h, u[7])
    return out
