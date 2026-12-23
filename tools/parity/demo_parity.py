#!/usr/bin/env python3
"""Compare the retail server, as recorded in the shipped .DEM files, with the port.

    demo_parity.py --engine src/engine/tnp_engine --assets TC [--demos TC] [--work DIR]
    demo_parity.py --demo 2 ...                            one recording, about a minute
    demo_parity.py --reuse --work DIR --assets TC         tables again from existing runs
    demo_parity.py --verify ...                            C decoder against this one

For every recording the port simulates the same map with the recording's own frame times
while the player's actor is carried along the recorded path (engine option --demo-follow);
no input is replayed. What is compared, and what cannot be: research/notes/PARITY-REPORT.md.

Provenance: original.
"""
from __future__ import annotations

import argparse
import bisect
import collections
import math
import os
import re
import statistics
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from parity import demo_stream as ds  # noqa: E402
from parity import sources  # noqa: E402

POLY, SPAWNED, CAMERA = 0x8000, 0x08000000, 0x40000000
# 0x4000 grid link, 0x08000000 "just placed": set and cleared by the engine every frame.
VOLATILE = 0x08004000
NEAR = 2.0


# ---- names ---------------------------------------------------------------------------

class Anims:
    """Frame index -> animation, from ANIMS.SEQ (research/notes/formats/seq.md)."""

    def __init__(self, blob):
        h = struct.unpack("<13i", blob[:52])
        self.next, self.seconds = [], []
        for k in range(h[12]):
            f = struct.unpack_from("<4ifi", blob, h[11] + 24 * k)
            self.next.append(f[3])
            self.seconds.append(f[4])
        pos, self.start, self.name = h[8], [], []
        for _ in range(h[9]):
            end = blob.index(b"\0", pos)
            self.name.append(blob[pos:end].decode("latin1"))
            self.start.append(struct.unpack_from("<i", blob, end + 1)[0])
            pos = end + 5

    def of(self, frame):
        k = bisect.bisect_right(self.start, frame) - 1
        return self.name[k] if k >= 0 else "?"


# ---- the two streams as tracks -------------------------------------------------------

class Side:
    """What one server showed: per slot a list of (time, fields) whenever it changed."""

    def __init__(self):
        self.tracks = collections.defaultdict(list)      # slot -> [(t, fields or None)]
        self.times = []

    def add(self, t, slot, fields):
        tr = self.tracks[slot]
        if tr and tr[-1][0] == t:
            tr[-1] = (t, fields)
        else:
            tr.append((t, fields))

    def at(self, slot, t):
        tr = self.tracks.get(slot)
        if not tr:
            return None
        k = bisect.bisect_right(tr, t + 1e-3, key=lambda x: x[0]) - 1
        return tr[k][1] if k >= 0 else None

    def lives(self, slot):
        """Split a track at removals, at records that place an actor anew (the server sends
        the 0x08000000 bit once; the client keeps it) and at jumps no motion explains."""
        cur = []
        for t, f in self.tracks[slot]:
            if f is None or not f["flags"] & 0x80000000:
                if cur:
                    yield cur
                cur = []
                continue
            if cur and (f.get("placed") or (f["flags"] ^ cur[-1][1]["flags"]) & POLY or
                        distance(f, cur[-1][1]) > max(150.0, 3000.0 * (t - cur[-1][0]))):
                yield cur
                cur = []
            cur.append((t, f))
        if cur:
            yield cur


def load_retail(path):
    s, info = Side(), dict(first={}, pulses=[], stats=[], texts=[], messages=collections.Counter())
    last = None
    for m, slots in ds.read_demo(path):
        info["messages"][m.type] += 1
        if m.time != last:
            s.times.append(m.time)
            last = m.time
        if m.type == 0x2D:
            for i, mask, _ in m.value["records"]:
                f = None if mask & 1 else dict(slots[i])
                if f:
                    f["placed"] = bool(mask & SPAWNED and f["flags"] & SPAWNED)
                s.add(m.time, i, f)
                if not mask & 1 and i not in info["first"]:
                    info["first"][i] = (m.time, dict(slots[i]))
        elif m.type == 0x36:
            info["pulses"].append((m.time, m.value))
            for i in list(s.tracks):
                if i not in m.value and s.tracks[i][-1][1] is not None:
                    s.add(m.time, i, None)
        elif m.type == 0x27:
            info["stats"].append((m.time, m.value))
        elif m.type == 0x31:
            info["player"] = max(p[3] for p in m.value[0])
        elif m.type == 0x30:
            info["map"] = m.value[3].upper()
    return s, info


def load_port(path):
    s = Side()
    for t, _, changed in ds.read_state(path):
        s.times.append(t)
        for i, f in changed.items():
            s.add(t, i, f)
    return s


# ---- actors at the start ---------------------------------------------------------------

def distance(a, b):
    return max(abs(a[k] - b[k]) for k in "xyz")


def align(retail, port, info):
    """Pair retail slots with port slots, in slot order (creation order), allowing gaps."""
    t0, live = info["pulses"][0]
    first = {s: v for s, v in info["first"].items() if s in live}
    R = sorted(live)
    P = [s for s in sorted(port.tracks) if port.at(s, t0)]

    def score(a, b):
        same = 0.6 if a == b else 0.3
        if a not in first:
            return same
        t, r = first[a]
        p, q = port.at(b, t0), port.at(b, t)
        if (r["flags"] ^ p["flags"]) & POLY:
            return -4.0
        if distance(r, p) < NEAR or (q and distance(r, q) < NEAR):
            return 10.0 + 2.0 * (r["model"] == p["model"])
        return -1.5 + same

    n, m = len(R), len(P)
    best = [[-float(i + j) if not i or not j else 0.0 for j in range(m + 1)] for i in range(n + 1)]
    for i in range(1, n + 1):
        for j in range(1, m + 1):
            best[i][j] = max(best[i-1][j-1] + score(R[i-1], P[j-1]), best[i-1][j] - 1, best[i][j-1] - 1)
    pairs, i, j = [], n, m
    while i and j:
        if best[i][j] == best[i-1][j-1] + score(R[i-1], P[j-1]):
            i, j = i - 1, j - 1
            pairs.append((R[i], P[j]))
        elif best[i][j] == best[i-1][j] - 1:
            i -= 1
            pairs.append((R[i], None))
        else:
            j -= 1
            pairs.append((None, P[j]))
    pairs += [(a, None) for a in R[:i]] + [(None, b) for b in P[:j]]
    return pairs[::-1], first, t0


def on_wire(f):
    """The port's value of each field after the retail encoding."""
    trunc8 = lambda v: float(int(v) & 0xFF)
    wide = f["radius"] > 255 or f["height"] > 255
    fix = lambda v: (int(v) & 0xFF) + ((int((v - int(v)) * 256)) & 0xFF) / 256
    return dict(radius=f["radius"] if wide else trunc8(f["radius"]),
                height=f["height"] if wide else trunc8(f["height"]),
                e4=(int(f["e4"] * 255) & 0xFF) / 255 if 0 <= f["e4"] <= 1 else f["e4"],
                hscale=fix(f["hscale"]), vscale=fix(f["vscale"]), kind=f["kind"], tint=f["tint"],
                c14c=(f["c14c"] // 16 & 0xFF) * 16, v150=f["v150"], v18c=int(f["v18c"]),
                v1b8=f["v1b8"], yaw=f["yaw"], pitch=f["pitch"], roll=f["roll"],
                **{f"f{k}": f[f"f{k}"] for k in range(5)})


# Tolerances: one step of the encoding. Whole-number fields (flags above all) must be equal.
STEP = dict(e4=1.01 / 255, hscale=1.01 / 256, vscale=1.01 / 256, yaw=0.026, pitch=0.026, roll=0.026,
            radius=1.01, height=1.01)


def compare_start(retail, port, info, anims, out):
    pairs, first, t0 = align(retail, port, info)
    player = info["player"]
    status = collections.Counter()
    fields = collections.defaultdict(lambda: [0, 0, []])
    frames, moved = [0, 0, 0], []
    for a, b in pairs:
        if a is None or b is None:
            status["missing in port" if b is None else "extra in port"] += 1
            continue
        status["paired"] += 1
        if a not in first:
            status["paired, never shown"] += 1
            continue
        t, r = first[a]
        p0, p = port.at(b, t0), port.at(b, t)
        # The same moment if the actor is there, else where it began (it may have wandered off).
        q = p if p and distance(r, p) < NEAR else p0
        if a == player or r["flags"] & CAMERA:
            status["player and camera"] += 1
            continue
        if distance(r, q) >= NEAR:
            status["shown elsewhere"] += 1
            moved.append((a, b, t, r, q))
            continue
        status["same place"] += 1
        w = on_wire(q)
        diffs = dict(flags=(r["flags"] & ~VOLATILE, q["flags"] & ~VOLATILE))
        diffs.update({k: (r[k], v) for k, v in w.items()})
        for k, (x, y) in diffs.items():
            if k in ("yaw", "pitch", "roll"):
                ok = abs(math.remainder(x - y, math.tau)) <= STEP[k]
            else:
                whole = isinstance(x, int) and isinstance(y, int) and k not in STEP
                ok = x == y if whole else abs(x - y) <= STEP.get(k, 1e-3 * max(1.0, abs(x)))
            fields[k][0] += 1
            fields[k][1] += ok
            if not ok:
                fields[k][2].append((a, b, r, q, x, y))
        if not r["flags"] & POLY:
            if r["model"] == q["model"]:
                frames[0] += 1
            elif anims.of(r["model"]) == anims.of(q["model"]):
                frames[1] += 1
            else:
                frames[2] += 1
                moved.append((a, b, t, r, q))
        else:
            frames[0] += r["model"] == q["model"]
            frames[2] += r["model"] != q["model"]
    out(f"live at t={t0:.2f}: retail {len(info['pulses'][0][1])}, "
        f"port {sum(1 for _, b in pairs if b is not None)}")
    slots = sum(1 for a, b in pairs if a is not None and a == b)
    out(f"same slot number: {slots}")
    for k in ("paired", "missing in port", "extra in port", "paired, never shown", "player and camera",
              "same place", "shown elsewhere"):
        out(f"  {k:22} {status[k]}")
    out(f"  frame: identical {frames[0]}, other phase of the same animation {frames[1]}, "
        f"other animation {frames[2]}")
    out("  field      equal / compared")
    for k, (n, ok, bad) in fields.items():
        note = ""
        if bad:
            c = collections.Counter(
                (f"{x:#x} -> {y:#x}" if k == "flags" else f"{x:.3g} -> {y:.3g}") +
                f" ({'brush' if r['flags'] & POLY else anims.of(r['model'])})" for _, _, r, _, x, y in bad)
            note = "   retail -> port: " + "; ".join(f"{v}x {t}" for t, v in c.most_common(4))
        out(f"  {k:10} {ok:4} / {n:<4}{note}")
    for a, b, t, r, q in moved:
        out(f"    slot {a}/{b} t={t:.1f}: retail {name(r, anims)} at "
            f"{r['x']:.0f},{r['y']:.0f},{r['z']:.0f}; port {name(q, anims)} at "
            f"{q['x']:.0f},{q['y']:.0f},{q['z']:.0f}")
    return pairs


def name(f, anims):
    return f"brush {f['model']}" if f["flags"] & POLY else anims.of(f["model"])


# ---- laws of motion --------------------------------------------------------------------

def frame_times(side):
    """(animation, frame, next frame) -> how long `frame` was shown."""
    out = collections.defaultdict(list)
    for slot in side.tracks:
        for life in side.lives(slot):
            since = None
            for (t0, a), (t1, b) in zip(life, life[1:]):
                if a["flags"] & POLY or a["model"] == b["model"]:
                    continue
                if since is not None and t1 - since < 1.0:
                    out[(a["model"], b["model"])].append(t1 - since)
                since = t1
    return out


def compare_frames(retail, port, anims, out):
    r, p = frame_times(retail), frame_times(port)
    linked = lambda d: {k: v for k, v in d.items() if anims.next[k[0]] == k[1] and k[0] != k[1]}
    r, p = linked(r), linked(p)
    good = total = 0
    bad = []
    seq_good = seq_total = 0
    for k in sorted(r):
        if len(r[k]) < 5:
            continue
        a = statistics.median(r[k])
        seq_total += 1
        seq_good += abs(a - anims.seconds[k[0]]) <= 0.035
        if len(p.get(k, ())) < 5:
            continue
        b = statistics.median(p[k])
        total += 1
        if abs(a - b) <= 0.035:
            good += 1
        else:
            bad.append((anims.of(k[0]), k, a, b, len(r[k]), len(p[k])))
    out(f"frame durations: {len(r)} linked transitions seen in the recording; {seq_total} seen 5 times "
        f"or more, {seq_good} within one frame of ANIMS.SEQ")
    out(f"  also seen 5 times in the port: {total}, median within one frame (35 ms): {good}")
    for n, k, a, b, i, j in bad[:12]:
        out(f"    {n} {k[0]}->{k[1]}: retail {a * 1000:.0f} ms (n={i}), port {b * 1000:.0f} ms (n={j})")
    return good, total


def steps(side, accept, longest=0.12):
    """(fields before, fields after, dt) for consecutive updates of one actor."""
    for slot in side.tracks:
        for life in side.lives(slot):
            for (t0, a), (t1, b) in zip(life, life[1:]):
                if 0.005 < t1 - t0 <= longest and accept(slot, a):
                    yield slot, a, b, t1 - t0


def ground_speeds(side, anims, skip):
    out = collections.defaultdict(list)
    for slot, a, b, dt in steps(side, lambda s, f: s != skip and not f["flags"] & (POLY | CAMERA)):
        v = math.hypot(b["x"] - a["x"], b["y"] - a["y"]) / dt
        if 5 < v < 3000:
            out[anims.of(a["model"])].append(v)
    return out


def compare_speeds(retail, port, anims, info, port_player, out):
    r, p = ground_speeds(retail, anims, info["player"]), ground_speeds(port, anims, port_player)
    rows = []
    # Gore, rubble, glass and sparks are thrown at random speeds: no law to compare.
    chance = re.compile(r"pulp|chunks|glass|muzzle|explosion|spurt|shell|gibs", re.I)
    r = {k: v for k, v in r.items() if not chance.search(k)}
    for k in sorted(r):
        if len(r[k]) >= 12 and len(p.get(k, ())) >= 12:
            a, b = statistics.median(r[k]), statistics.median(p[k])
            rows.append((k, a, b, len(r[k]), len(p[k])))
    good = [x for x in rows if abs(x[1] - x[2]) <= max(6.0, 0.08 * x[1])]
    out(f"horizontal speed per animation (12+ samples on both sides): {len(rows)}, "
        f"medians within 8%: {len(good)}")
    for k, a, b, i, j in rows:
        mark = " " if (k, a, b, i, j) in good else "*"
        out(f"   {mark}{k:26} retail {a:7.1f}  port {b:7.1f}   n={i}/{j}")
    alone = sorted((k for k in r if len(r[k]) >= 12 and len(p.get(k, ())) < 12), key=lambda k: -len(r[k]))
    out("  recording only: " + ", ".join(f"{k} {statistics.median(r[k]):.0f}" for k in alone[:16]))


def falls(side, skip):
    """Vertical acceleration from three consecutive updates in free flight."""
    out = []
    for slot in side.tracks:
        if slot == skip:
            continue
        for life in side.lives(slot):
            for (t0, a), (t1, b), (t2, c) in zip(life, life[1:], life[2:]):
                d1, d2 = t1 - t0, t2 - t1
                if a["flags"] & (POLY | CAMERA) or not (0.01 < d1 < 0.1 and 0.01 < d2 < 0.1):
                    continue
                v1, v2 = (b["z"] - a["z"]) / d1, (c["z"] - b["z"]) / d2
                if v2 < v1 - 1 and abs(v1) > 1 and v2 < -20:
                    out.append((v2 - v1) / d2)          # velocity changes, then moves: 1 step
    return out


def compare_gravity(retail, port, info, port_player, out):
    row = []
    for label, side, skip in (("retail", retail, info["player"]), ("port", port, port_player)):
        a = falls(side, skip)
        c = collections.Counter(round(x / 50) * 50 for x in a if -3000 < x < 0)
        row.append(f"{label} n={len(a)} " + ", ".join(f"{k}: {v}" for k, v in c.most_common(4)))
    out("vertical acceleration of falling actors, most common (units/s2, 50 wide): " + " | ".join(row))


def brush_motion(side, slot):
    v, w, lo, hi, turn = [], [], None, None, 0.0
    if slot not in side.tracks:
        return None
    tr = max(side.lives(slot), key=len, default=[])
    if not tr or not tr[0][1]["flags"] & POLY:
        return None
    for (t0, a), (t1, b) in zip(tr, tr[1:]):
        d = math.dist([a[k] for k in "xyz"], [b[k] for k in "xyz"])
        turn_step = max(abs(math.remainder(b[k] - a[k], math.tau)) for k in ("yaw", "pitch", "roll"))
        if 0.005 < t1 - t0 < 0.12:
            if d > 0.05: v.append(d / (t1 - t0))
            if turn_step > 0.002: w.append(turn_step / (t1 - t0))
    home = tr[0][1]
    far = max(math.dist([home[k] for k in "xyz"], [f[k] for k in "xyz"]) for _, f in tr)
    turn = max(max(abs(math.remainder(f[k] - home[k], math.tau)) for k in ("yaw", "pitch", "roll")) for _, f in tr)
    if far < 0.5 and turn < 0.02:
        return None
    med = lambda x: statistics.median(x) if len(x) >= 2 else 0.0
    return far, med(v), turn, med(w)


def compare_brushes(retail, port, extra, pairs, out):
    rows, only_r, only_p = [], [], []
    for a, b in pairs:
        if a is None or b is None:
            continue
        r = brush_motion(retail, a)
        p = brush_motion(port, b) or next(filter(None, (brush_motion(x, b) for x in extra)), None)
        if r and p: rows.append((a, b, r, p))
        elif r: only_r.append((a, r))
        elif p and a in retail.tracks: only_p.append((b, p))
    close = lambda x, y, tol: abs(x - y) <= max(tol, 0.08 * abs(x))
    good = 0
    out(f"moving brushes: both {len(rows)}, recording only {len(only_r)}, port only (shown in the recording) {len(only_p)}")
    for a, b, r, p in rows:
        ok = close(r[0], p[0], 1.0) and close(r[1], p[1], 4.0) and close(r[2], p[2], 0.05) and close(r[3], p[3], 0.1)
        good += ok
        out(f"   {' ' if ok else '*'}slot {a}/{b}: travel {r[0]:.1f}/{p[0]:.1f} at {r[1]:.0f}/{p[1]:.0f} u/s, "
            f"turn {math.degrees(r[2]):.0f}/{math.degrees(p[2]):.0f} deg at {math.degrees(r[3]):.0f}/{math.degrees(p[3]):.0f} deg/s")
    out(f"  same travel, turn and rates: {good} of {len(rows)}")
    if only_r:
        out("  recording only: " + ", ".join(
            f"{a} ({r[0]:.0f} u at {r[1]:.0f}, {math.degrees(r[2]):.0f} deg at {math.degrees(r[3]):.0f})" for a, r in only_r[:14]))
    if only_p:
        out("  port only: " + ", ".join(
            f"{a} ({r[0]:.0f} u at {r[1]:.0f}, {math.degrees(r[2]):.0f} deg at {math.degrees(r[3]):.0f})" for a, r in only_p[:14]))


def steady(side, slot, low, high):
    """Speeds after five steps in a row whose heading is low..high degrees off the yaw."""
    out = []
    for life in side.lives(slot):
        row = 0
        for (t0, a), (t1, b) in zip(life, life[1:]):
            dt, dx, dy = t1 - t0, b["x"] - a["x"], b["y"] - a["y"]
            off = abs(math.degrees(math.remainder(math.atan2(dy, dx) - a["yaw"], math.tau)))
            row = row + 1 if 0.005 < dt < 0.12 and math.hypot(dx, dy) > 1 and low <= off <= high else 0
            if row > 5:
                out.append(math.hypot(dx, dy) / dt)
    return out


def turning(side, slot):
    """Mean rate of every turn that keeps its direction for eight steps or more (the angle
    itself comes in steps of 1.4 degrees)."""
    out = []
    for life in side.lives(slot):
        run = []
        for (t0, a), (t1, b) in zip(life, life[1:]):
            d = math.remainder(b["yaw"] - a["yaw"], math.tau)
            if t1 - t0 < 0.12 and abs(d) > 0.01 and (not run or (d > 0) == (run[-1][0] > 0)):
                run.append((d, t1 - t0))
                continue
            if len(run) >= 8:
                out.append(abs(math.degrees(sum(x for x, _ in run[1:-1]) / sum(x for _, x in run[1:-1]))))
            run = []
    return out


def compare_player(retail, info, walk, hero, out):
    def mode(v):
        c = collections.Counter(round(x) for x in v)
        return f"{c.most_common(1)[0][0]:4} (n={len(v)})" if v else "   -"
    a, b = info["player"], hero
    out("player, most common steady speed (u/s) and fastest sustained turn (deg/s):")
    out(f"  running forward   retail {mode(steady(retail, a, 0, 8))}   port {mode(steady(walk, b, 0, 8))}")
    out(f"  running backward  retail {mode(steady(retail, a, 172, 180))}   port {mode(steady(walk, b, 172, 180))}")
    r, p = turning(retail, a), turning(walk, b)
    if r and p:
        out(f"  turning by key    retail {max(r):.0f} (median {statistics.median(r):.0f}, n={len(r)})   port {max(p):.0f}")


# ---- runs ------------------------------------------------------------------------------

def longest_run(side, slot, low, high):
    """Where the recorded player started his longest straight run in this direction."""
    best, start = (0, None), None
    for life in side.lives(slot):
        n = 0
        for (t0, a), (t1, b) in zip(life, life[1:]):
            dx, dy = b["x"] - a["x"], b["y"] - a["y"]
            off = abs(math.degrees(math.remainder(math.atan2(dy, dx) - a["yaw"], math.tau)))
            if 0.005 < t1 - t0 < 0.12 and math.hypot(dx, dy) > 1 and low <= off <= high and abs(b["yaw"] - a["yaw"]) < 0.01:
                start = a if n == 0 else start
                n += 1
                best = max(best, (n, start), key=lambda x: x[0])
            else:
                n = 0
    f = best[1]
    return f"{f['x']:.0f} {f['y']:.0f} {f['z'] + 4:.0f} {math.degrees(f['yaw']):.0f}"


def walk_script(side, slot):
    """The same two runs with the port's keys, and a turn."""
    return (f"30 warp {longest_run(side, slot, 0, 8)}\n40 down shift\n40 down up\n70 up up\n"
            f"80 warp {longest_run(side, slot, 172, 180)}\n90 down down\n120 up down\n"
            "160 down left\n200 up left\n")


# The recorded player's pose when a brush he operates starts to move (DEMO3). The use key is
# ignored for the first two seconds after a spawn, in the scripts themselves.
SWITCHES = {"PRISON": ["30 warp 235 -2593 208 -92\n90 tap e\n",
                       "30 warp -252 2564 -352 -49\n90 tap e\n",
                       "30 warp 58 2508 -352 -39\n90 tap e\n"]}


def run(engine, assets, work, args, log):
    packs = [a for n in ("TNP.VPK", "MAPS.VPK") for a in ("--vpk", os.path.join(assets, n))]
    with open(os.path.join(work, log), "w") as f:
        rc = subprocess.run([engine, *packs, *args], stdout=f, stderr=subprocess.STDOUT, cwd=work).returncode
    if rc:
        raise SystemExit(f"{engine}: exit {rc}, see {os.path.join(work, log)}")


def port_player(log):
    found = re.search(r"PLAYER: spawned slot (\d+)", open(log, errors="replace").read())
    if not found:
        raise SystemExit(f"{log}: the port spawned no player")
    return int(found[1])


def verify(engine, assets, demos, work, out):
    """Every field of every slot, C decoder and CLACTORS image against this decoder."""
    for i, path in demos.items():
        state = os.path.join(work, f"play{i}.state")
        run(engine, assets, work, ["--playdemo", path, "--demo-state", state, "--frames", "20000"], f"play{i}.log")
        stream, done = ds.read_demo(path), False
        mine = [dict(ds.EMPTY) for _ in range(ds.SLOTS)]
        pending = next(stream, None)
        checked = wrong = frames = 0
        for t, slots, _ in ds.read_state(state):
            while pending and pending[0].time <= t:
                mine = pending[1]
                snap = {k: dict(f) for k, f in enumerate(mine) if f["flags"] & 0x80000000}
                pending = next(stream, None)
            if frames % 10 == 0:
                for k in set(snap) | set(slots):
                    a, b = snap.get(k), slots.get(k)
                    checked += 1
                    wrong += a is None or b is None or any(
                        a[f] != b[f] if isinstance(a[f], int) and isinstance(b[f], int)
                        else not abs(a[f] - b[f]) <= 1e-4 * max(1, abs(a[f])) for f in ds.EMPTY)
            frames += 1
        out(f"{os.path.basename(path)}: {frames} frames, {checked} actor records compared, {wrong} differ")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--engine")
    ap.add_argument("--assets", required=True, help="directory with TNP.VPK and MAPS.VPK")
    ap.add_argument("--demos", help="directory with DEMO1..3.DEM (default: --assets)")
    ap.add_argument("--work", default="demo_parity.work")
    ap.add_argument("--reuse", action="store_true", help="use the state files already in --work")
    ap.add_argument("--verify", action="store_true")
    ap.add_argument("--demo", type=int, choices=(1, 2, 3), help="this recording only; runs "
                    "with a --work of their own can go side by side")
    a = ap.parse_args()
    a.assets, a.work = os.path.abspath(a.assets), os.path.abspath(a.work)
    a.demos = os.path.abspath(a.demos or a.assets)
    os.makedirs(a.work, exist_ok=True)
    chosen = (a.demo,) if a.demo else (1, 2, 3)
    demos = {i: os.path.join(a.demos, f"DEMO{i}.DEM") for i in (1, 2, 3)}
    out = lambda line="": print(line, flush=True)
    engine = os.path.abspath(a.engine) if a.engine else None
    if not engine and (a.verify or not a.reuse):
        ap.error("--engine is needed")
    if a.verify:
        verify(engine, a.assets, {i: demos[i] for i in chosen}, a.work, out)
        return
    anims = Anims(sources.discover(a.assets).named("ANIMS.SEQ")[0].read())

    walk_state = os.path.join(a.work, "walk.state")
    if not a.reuse:
        script = os.path.join(a.work, "walk.txt")
        side, info = load_retail(demos[1])
        open(script, "w").write(walk_script(side, info["player"]))
        run(engine, a.assets, a.work, ["--map", "MAPS\\MISSION.VBM", "--script", script, "--demo-state",
                                       walk_state, "--frames", "240"], "walk.log")
    walk = load_port(walk_state)
    hero = port_player(os.path.join(a.work, "walk.log"))

    for i, path in ((k, demos[k]) for k in chosen):
        retail, info = load_retail(path)
        state = os.path.join(a.work, f"follow{i}.state")
        if not a.reuse:
            run(engine, a.assets, a.work, ["--map", f"MAPS\\{info['map']}.VBM", "--demo-follow", path,
                                           "--demo-state", state, "--frames", "20000"], f"follow{i}.log")
        port = load_port(state)
        out(f"\n===== {os.path.basename(path)}: {info['map']}, {retail.times[-1]:.1f} s, "
            f"{sum(info['messages'].values())} messages, {len(retail.times)} frames =====")
        pairs = compare_start(retail, port, info, anims, out)
        hero_slot = port_player(os.path.join(a.work, f"follow{i}.log"))
        out()
        compare_frames(retail, port, anims, out)
        compare_speeds(retail, port, anims, info, hero_slot, out)
        compare_gravity(retail, port, info, hero_slot, out)
        used = []
        for k, keys in enumerate(SWITCHES.get(info["map"], ())):
            state, script = (os.path.join(a.work, f"switch{k}.{x}") for x in ("state", "txt"))
            if not a.reuse:
                open(script, "w").write(keys)
                run(engine, a.assets, a.work, ["--map", f"MAPS\\{info['map']}.VBM", "--script", script,
                                               "--demo-state", state, "--frames", "420"], f"switch{k}.log")
            used.append(load_port(state))
        compare_brushes(retail, port, used, pairs, out)
        compare_player(retail, info, walk, hero, out)
        counts = []
        for k in range(0, len(info["pulses"]), max(1, len(info["pulses"]) // 8)):
            t, live = info["pulses"][k]
            counts.append(f"{t:.0f}s {len(live)}/{sum(1 for s in port.tracks if port.at(s, t))}")
        out("live actors over time, retail/port: " + ", ".join(counts))


if __name__ == "__main__":
    main()
