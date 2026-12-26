#!/bin/bash
# make.sh : assets/banner/banner.bnr anew, from the layers there and the sound in banners/ (sound.sh makes that). BANNERTOOL=the program; needs python3 of at least 3.12
#
# Provenance: original.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); W=${WORK:-$(mktemp -d)}; export PYTHONDONTWRITEBYTECODE=1
[ -x "$W/venv/bin/python" ] || { python3 -m venv "$W/venv"; "$W/venv/bin/pip" install -q -r "$R/tools/banner/requirements.txt"; }
"$W/venv/bin/python" "$R/tools/banner/build.py" "$W/out" --preview
cp "$W/out/banner.cgfx" "$R/assets/banner/"
"${BANNERTOOL:-bannertool}" makebanner -ci "$R/assets/banner/banner.cgfx" -a "$R/banners/ALRIGHT2_banner.wav" -o "$R/assets/banner/banner.bnr"
echo "previews in $W/out"
