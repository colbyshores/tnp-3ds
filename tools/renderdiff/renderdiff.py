#!/usr/bin/env python3
"""
renderdiff.py — structural differential between the port's `--dump-frame` render
and a captured frame of the ORIGINAL tnp.exe under Wine.

Why not a pixel diff
--------------------
The reference frame carries a HUD (health/ammo panel top-left, armour/weapons
top-right) and a first-person weapon sprite at bottom-centre. The port renders
world geometry only: no HUD, no view model, no lightmaps, no dimmers. A raw
pixel diff is therefore dominated by content the port does not implement at all
and says nothing about whether the *world* is in the right place. The headline
numbers here are structural, computed over the world area only:

  S_grad     Pearson correlation of Sobel gradient MAGNITUDE, pixel-aligned.
             Strict: only pays off when edges land on the same pixels.
  S_density  Pearson correlation of 8x8 block-mean gradient MAGNITUDE. Coarse:
             pays off when edges occupy the same regions even if they are a few
             pixels off, so it tolerates small camera/FOV error.
  S_orient   Mean over 16x16 blocks of the cosine between 8-bin edge-ORIENTATION
             histograms (folded to [0,pi), weighted by gradient magnitude).
             Blockwise on purpose: a GLOBAL orientation histogram is nearly flat
             for any two indoor scenes and correlates ~0.9 for anything, which
             makes it a fake discriminator (measured, see DISCRIMINATION below).
  S_lum      Pearson correlation of 16x16 block-mean luminance — coarse
             bright/dark layout agreement.

  composite  mean of the four.

Discriminator rule (vault: validate-the-discriminator-before-trusting-the-match)
-------------------------------------------------------------------------------
A similarity score with no measured discriminating power is noise with a decimal
point, so this script refuses to report a bare number. It always prints a
DISCRIMINATION block that measures the metric's usable range on THIS material:

  * POSITIVE control   — reference against itself (must be 1.0), and each port
                         render against itself (must be 1.0).
  * NULL controls      — the reference against a second reference frame that is
                         known to be a different screen (e.g. the main menu),
                         and the reference against port renders known to be the
                         wrong view (exterior AABB camera, wrong heading).
  * MARGIN             — candidate composite minus the best null.

If the candidate does not beat every null by a clear margin the script says the
metric cannot support a match claim, and that verdict is the result.

Masks
-----
HUD and view-model rectangles are given in REFERENCE (640x480) pixel coordinates
and scaled to the comparison size with the same nearest resample as the image,
so what is masked is exactly what is drawn on the overlay in the side-by-side.
They are explicit, not detected, so the mask is auditable.

The reference frame is never modified — only resampled for comparison.

Usage
-----
  renderdiff.py --ref REF.png [--ref-null OTHER_REF.png] --ref-size 640x480 \
      --size 320x200 --port name=path.ppm [--port ...] \
      --mask name=x,y,w,h [--mask ...] --compare OUT.png [--best NAME]

Python 3 + numpy + Pillow only.

Provenance: original.
"""

import argparse
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont


# --------------------------------------------------------------------------
# loading / resampling
# --------------------------------------------------------------------------

def load_rgb(path, size):
    im = Image.open(path).convert("RGB")
    if im.size != size:
        im = im.resize(size, Image.NEAREST)
    return np.asarray(im)


def load_luma(path, size):
    """Load, nearest-resample to (w,h), return float64 Rec.601 luma 0..255."""
    a = load_rgb(path, size).astype(np.float64)
    return a[:, :, 0] * 0.299 + a[:, :, 1] * 0.587 + a[:, :, 2] * 0.114


def parse_size(s):
    w, h = s.lower().split("x")
    return int(w), int(h)


def parse_rect(s):
    """`name=x,y,w,h` -> (name, (x,y,w,h)) in source-image pixels."""
    name, rest = s.split("=", 1)
    x, y, w, h = (int(v) for v in rest.split(","))
    return name, (x, y, w, h)


def scale_rect(rect, src, dst):
    """Nearest-map a rect from src size to dst size (floor origin, ceil extent)."""
    x, y, w, h = rect
    sx = dst[0] / float(src[0])
    sy = dst[1] / float(src[1])
    x0, y0 = int(np.floor(x * sx)), int(np.floor(y * sy))
    x1, y1 = int(np.ceil((x + w) * sx)), int(np.ceil((y + h) * sy))
    x0, y0 = max(0, x0), max(0, y0)
    return (x0, y0, min(dst[0], x1) - x0, min(dst[1], y1) - y0)


def build_mask(size, rects_src, src_size):
    """1 = world pixel (compared), 0 = masked out (HUD / view model).

    Shape is (height, width) so it indexes numpy images directly; `size` is the
    (width, height) comparison size.
    """
    m = np.ones((size[1], size[0]), dtype=bool)
    for _name, r in rects_src:
        x, y, w, h = scale_rect(r, src_size, size)
        m[y:y + h, x:x + w] = False
    return m


# --------------------------------------------------------------------------
# structural features
# --------------------------------------------------------------------------

def sobel(g):
    gx = np.zeros_like(g)
    gy = np.zeros_like(g)
    gx[:, 1:-1] = g[:, 2:] - g[:, :-2]
    gy[1:-1, :] = g[2:, :] - g[:-2, :]
    return np.hypot(gx, gy), np.arctan2(gy, gx)


def block_mean(a, mask, bs):
    """Mean of `a` per bs x bs block over masked pixels; NaN when too few."""
    h, w = a.shape
    out = np.full((h // bs, w // bs), np.nan)
    need = 0.25 * bs * bs
    for j in range(h // bs):
        for i in range(w // bs):
            sl = (slice(j * bs, (j + 1) * bs), slice(i * bs, (i + 1) * bs))
            mm = mask[sl]
            if mm.sum() >= need:
                out[j, i] = a[sl][mm].mean()
    return out


def orient_hist(mag, orient, mask, bins=8):
    """Masked edge-orientation histogram, folded to [0,pi) (edges are undirected)."""
    o = np.mod(orient, np.pi)
    idx = np.clip((o / np.pi * bins).astype(np.int64), 0, bins - 1)
    return np.bincount(idx[mask].ravel(), weights=mag[mask].ravel(),
                       minlength=bins).astype(np.float64)


def orient_hist_blocks(mag, orient, mask, bs=16, bins=8):
    """Average of the per-block orientation histograms (blockwise, not global)."""
    h, w = mag.shape
    acc = np.zeros(bins)
    got = 0
    for j in range(h // bs):
        for i in range(w // bs):
            sl = (slice(j * bs, (j + 1) * bs), slice(i * bs, (i + 1) * bs))
            mm = mask[sl]
            if mm.sum() < 0.25 * bs * bs:
                continue
            hh, ho = mag[sl], orient[sl]
            o = np.mod(ho, np.pi)
            idx = np.clip((o / np.pi * bins).astype(np.int64), 0, bins - 1)
            v = np.bincount(idx[mm].ravel(), weights=hh[mm].ravel(), minlength=bins)
            n = np.linalg.norm(v)
            if n > 0:
                acc += v / n
                got += 1
    return acc / got if got else acc


def pearson(a, b):
    ok = np.isfinite(a) & np.isfinite(b)
    a, b = a[ok], b[ok]
    if a.size < 3:
        return float("nan")
    a = a - a.mean()
    b = b - b.mean()
    da, db = np.sqrt((a * a).sum()), np.sqrt((b * b).sum())
    if da == 0.0 or db == 0.0:
        return float("nan")
    return float((a * b).sum() / (da * db))


def cosine(a, b):
    if a.size == 0:
        return float("nan")
    na, nb = np.linalg.norm(a), np.linalg.norm(b)
    if na == 0.0 or nb == 0.0:
        return float("nan")
    return float(a.dot(b) / (na * nb))


KEYS = ("S_grad", "S_density", "S_lum")
# S_orient is measured and printed but deliberately EXCLUDED from the composite:
# scored against a frame known to differ (main menu vs level) it returns ~0.98, so it
# cannot separate anything on this material — see the DISCRIMINATION block.
REPORTED_KEYS = ("S_grad", "S_density", "S_orient", "S_lum")


def score(ref, port, mask):
    """Structural scores of `port` against `ref` (luma arrays), over `mask`."""
    rmag, ror = sobel(ref)
    pmag, por = sobel(port)
    s = {
        "S_grad":    pearson(rmag[mask], pmag[mask]),
        "S_density": pearson(block_mean(rmag, mask, 8), block_mean(pmag, mask, 8)),
        "S_orient":  cosine(orient_hist_blocks(rmag, ror, mask),
                            orient_hist_blocks(pmag, por, mask)),
        "S_lum":     pearson(block_mean(ref, mask, 16), block_mean(port, mask, 16)),
    }
    d = ref[mask] - port[mask]
    s["rmse"] = float(np.sqrt((d ** 2).mean()))
    s["within16"] = float((np.abs(d) <= 16).mean() * 100.0)
    vals = [s[k] for k in KEYS if np.isfinite(s[k])]
    s["composite"] = sum(vals) / len(vals) if vals else float("nan")
    return s


# --------------------------------------------------------------------------
# side-by-side
# --------------------------------------------------------------------------

def side_by_side(ref_rgb, port_rgb, rects_scaled, out_path, labels, head):
    h, w = ref_rgb.shape[0], ref_rgb.shape[1]
    pad, hd = 12, 34
    canvas = Image.new("RGB", (w * 2 + pad * 3, h + hd + pad * 2), (32, 32, 32))
    d = ImageDraw.Draw(canvas)
    font = ImageFont.load_default()
    d.text((pad, 8), head, fill=(235, 235, 235), font=font)

    for k, arr in enumerate((ref_rgb, port_rgb)):
        ox, oy = pad + k * (w + pad), hd
        tile = Image.fromarray(arr).convert("RGBA")
        ov = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        od = ImageDraw.Draw(ov)
        for (x, y, bw, bh) in rects_scaled:
            od.rectangle([x, y, x + bw - 1, y + bh - 1],
                         fill=(200, 30, 30, 90), outline=(255, 80, 80, 255))
        canvas.paste(Image.alpha_composite(tile, ov).convert("RGB"), (ox, oy))
        d.text((ox + 2, oy + h + 4), labels[k], fill=(200, 200, 200), font=font)
    canvas.save(out_path)


# --------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", required=True, help="reference frame (original engine capture)")
    ap.add_argument("--ref-null", action="append", default=[],
                    help="a DIFFERENT reference frame (known-different null), repeatable")
    ap.add_argument("--ref-size", default=None, help="native reference size, e.g. 640x480")
    ap.add_argument("--size", default="320x200", help="comparison size (port dump size)")
    ap.add_argument("--port", action="append", default=[],
                    help="name=path.ppm, repeatable")
    ap.add_argument("--mask", action="append", default=[],
                    help="name=x,y,w,h in REFERENCE pixels, repeatable")
    ap.add_argument("--compare", required=True, help="side-by-side PNG output path")
    ap.add_argument("--best", default=None, help="candidate name (default: first --port)")
    args = ap.parse_args()

    size = parse_size(args.size)
    ref_full = Image.open(args.ref).convert("RGB")
    src_size = parse_size(args.ref_size) if args.ref_size else ref_full.size
    ref_rgb = np.asarray(ref_full.resize(size, Image.NEAREST))
    ref = load_luma(args.ref, size)

    rects = [parse_rect(s) for s in args.mask]
    mask = build_mask(size, rects, src_size)

    ports = []
    for spec in args.port:
        name, path = spec.split("=", 1)
        ports.append((name, path, load_luma(path, size)))
    if not ports:
        print("no --port given", file=sys.stderr)
        return 2
    best_name = args.best or ports[0][0]

    print("reference      : %s (native %dx%d -> nearest %dx%d)"
          % (args.ref, src_size[0], src_size[1], size[0], size[1]))
    print("comparison size: %dx%d   masked-out: %d of %d px (%.1f%%)"
          % (size[0], size[1], (~mask).sum(), mask.size,
             100.0 * (~mask).sum() / mask.size))
    print("masked regions : " + (", ".join(n for n, _ in rects) or "(none)"))

    # ---- candidate + null table -----------------------------------------
    rows = []
    for name, path, arr in ports:
        s = score(ref, arr, mask)
        s["name"], s["path"] = name, path
        rows.append(s)
    cand = next(r for r in rows if r["name"] == best_name)

    # ---- discrimination: does this metric separate anything at all? -----
    print()
    print("DISCRIMINATION (the metric must separate known-different before a score means anything)")
    print("-" * 78)
    disc = []
    disc.append(("POSITIVE ref vs itself", score(ref, ref, mask)))
    for name, _p, arr in ports:
        disc.append(("POSITIVE %s vs itself" % name, score(arr, arr, mask)))
    for rp in args.ref_null:
        disc.append(("NULL ref vs other frame %s" % rp.split("/")[-1],
                     score(ref, load_luma(rp, size), mask)))
    for r in rows:
        if r["name"] != best_name:
            disc.append(("NULL ref vs %s" % r["name"], r))
    for label, s in disc:
        print("  %-40s composite=%7.4f  (grad %6.3f dens %6.3f orient %6.3f lum %6.3f)"
              % (label, s["composite"], s["S_grad"], s["S_density"],
                 s["S_orient"], s["S_lum"]))

    nulls = [s["composite"] for label, s in disc if label.startswith("NULL")]
    poss = [s["composite"] for label, s in disc if label.startswith("POSITIVE")]
    best_null = max(nulls) if nulls else float("nan")
    worst_pos = min(poss) if poss else float("nan")
    margin = cand["composite"] - best_null

    print()
    print("  positive-control floor : %.4f" % worst_pos)
    print("  null ceiling           : %.4f" % best_null)
    print("  separation band        : %.4f" % (worst_pos - best_null))
    if np.isfinite(worst_pos) and np.isfinite(best_null) and worst_pos - best_null < 0.10:
        print("  WARNING: positives and nulls overlap — the metric has no "
              "discriminating power on this material.")

    # ---- ranked table ---------------------------------------------------
    print()
    hdr = "%-24s %8s %9s %9s %8s %9s %8s %8s" % (
        "port render", "S_grad", "S_density", "S_orient", "S_lum",
        "composite", "rmse", "px<=16")
    print(hdr)
    print("-" * len(hdr))
    for r in sorted(rows, key=lambda r: -r["composite"]):
        tag = "  <== CANDIDATE" if r["name"] == best_name else "  (null view)"
        print("%-24s %8.4f %9.4f %9.4f %8.4f %9.4f %8.1f %7.1f%%"
              % (r["name"], r["S_grad"], r["S_density"], r["S_orient"],
                 r["S_lum"], r["composite"], r["rmse"], r["within16"]) + tag)

    print()
    print("MARGIN  candidate(%s) %.4f  -  best null %.4f  =  %.4f"
          % (best_name, cand["composite"], best_null, margin))
    if not nulls:
        print("VERDICT: no null supplied — the score is unranked and must not be interpreted.")
    elif margin < 0.05:
        print("VERDICT: margin %.4f < 0.05 — the candidate is NOT separable from views "
              "known to be wrong. No match may be claimed." % margin)
    elif np.isfinite(worst_pos) and cand["composite"] < worst_pos - 0.10:
        print("VERDICT: candidate sits well below the positive-control floor — the views "
              "do NOT align, even though it beats the nulls.")
    else:
        print("VERDICT: candidate beats every null by %.4f and sits near the positive "
              "floor — the views align structurally." % margin)
    print("NOTE: no number here is a pixel-exactness claim. All four scores are "
          "structural correlations over the masked world area only.")

    scaled = [scale_rect(r[1], src_size, size) for r in rects]
    side_by_side(
        ref_rgb, load_rgb(cand["path"], size), scaled, args.compare,
        ["ORIGINAL  %dx%d -> nearest %dx%d" % (src_size[0], src_size[1], size[0], size[1]),
         "PORT  --dump-frame %dx%d  (%s)" % (size[0], size[1], best_name)],
        "ORIGINAL (Wine capture of tnp.exe)  |  PORT tnp_engine   -- red boxes = masked HUD / view model")
    print()
    print("side-by-side written to %s" % args.compare)
    return 0


if __name__ == "__main__":
    sys.exit(main())
