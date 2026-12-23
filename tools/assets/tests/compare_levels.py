#!/usr/bin/env python3
"""compare_levels.py A.VBM B.VBM - how close are two compilations of one level?

Compares the key/value and actor sections byte by byte, the texture names, and
then takes one point inside every lit face of A, finds the face of B that covers
it, and compares texture and light there. Standard library only.

Provenance: original.
"""
import random
import struct
import sys


def load(path):
    b = open(path, "rb").read()
    h = struct.unpack("<4shh25i", b[:108])
    (_, _, _, _, nt, to, nk, ko, nv, vo, _, po, nf, _, fo, _, so, nb, _, _, ao, npo, poo, *_) = h
    names = [b[to + 32 * i:to + 32 * i + 32].split(b"\0")[0].decode("latin1").upper() for i in range(nt)]
    faces, p = [], fo
    for _ in range(nf):
        pn, flags, ts, n = struct.unpack_from("<hihh", b, p)
        vi = struct.unpack_from("<%dh" % n, b, p + 10)
        q = p + 10 + 5 * n
        nd = -struct.unpack_from("<h", b, q)[0]
        q += 2 + 3 * n * nd
        tex, su, sv, _, _, ox, oy, oz, off = struct.unpack_from("<hhh5fi", b, q)
        p = q + 30
        s = -1 if flags & 0x20 else 1
        pl = struct.unpack_from("<4f", b, po + 16 * pn)
        faces.append(dict(n=[s * c for c in pl[:3]], d=s * pl[3], tex=names[tex], su=su, sv=sv, o=(ox, oy, oz),
                          v=[struct.unpack_from("<3f", b, vo + 12 * i) for i in vi],
                          m=struct.unpack_from("<6f", b, so + 24 * ts), light=b[off:off + su * sv]))
    return dict(faces=faces, kv=b[ko:vo], actors=b[ao:poo], names=set(names), nodes=nb, polys=npo)


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def inside(f, p):
    v = f["v"]
    for i, a in enumerate(v):
        c = v[(i + 1) % len(v)]
        e = [c[k] - a[k] for k in range(3)]
        g = [p[k] - a[k] for k in range(3)]
        x = (e[1] * g[2] - e[2] * g[1], e[2] * g[0] - e[0] * g[2], e[0] * g[1] - e[1] * g[0])
        if dot(x, f["n"]) > 0.5 * max(1.0, dot(e, e) ** 0.5):
            return False
    return True


def light(f, p):
    r = [p[k] - f["o"][k] for k in range(3)]
    x = min(max(dot(r, f["m"][:3]) / 16, 0), f["su"] - 1.001)
    y = min(max(dot(r, f["m"][3:]) / 16, 0), f["sv"] - 1.001)
    i, j = int(x), int(y)
    a, b, w, t = x - i, y - j, f["su"], f["light"]
    return ((t[j * w + i] * (1 - a) + t[j * w + i + 1] * a) * (1 - b)
            + (t[(j + 1) * w + i] * (1 - a) + t[(j + 1) * w + i + 1] * a) * b)


def main():
    a, b = load(sys.argv[1]), load(sys.argv[2])
    for k, d in (("A", a), ("B", b)):
        print("%s: %d faces, %d lit, %d light samples, %d nodes, %d polyentities" % (
            k, len(d["faces"]), sum(f["su"] > 0 for f in d["faces"]),
            sum(f["su"] * f["sv"] for f in d["faces"]), d["nodes"], d["polys"]))
    print("key/value section identical: %s" % (a["kv"] == b["kv"]))
    print("actor section identical:     %s" % (a["actors"] == b["actors"]))
    print("same texture names:          %s" % (a["names"] == b["names"]))
    index = {}
    for f in b["faces"]:
        if f["su"]:
            index.setdefault(tuple(round(c, 1) + 0.0 for c in f["n"]), []).append(f)
    rnd, diff, missing, same_tex = random.Random(1), [], 0, 0
    for f in a["faces"]:
        if not f["su"]:
            continue
        w = [rnd.expovariate(1) for _ in f["v"]]
        p = [sum(c * v[k] for c, v in zip(w, f["v"])) / sum(w) for k in range(3)]
        hit = [g for g in index.get(tuple(round(c, 1) + 0.0 for c in f["n"]), [])
               if dot(g["n"], f["n"]) > 0.99 and abs(dot(g["n"], p) - g["d"]) < 1.2 and inside(g, p)]
        if not hit:
            missing += 1
            continue
        same_tex += any(g["tex"] == f["tex"] for g in hit)
        diff.append(abs(light(f, p) - light(hit[0], p)))
    diff.sort()
    n = len(diff)
    print("points: %d on both, %d of them with the same texture, %d only in A" % (n, same_tex, missing))
    print("light (0-255): median difference %.1f, mean %.1f, within 2 at %.1f %%, within 8 at %.1f %%" % (
        diff[n // 2], sum(diff) / n, 100.0 * sum(d <= 2 for d in diff) / n, 100.0 * sum(d <= 8 for d in diff) / n))


if __name__ == "__main__":
    main()
