#!/bin/bash
# packs.sh OUT GAME [3ds|pc] : the texture packs, from the pictures in assets/hd and your copy of the game (a directory with TNP.VPK)
#
# OUT/HD_3ds.pak, sizes up to 512 with the tone the 3DS's chip cannot do; OUT/HD_pc.pak, up to 1024; OUT/Original_3ds.pak, the game's own
# textures in the 3DS chip's format. Beside the game's own packs they are called Textures/HD.pak and Textures/Original.pak. Made again only
# when a picture or a tool is newer. Needs python3 with numpy and Pillow, a C compiler, and
# tex3ds (devkitPro), which encodes for both: the PC's cards read the same kind (gpu_pack.c). No graphics card.
#
# Provenance: original.
set -e
H=$(cd "$(dirname "$0")" && pwd); R=$(cd "$H/../.." && pwd); mkdir -p "$1"; O=$(cd "$1" && pwd); G=$2
command -v python3 > /dev/null && python3 -c 'import numpy, PIL' 2> /dev/null && [ -x /opt/devkitpro/tools/bin/tex3ds ] || { echo "textures: python3 with numpy and Pillow, or tex3ds, is missing; left out"; exit 0; }
[ -f "$G/TNP.VPK" ] || { echo "textures: no TNP.VPK in $G, left out"; exit 0; }
export TNP_HD=$O/hd
if [ ! -f "$TNP_HD/art/ready" ] || [ "$G/TNP.VPK" -nt "$TNP_HD/art/ready" ]; then
  mkdir -p "$TNP_HD/art" "$TNP_HD/tools"
  mkdir -p "$TNP_HD/src" && rsync -a --exclude build "$R/tools/assets" "$TNP_HD/tools/" && rsync -a --exclude '*.[oad]' "$R/src/asset" "$TNP_HD/src/"
  make -s -C "$TNP_HD/tools/assets" build/vpktool
  for e in TEX PAL TXT; do "$TNP_HD/tools/assets/build/vpktool" extract "$G/TNP.VPK" "$TNP_HD/art" -e $e > /dev/null; done
  touch "$TNP_HD/art/ready"
fi
one() {        # name, options
  if [ -f "$O/$1" ] && [ -z "$(find "$R/assets/hd" "$H" -name '*.webp' -newer "$O/$1" -o -name '*.py' -newer "$O/$1" | head -1)" ]; then echo "textures: $1 is up to date"; return; fi
  python3 "$H/pack.py" "$O/$1" --from "$R/assets/hd" $2
}
[ "$3" = pc ] || one HD_3ds.pak "--top 512 --rest --tone --quality medium"
[ "$3" = pc ] || one Original_3ds.pak "--original --tone --quality high"
[ "$3" = 3ds ] || one HD_pc.pak "--top 1024 --quality medium"
