#!/usr/bin/env python3
"""Save, end the process, start another one, load, and play on: the STATE and CAMERA lines
of the second process must equal those of the first one after its save.

usage: save_resume.py ENGINE TNP.VPK MAPS.VPK WORKDIR [MAP...]
Each map is played for 150 frames, saved, and followed for 200 more with movement and
fire. The second process boots on another level. Exit status 1 on any difference.

Provenance: original.
"""
import os
import re
import subprocess
import sys

SAVE, AFTER = 150, 200
BEFORE = ["20 down w", "60 up w", "70 down d", "100 up d", "110 down ctrl", "140 up ctrl"]
PLAY = [(5, "down w"), (45, "up w"), (50, "down a"), (80, "up a"), (90, "down ctrl"),
        (130, "up ctrl"), (140, "down s"), (170, "up s"), (175, "tap e")]


def run(engine, packs, work, level, name, lines, frames):
    path = os.path.join(work, name)
    with open(path, "w") as f:
        f.write("\n".join(sorted(lines, key=lambda s: int(s.split()[0]))) + "\n")
    cmd = [engine, "--vpk", packs[0], "--vpk", packs[1], "--map", "MAPS\\%s.VBM" % level,
           "--script", path, "--frames", str(frames)]
    r = subprocess.run(cmd, cwd=work, capture_output=True, text=True, errors="replace", timeout=100)
    out = r.stdout + r.stderr
    if r.returncode != 0 or "faults=0" not in out:
        print("%s %s: exit %d, scripts: %s" % (level, name, r.returncode,
                                             re.findall(r"SCRIPTS:.*", out)))
        print(out[-1500:])
        return None
    return out


def states(out, first):
    rows = {}
    for kind, frame, rest in re.findall(r"(STATE|CAMERA) f(\d+) (.*)", out):
        if int(frame) >= first:
            rows[int(frame) - first, kind] = rest
    return rows


def main():
    engine, packs, work = os.path.abspath(sys.argv[1]), [os.path.abspath(p) for p in sys.argv[2:4]], os.path.abspath(sys.argv[4])
    maps = sys.argv[5:] or ["COMPANY", "ZOO", "RIVER", "BAMC", "MALL", "PRISON"]
    failed = 0
    for m in maps:
        d = os.path.join(work, m)
        os.makedirs(d, exist_ok=True)
        for old in ("Save/TNPSAVE9.SAV", "Save/TNPSAVE9.TMP"):
            if os.path.exists(os.path.join(d, old)):
                os.remove(os.path.join(d, old))

        def after(start):
            return (["%d %s" % (start + f, op) for f, op in PLAY] +
                    ["%d state" % (start + f) for f in range(0, AFTER + 1, 4)])
        a = run(engine, packs, d, m, "first.txt",
                BEFORE + ["%d cmd quicksave" % SAVE] + after(SAVE), SAVE + AFTER + 2)
        size = os.path.getsize(os.path.join(d, "Save/TNPSAVE9.SAV")) if a else 0
        b = a and run(engine, packs, d, "COMPANY" if m != "COMPANY" else "ZOO", "second.txt",
                      ["12 cmd quickload"] + after(12), 12 + AFTER + 2)
        if not a or not b:
            failed += 1
            continue
        sa, sb = states(a, SAVE), states(b, 12)
        diff = [k for k in sorted(sa) if sa[k] != sb.get(k)]
        print("%-8s %d bytes, %d lines compared, %d differ" % (m, size, len(sa), len(diff)))
        for k in diff[:3]:
            print("   +%d %s\n     played on: %s\n     loaded:    %s" % (k[0], k[1], sa[k], sb.get(k)))
        failed += bool(diff) or len(sa) < 100
    print("save_resume: %d of %d maps failed" % (failed, len(maps)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
