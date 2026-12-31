#!/bin/bash
# release.sh : publish the build at src/pal/n3ds/VERSION, as docs/PORT-3DS.md has it. Needs makerom, the ia CLI (pip install internetarchive)
# with keys in ~/.internetarchive, and gh. ITEM=the archive.org item, default tnp-3ds.
#
# What goes out is the complete tnp.cia of `make cia`, with the game's files in it (AGENTS.md, "3DS build and release policy"): the
# installed game updates itself from there, and a complete one does not take a file without them. The script refuses such a file.
#
# Provenance: original.
set -e
R=$(cd "$(dirname "$0")/.." && pwd)
ITEM=${ITEM:-tnp-3ds}
cd "$R/src/pal/n3ds"

V=$(cat VERSION)
command -v ia >/dev/null || { echo "release: no ia on the PATH: pip install internetarchive"; exit 1; }
[ -f ~/.config/internetarchive/ia.ini ] || { echo "release: no ~/.config/internetarchive/ia.ini with your archive.org access and secret keys"; exit 1; }

make cia
CIA=build/tnp.cia

python3 version.py --check "$CIA"
python3 - "$CIA" build/romfs/TNP.VPK build/romfs/MAPS.VPK <<'EOF' || exit 1
import mmap, os, sys
cia, packs = sys.argv[1], sys.argv[2:]
with open(cia, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as whole:
    for pack in packs:      # nothing in the .cia is packed or encrypted (app.rsf), so a file in it can be found as it is
        with open(pack, "rb") as p:
            data = p.read()
        if whole.find(data) < 0:
            sys.exit(f"release: {cia} has no {os.path.basename(pack)} in it, not published")
print(f"{cia}: the game's files are in it")
EOF

ia upload "$ITEM" "$CIA" --remote-name=tnp.cia
ia metadata "$ITEM" --modify version:"$V"

echo "released $V: https://archive.org/details/$ITEM"
