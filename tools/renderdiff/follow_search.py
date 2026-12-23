#!/usr/bin/env python3
"""
follow_search.py — recover the third-person follow-camera (boom, height) by a
grid search that scores the port's --follow render against a captured reference
frame, using renderdiff.py's structural metric and masks.

This is CALIBRATION FROM THE ORACLE, not reverse-engineering: the original's boom
and height are not pinned in the RE record, so the pose is chosen as the one whose
render best matches the reference framing under this port's renderer. The script
always reports the best pose's composite next to the known-wrong nulls and the
margin over the best null, so a "best" that does not clear the nulls is reported
as such rather than dressed up as a match.

The player model is NOT drawn by the port's world pass (brushes only), so the
player_model mask is what keeps that missing sprite from dominating the score;
the load-bearing signal is the floor/wall composition and the desk geometry.

Usage
-----
  follow_search.py --engine ../..//src/engine/tnp_engine \
      --vpk TC/TNP.VPK --vpk TC/MAPS.VPK --map 'MAPS\\COMPANY.VBM' \
      --ref research/reference/frames/cam_baseline.png --ref-size 640x480 \
      --size 320x200 \
      --mask hud_left=0,0,164,82 --mask hud_right=486,0,154,82 \
      --mask player_model=260,365,110,110 \
      --booms 64,128,192,256,320,384 --heights 128,192,256,320,384,512 \
      --null eyelevel=/tmp/kilo/null_eyelevel.ppm \
      --null exterior=/tmp/kilo/null_exterior.ppm \
      --ref-null research/reference/frames/menu_main.png \
      --out-dir /tmp/kilo/follow_grid

Python 3 + numpy + Pillow only (reuses renderdiff.py).

Provenance: original.
"""

import argparse
import math
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import renderdiff as rd  # noqa: E402


def render(engine, vpks, map_name, boom, height, out):
    cmd = [engine]
    for v in vpks:
        cmd += ["--vpk", v]
    cmd += ["--map", map_name, "--follow", "%.4f" % boom, "%.4f" % height,
            "--dump-frame", out]
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return r.returncode == 0 and os.path.exists(out)


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--engine", required=True)
    ap.add_argument("--vpk", action="append", default=[])
    ap.add_argument("--map", dest="map_name", required=True)
    ap.add_argument("--ref", required=True)
    ap.add_argument("--ref-size", default="640x480")
    ap.add_argument("--size", default="320x200")
    ap.add_argument("--mask", action="append", default=[])
    ap.add_argument("--player", default=None,
                    help="x,y,z,yaw the rig tracks (default: engine's COMPANY spawn)")
    ap.add_argument("--booms", default="64,128,192,256,320,384")
    ap.add_argument("--heights", default="128,192,256,320,384,512")
    ap.add_argument("--null", action="append", default=[],
                    help="name=path.ppm pre-rendered known-wrong view, repeatable")
    ap.add_argument("--ref-null", action="append", default=[])
    ap.add_argument("--out-dir", default="/tmp/kilo/follow_grid")
    args = ap.parse_args()

    size = rd.parse_size(args.size)
    src_size = rd.parse_size(args.ref_size)
    rects = [rd.parse_rect(s) for s in args.mask]
    mask = rd.build_mask(size, rects, src_size)
    ref = rd.load_luma(args.ref, size)
    os.makedirs(args.out_dir, exist_ok=True)

    booms = [float(x) for x in args.booms.split(",") if x.strip()]
    heights = [float(x) for x in args.heights.split(",") if x.strip()]

    print("reference : %s (%s -> nearest %dx%d)  masked-out %.1f%% (%s)"
          % (args.ref, args.ref_size, size[0], size[1],
             100.0 * (~mask).sum() / mask.size,
             ", ".join(n for n, _ in rects) or "none"))
    print("grid      : boom %s x height %s = %d renders"
          % (booms, heights, len(booms) * len(heights)))
    print()

    rows = []
    total = len(booms) * len(heights)
    n = 0
    for b in booms:
        for h in heights:
            out = os.path.join(args.out_dir, "follow_b%d_h%d.ppm" % (int(b), int(h)))
            if not render(args.engine, args.vpk, args.map_name, b, h, out):
                print("  render FAILED boom=%g height=%g" % (b, h))
                continue
            s = rd.score(ref, rd.load_luma(out, size), mask)
            s["name"] = "b%g_h%g" % (b, h)
            s["boom"] = b
            s["height"] = h
            s["path"] = out
            rows.append(s)
            n += 1
            if n % 6 == 0:
                print("  ... %d/%d rendered" % (n, total))

    nulls = []
    for spec in args.null:
        name, path = spec.split("=", 1)
        s = rd.score(ref, rd.load_luma(path, size), mask)
        s["name"] = name
        nulls.append(s)
    for rp in args.ref_null:
        s = rd.score(ref, rd.load_luma(rp, size), mask)
        s["name"] = "refnull:" + rp.split("/")[-1]
        nulls.append(s)

    rows.sort(key=lambda r: -r["composite"])

    print()
    print("RANKED GRID (composite = mean of S_grad, S_density, S_lum; S_orient excluded)")
    print("%-14s %8s %9s %9s %8s %9s %8s" %
          ("pose", "S_grad", "S_density", "S_lum", "composite", "rmse", "px<=16"))
    print("-" * 70)
    for r in rows[:12]:
        print("%-14s %8.4f %9.4f %9.4f %8.4f %9.1f %7.1f%%"
              % (r["name"], r["S_grad"], r["S_density"], r["S_lum"],
                 r["composite"], r["rmse"], r["within16"]))
    if len(rows) > 12:
        print("  ... (%d more)" % (len(rows) - 12))

    print()
    print("NULLS (known-wrong views)")
    for s in nulls:
        print("  %-22s composite=%7.4f  (grad %6.3f dens %6.3f lum %6.3f)"
              % (s["name"], s["composite"], s["S_grad"], s["S_density"], s["S_lum"]))

    best = rows[0] if rows else None
    best_null = max((s["composite"] for s in nulls), default=float("nan"))
    print()
    if best is None:
        print("no grid pose rendered")
        return 1
    print("BEST POSE   : boom=%g height=%g  composite=%.4f  (pitch=-atan2(%g,%g)=%.1f deg)"
          % (best["boom"], best["height"], best["composite"],
             best["height"], best["boom"],
             -57.2957795 * (rd.np.arctan2(best["height"], best["boom"])
                            if hasattr(rd, "np") else __import__("math").atan2(best["height"], best["boom"]))))
    print("BEST NULL   : composite=%.4f" % best_null)
    print("MARGIN      : %.4f" % (best["composite"] - best_null))
    if best["composite"] - best_null < 0.05:
        print("VERDICT     : best pose is NOT separable from the known-wrong nulls "
              "(margin < 0.05). No match may be claimed; this is the best calibration, not a match.")
    else:
        print("VERDICT     : best pose clears the nulls by %.4f (calibration, not a pixel match)."
              % (best["composite"] - best_null))
    print("best pose ppm: %s" % best["path"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
