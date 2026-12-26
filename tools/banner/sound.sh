#!/bin/sh
# sound.sh ALRIGHT2.WAV : banners/ALRIGHT2_banner.wav, a new file, from the game's SOUNDS\ALRIGHT2.WAV: silence, then "Alright!" once as the last pieces slide in (1.15 to 1.65 s, build.py: STAGE); the loud half falls where they stop.
# Provenance: original.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
# Mono to the very end: adelay holds back only the first channel of a stereo sound, and the other speaker then says it at once.
[ "$(basename "$1")" != ALRIGHT2_banner.wav ] || { echo "give the game's own sound, not the one made from it"; exit 1; }
mkdir -p "$R/banners"
ffmpeg -v error -y -i "$1" -af "atrim=0.05:1,asetpts=PTS-STARTPTS,aresample=22050,afade=t=out:st=0.87:d=0.08,adelay=1350,volume=0.707,pan=stereo|c0=c0|c1=c0" \
    -c:a pcm_s16le -fflags +bitexact "$R/banners/ALRIGHT2_banner.wav"
python3 -I - "$R/banners/ALRIGHT2_banner.wav" <<'P'
import array, sys, wave
w = wave.open(sys.argv[1])
a = array.array('h', w.readframes(w.getnframes()))
left, right = a[::2], a[1::2]
first = next(i for i, v in enumerate(left) if abs(v) > 300) / w.getframerate()
long = w.getnframes() / w.getframerate()
print('ALRIGHT2_banner.wav: %.2f s long, the voice from %.2f s, peak %d' % (long, first, max(map(abs, a))))
if left != right or w.getnchannels() != 2 or long > 3 or not 1.15 < first < 1.65:
    sys.exit('ALRIGHT2_banner.wav: the speakers differ, it is over 3 s, or the voice does not begin while the last pieces slide in')
P
