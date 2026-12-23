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
