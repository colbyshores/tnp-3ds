#!/bin/sh
# sound.sh SHOTGUN.WAV : banners/SHOTGUN_banner.wav, a new file, from the game's SOUNDS\SHOTGUN.WAV: the blast once, in both speakers together,
# from the start as the pieces spring up (build.py: STAGE); it ends before all of them stand.
# Provenance: original.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
# Mono to the very end: adelay holds back only the first channel of a stereo sound, and the other speaker then says it at once.
[ "$(basename "$1")" != SHOTGUN_banner.wav ] || { echo "give the game's own sound, not the one made from it"; exit 1; }
mkdir -p "$R/banners"
ffmpeg -v error -y -i "$1" -af "atrim=0:1.2,asetpts=PTS-STARTPTS,aresample=22050,afade=t=out:st=1.11:d=0.08,volume=0.707,pan=stereo|c0=c0|c1=c0" \
    -c:a pcm_s16le -fflags +bitexact "$R/banners/SHOTGUN_banner.wav"
python3 -I - "$R/banners/SHOTGUN_banner.wav" <<'P'
import array, sys, wave
w = wave.open(sys.argv[1])
a = array.array('h', w.readframes(w.getnframes()))
left, right = a[::2], a[1::2]
first = next(i for i, v in enumerate(left) if abs(v) > 300) / w.getframerate()
long = w.getnframes() / w.getframerate()
print('SHOTGUN_banner.wav: %.2f s long, the blast from %.2f s, peak %d' % (long, first, max(map(abs, a))))
if left != right or w.getnchannels() != 2 or long > 1.7 or not 0 <= first < 0.1:
    sys.exit('SHOTGUN_banner.wav: the speakers differ, it is over 1.7 s, or the blast does not begin as the pieces spring up')
P
