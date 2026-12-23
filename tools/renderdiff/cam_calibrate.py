#!/usr/bin/env python3
"""
cam_calibrate.py — calibrate the third-person follow pose (player x/y/z, yaw,
boom, height, fov) against a captured reference frame, scoring renderdiff's
LOAD-BEARING structural channels only: S_grad (primary) and S_density
(tie-break). The composite and S_orient are deliberately NOT the objective —
S_orient is a measured fake discriminator and the composite is carried by
S_lum, neither of which says anything about edge alignment.

This is CALIBRATION FROM THE ORACLE, not reverse-engineering: the original's
follow pose and FOV are not pinned in the RE record, so the pose is the one
whose render best aligns edges with the reference under this port's renderer.

Two stages:
  1. COARSE  — grid over (boom, height, fov) with the player at the spawn and
     yaw at the spawn heading. This fixes the framing (look-down angle + zoom).
  2. COORDINATE DESCENT — from the best coarse framing, sweep each of the seven
     parameters (x, y, z, yaw, boom, height, fov) one at a time around the
     current best, shrinking the step each pass. This aligns the framing to the
     reference's edges without a 7-D cross product (which would be tens of
     thousands of renders).

Every pose is rendered by the real engine (subprocess) and scored with
renderdiff.score() over the masked world area. Nulls (known-wrong views) are
scored too so the best S_grad is reported against the null ceiling, not as a
bare number.

Python 3 + numpy + Pillow only (reuses renderdiff.py).

Provenance: original.
"""

import argparse
import math
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import renderdiff as rd  # noqa: E402

PARAMS = ("x", "y", "z", "yaw", "boom", "height", "fov")


def render(engine, vpks, map_name, pose, out):
    """pose = dict(x,y,z,yaw,boom,height,fov). Render one frame to `out`."""
    cmd = [engine]
    for v in vpks:
        cmd += ["--vpk", v]
    cmd += ["--map", map_name,
            "--player", "%.4f" % pose["x"], "%.4f" % pose["y"],
            "%.4f" % pose["z"], "%.4f" % pose["yaw"],
            "--follow", "%.4f" % pose["boom"], "%.4f" % pose["height"]]
    if pose.get("fov"):
        cmd += ["--fov", "%.4f" % pose["fov"]]
    cmd += ["--dump-frame", out]
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return r.returncode == 0 and os.path.exists(out)


def run_batch(engine, vpks, map_name, poses, out_dir, ref, mask, size, workers,
              label=""):
    os.makedirs(out_dir, exist_ok=True)
    rows = []
    state = {"done": 0}
    total = len(poses)

    def work(idx_pose):
        idx, pose = idx_pose
        out = os.path.join(out_dir, "p%06d.ppm" % idx)
        if not render(engine, vpks, map_name, pose, out):
            return None
        s = rd.score(ref, rd.load_luma(out, size), mask)
        s.update(pose)
        s["path"] = out
        return s

    with ThreadPoolExecutor(max_workers=workers) as ex:
        for s in ex.map(work, enumerate(poses)):
            state["done"] += 1
            if total >= 100 and state["done"] % 100 == 0:
                print("  %s... %d/%d" % (label, state["done"], total), flush=True)
            if s is not None:
                rows.append(s)
    return rows


def rank(rows):
    return sorted(rows, key=lambda r: (-r["S_grad"], -r["S_density"]))


def fmt_row(r):
    return ("x=%-8g y=%-8g z=%-6g yaw=%-7g boom=%-6g h=%-6g fov=%-5g  "
            "S_grad=%7.4f S_dens=%7.4f S_lum=%6.3f"
            % (r["x"], r["y"], r["z"], r["yaw"], r["boom"], r["height"],
               r["fov"], r["S_grad"], r["S_density"], r["S_lum"]))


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
    ap.add_argument("--spawn", default="960,-824,48,-90",
                    help="x,y,z,yaw of the spawn the rig tracks")
    # coarse stage
    ap.add_argument("--booms", default="100,170,240,310,380,450,520,600")
    ap.add_argument("--heights", default="200,340,480,620,760,900,1050,1200")
    ap.add_argument("--fovs", default="40,50,60,70,80,90,100,110")
    # coordinate-descent stage
    ap.add_argument("--cd-passes", type=int, default=4)
    ap.add_argument("--cd-steps", default="x=40,y=40,z=20,yaw=10,boom=50,height=100,fov=8",
                    help="base per-parameter step; halved each pass")
    ap.add_argument("--cd-offsets", default="-2,-1,0,1,2",
                    help="multiples of the step tried per parameter")
    ap.add_argument("--workers", type=int, default=12)
    ap.add_argument("--null", action="append", default=[],
                    help="name=path.ppm pre-rendered known-wrong view, repeatable")
    ap.add_argument("--ref-null", action="append", default=[])
    ap.add_argument("--out-dir", default="/tmp/kilo/cam_cal")
    ap.add_argument("--sxs-out", default="/tmp/kilo/cam_cal_best_sxs.png")
    args = ap.parse_args()

    size = rd.parse_size(args.size)
    src_size = rd.parse_size(args.ref_size)
    rects = [rd.parse_rect(s) for s in args.mask]
    mask = rd.build_mask(size, rects, src_size)
    ref = rd.load_luma(args.ref, size)
    ref_rgb = rd.load_rgb(args.ref, size)

    sx, sy, sz, syaw = [float(v) for v in args.spawn.split(",")]
    fl = lambda s: [float(x) for x in s.split(",") if x.strip() != ""]
    booms, heights, fovs = fl(args.booms), fl(args.heights), fl(args.fovs)
    base_step = {}
    for tok in args.cd_steps.split(","):
        k, v = tok.split("=")
        base_step[k] = float(v)
    cd_off = fl(args.cd_offsets)

    print("reference : %s (%s -> nearest %dx%d)  masked-out %.1f%% (%s)"
          % (args.ref, args.ref_size, size[0], size[1],
             100.0 * (~mask).sum() / mask.size,
             ", ".join(n for n, _ in rects) or "none"))
    print("objective : maximize S_grad, tie-break S_density (composite/S_orient ignored)")
    print("spawn     : x=%g y=%g z=%g yaw=%g" % (sx, sy, sz, syaw))

    # ---- STAGE 1: coarse framing (boom x height x fov) -------------------
    coarse = [dict(x=sx, y=sy, z=sz, yaw=syaw, boom=b, height=h, fov=f)
              for b in booms for h in heights for f in fovs]
    print("\nSTAGE 1 (coarse framing): %d renders (boom x height x fov)" % len(coarse))
    crows = rank(run_batch(args.engine, args.vpk, args.map_name, coarse,
                           os.path.join(args.out_dir, "coarse"), ref, mask,
                           size, args.workers, "coarse"))
    for r in crows[:10]:
        print("   " + fmt_row(r))
    if not crows:
        print("no coarse pose rendered")
        return 1
    allrows = list(crows)

    # ---- STAGE 2: coordinate descent from the best coarse framing ---------
    cur = dict((k, crows[0][k]) for k in PARAMS)
    cur["S_grad"], cur["S_density"], cur["S_lum"] = (
        crows[0]["S_grad"], crows[0]["S_density"], crows[0]["S_lum"])
    cur["path"] = crows[0]["path"]
    print("\nSTAGE 2 (coordinate descent) from: " + fmt_row(cur))
    for p in range(args.cd_passes):
        scale = 0.5 ** p
        for name in PARAMS:
            step = base_step[name] * scale
            cands = []
            for m in cd_off:
                if m == 0:
                    continue
                cand = dict(cur)
                cand[name] = cur[name] + m * step
                if name in ("boom", "height", "fov") and cand[name] <= 0:
                    continue
                cands.append(cand)
            if not cands:
                continue
            rows = run_batch(args.engine, args.vpk, args.map_name, cands,
                             os.path.join(args.out_dir, "cd_p%d_%s" % (p, name)),
                             ref, mask, size, args.workers)
            rows = rank(rows)
            if rows and (rows[0]["S_grad"], rows[0]["S_density"]) > (
                    cur["S_grad"], cur["S_density"]):
                cur = dict((k, rows[0][k]) for k in PARAMS)
                cur["S_grad"], cur["S_density"], cur["S_lum"] = (
                    rows[0]["S_grad"], rows[0]["S_density"], rows[0]["S_lum"])
                cur["path"] = rows[0]["path"]
                allrows.extend(rows)
            allrows.append(cur)
        print("  pass %d (step x%.2f): best now " % (p, scale) + fmt_row(cur))

    allrows = rank(allrows)
    print("\n  top poses overall by S_grad:")
    for r in allrows[:15]:
        print("   " + fmt_row(r))

    # ---- nulls -----------------------------------------------------------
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

    best = allrows[0]
    best_null_grad = max((s["S_grad"] for s in nulls), default=float("nan"))
    best_null_dens = max((s["S_density"] for s in nulls), default=float("nan"))

    print("\nNULLS (known-wrong views)")
    for s in nulls:
        print("  %-22s S_grad=%7.4f S_density=%7.4f S_lum=%6.3f"
              % (s["name"], s["S_grad"], s["S_density"], s["S_lum"]))

    print("\n" + "=" * 78)
    print("BEST POSE (max S_grad, tie-break S_density)")
    print("  " + fmt_row(best))
    print("  pitch = -atan2(height,boom) = %.2f deg"
          % (-57.2957795 * math.atan2(best["height"], best["boom"])))
    print("  S_grad    = %.4f   (null ceiling %.4f, margin %+.4f)"
          % (best["S_grad"], best_null_grad, best["S_grad"] - best_null_grad))
    print("  S_density = %.4f   (null ceiling %.4f, margin %+.4f)"
          % (best["S_density"], best_null_dens, best["S_density"] - best_null_dens))
    print("  S_lum     = %.4f   (reported separately, NOT the objective)" % best["S_lum"])
    print("  S_grad POSITIVE? %s" % ("YES" if best["S_grad"] > 0 else "NO"))
    print("  best ppm: %s" % best["path"])

    rd.side_by_side(
        ref_rgb, rd.load_rgb(best["path"], size),
        [rd.scale_rect(r[1], src_size, size) for r in rects], args.sxs_out,
        ["ORIGINAL  %dx%d -> nearest %dx%d" % (src_size[0], src_size[1], size[0], size[1]),
         "PORT best pose (S_grad %.3f)" % best["S_grad"]],
        "ORIGINAL (Wine capture)  |  PORT calibrated follow pose  -- red = masked HUD/player")
    print("side-by-side: %s" % args.sxs_out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
