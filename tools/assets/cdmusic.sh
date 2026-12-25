#!/bin/bash
# cdmusic.sh <from> <to> : the CD's music for the 3DS, <to>/TrackNN.dsp, 32 kHz, one channel, in the sound chip's own format.
#   <from>: a folder with TrackNN.ogg, .flac, .wav or .mp3 (NN = the track's number on the disc, the first is 02), or the
#   .cue of a disc image whose .bin lies beside it. Needs ffmpeg, for an image bchunk as well. 45 MB for the 19 tracks.
#   Copy the result to sdmc:/3ds/tnp/Music. The user's own disc: nothing of it belongs into the repository.
#
# Provenance: original.
set -u
H=$(cd "$(dirname "$0")" && pwd); [ $# = 2 ] || { sed -n 2,6p "$0"; exit 2; }
from=$1; to=$2; mkdir -p "$to" || exit 1; make -s -C "$H" build/dspadpcm || exit 1
tmp=$(mktemp -d) || exit 1; trap 'rm -rf "$tmp"' EXIT
case "$from" in *.cue|*.CUE)
    command -v bchunk > /dev/null || { echo "bchunk is missing"; exit 1; }
    bin=$(sed -n 's/^ *FILE "\(.*\)".*/\1/p' "$from" | head -1); mkdir "$tmp/cd"
    bchunk -w "$(dirname "$from")/$bin" "$from" "$tmp/cd/Track" > "$tmp/log" || { cat "$tmp/log"; exit 1; }
    from=$tmp/cd;; esac
n=0; bad=0
for f in "$from"/[Tt]rack[0-9][0-9].*; do
    case "${f,,}" in *.ogg|*.flac|*.wav|*.mp3) ;; *) continue;; esac
    nn=$(basename "$f"); nn=${nn:5:2}; raw=$tmp/$nn.raw
    # half of each side, so that it cannot get higher; a little room for what the new rate adds
    if ffmpeg -v error -nostdin -y -i "$f" -af 'pan=mono|c0=0.5*c0+0.5*c1,volume=0.95,aresample=32000' -f s16le "$raw" &&
       "$H/build/dspadpcm" enc "$raw" 32000 "$to/Track$nn.dsp"; then n=$((n + 1)); else echo "failed: $f"; bad=$((bad + 1)); fi
    rm -f "$raw"
done
echo "$n tracks in $to"; [ $n -gt 0 ] && [ $bad = 0 ]
