#!/usr/bin/env python3
"""avi_ffmpeg.py DUMP DIR : compare the movie reader with ffmpeg on every movie in DIR.

Every picture (RGB24) and every sound sample, byte for byte. DUMP is the built avi_dump.
Provenance: original.
"""
import pathlib
import subprocess
import sys


def ffmpeg(path, *args):
    return subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), *args, "-"],
                          stdout=subprocess.PIPE, check=True).stdout


def again(path):
    """Numbers of the pictures without data: "the same again". ffmpeg leaves them out."""
    d, out, n = path.read_bytes(), [], 0
    at = d.index(b"movi") + 4
    while at + 8 <= len(d) and d[at:at + 4] != b"idx1":
        kind, size = d[at:at + 4], int.from_bytes(d[at + 4:at + 8], "little")
        if kind == b"LIST":
            at += 12
            continue
        if kind[2:] in (b"db", b"dc"):
            out += [n] if size == 0 else []
            n += 1
        at += 8 + size + (size & 1)
    return out


def main():
    dump, where = sys.argv[1], pathlib.Path(sys.argv[2])
    movies = sorted(p for p in where.iterdir() if p.suffix.lower() == ".avi")
    bad = pictures = samples = 0
    for path in movies:
        size = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v", "-show_entries",
                               "stream=width,height,codec_name", "-of", "csv=p=0", str(path)],
                              stdout=subprocess.PIPE, check=True, text=True).stdout.strip().split(",")
        frame = int(size[1]) * int(size[2]) * 3
        want = ffmpeg(path, "-map", "0:v", "-fps_mode", "passthrough", "-f", "rawvideo",
                      "-pix_fmt", "rgb24")
        for i in again(path):
            want = want[:i * frame] + want[(i - 1) * frame:i * frame] + want[i * frame:]
        got = subprocess.run([dump, str(path), "rgb"], stdout=subprocess.PIPE, check=True).stdout
        n, k = len(want) // frame, len(got) // frame
        same = sum(want[i * frame:(i + 1) * frame] == got[i * frame:(i + 1) * frame]
                   for i in range(min(n, k)))
        ws = ffmpeg(path, "-map", "0:a", "-f", "u8", "-c:a", "pcm_u8")
        gs = subprocess.run([dump, str(path), "pcm"], stdout=subprocess.PIPE, check=True).stdout
        ok = n == k == same and len(got) == len(want) and ws == gs
        bad += not ok
        pictures += same
        samples += len(gs) if ws == gs else 0
        print("%-4s %-13s %-9s pictures %d/%d of %d, sound %s (%d samples)" % (
            "ok" if ok else "BAD", path.name, size[0], same, n, k,
            "equal" if ws == gs else "DIFFERS", len(gs)))
    print("%d/%d movies equal, %d pictures, %d samples" % (len(movies) - bad, len(movies), pictures, samples))
    return bad != 0 or not movies


sys.exit(main())
