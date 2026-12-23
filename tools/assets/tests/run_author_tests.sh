#!/usr/bin/env bash
# tests/run_author_tests.sh — make new content with every tool, pack it, and
# load the pack with the engine's own readers. All inputs are made up by
# test_author --fixtures; no game file is read.
#
# Provenance: original.
set -eu

B=${BUILD:-build}
W=$(mktemp -d "${TMPDIR:-/tmp}/tnp-author.XXXXXX")
trap 'rm -rf "$W"' EXIT
A=$B/assettool
P="$W/pack"

"$B/test_author" --fixtures "$W"
mkdir -p "$P/textures" "$P/sprites" "$P/music" "$P/maps"
"$A" mipgen "$W/brick.bmp" "$P/textures/brick.tex"
"$A" mipgen -p "$W/game.pal" "$W/sky.tga" "$P/textures/sky.tex"
"$A" sprclip -p "$W/game.pal" "$W/ball.txt" "$P/sprites/ball.sfd"
"$A" txt2seq "$W/anims.txt" "$P/anims.seq"
"$A" mid2strm "$W/tune.mid" "$P/music/tune.mds"
"$A" bsp "$W/yard.ra1" "$W/yard.ra2"
"$A" facify -i "$W/yard.ra2" "$W/yard.ra3"
"$A" bspbin "$W/yard.ra3" "$P/maps/yard.vbm"

# Out again and back in must give the same file.
"$A" tex2img -p "$W/game.pal" "$P/textures/brick.tex" "$W/again.pcx"
"$A" mipgen "$W/again.pcx" "$W/again.tex" >/dev/null
cmp "$W/again.tex" "$P/textures/brick.tex"
"$A" sfd2img -p "$W/game.pal" "$P/sprites/ball.sfd" "$W/sheet.bmp" "$W/sheet.txt"
"$A" sprclip -p "$W/game.pal" "$W/sheet.txt" "$W/again.sfd" >/dev/null
cmp "$W/again.sfd" "$P/sprites/ball.sfd"
"$A" seq2txt "$P/anims.seq" "$W/again.txt"
"$A" txt2seq "$W/again.txt" "$W/again.seq"
cmp "$W/again.seq" "$P/anims.seq"
"$A" strm2mid "$P/music/tune.mds" "$W/again.mid"
"$A" mid2strm "$W/again.mid" "$W/again.mds" >/dev/null
cmp "$W/again.mds" "$P/music/tune.mds"
# A level through its text form, and all steps in one call.
"$A" vbm2ra3 "$P/maps/yard.vbm" "$W/again.ra3"
"$A" bspbin "$W/again.ra3" "$W/again.vbm" >/dev/null
cmp "$W/again.vbm" "$P/maps/yard.vbm"
"$A" level -i "$W/yard.ra1" "$W/again.vbm" >/dev/null
cmp "$W/again.vbm" "$P/maps/yard.vbm"

"$B/vpktool" pack "$P" "$W/new.vpk"
"$B/vpktool" validate "$W/new.vpk" | grep TOTAL
"$B/engine_check" "$W/new.vpk"
echo "run_author_tests: all passed"
