#!/bin/bash
# run_tests.sh [-j N] [-k REGEX] [WORKDIR] : build and run every test suite on a copy of src/ and tools/.
#
# Provenance: original.
# Nothing is written into the source tree. PACKS (default TC/) holds TNP.VPK, MAPS.VPK and
# optionally DEMO1.DEM; without the packs the suites that need them are reported as "skip".
# The run fails when a suite fails, when a suite that should test something reports
# nothing, and when a tests/Makefile* exists that the list below does not name.
R=$(cd "$(dirname "$0")/.." && pwd); J=4; K=.
while getopts j:k: o; do case $o in j) J=$OPTARG;; k) K=$OPTARG;; *) exit 2;; esac; done
shift $((OPTIND - 1))
W=${1:-$(mktemp -d)}; mkdir -p "$W/log" "$W/save"; W=$(cd "$W" && pwd)
P=$(cd "${PACKS:-$R/TC}" 2>/dev/null && pwd); T=$P/TNP.VPK; M=$P/MAPS.VPK; [ -f "$T" ] && [ -f "$M" ] || P=
A=; for d in "$P/TNP/AVIS" "$P/AVIS"; do [ -n "$P" ] && [ -d "$d" ] && A=$d; done    # the movies, compared with ffmpeg if there is one
rsync -a --delete --exclude build --exclude '*.o' --exclude '*.d' --exclude '*.a' --exclude tnp_engine "$R/src" "$R/tools" "$W/" || exit 1
CF='-std=c11 -Wall -Wextra -Wno-unused-parameter -O2 -g -MMD -MP -I. -I../pal'
SDL=$(pkg-config --libs sdl2 SDL2_mixer 2>/dev/null)
{ make -s -C "$W/src/pal" -j$J && make -s -C "$W/src/asset" -j$J && make -s -C "$W/src/engine" -j$J CPPFLAGS="$CF" all libengine.a &&
  make -s -C "$W/tools/assets" -j$J; } > "$W/log/build.log" 2>&1 || { echo "BAD build"; grep -E "error|undefined" "$W/log/build.log" | head; exit 1; }
RCC=$R/research/sources/rtsource/rcc-freeze; E=$W/src/engine; ENG="$W/src/engine/tnp_engine"
LINK="cc $CF -I$E -I$W/src/pal -I$W/src/asset $(for d in render resource zone map tex render/view render/world render/project; do printf -- "-I$E/$d "; done)-I$W/src/third_party/enet/include"; LIBS="$E/libengine.a $W/src/asset/libasset.a $W/src/pal/libpal.a $SDL -lm"
# name | needs packs (p), a recording (d), two (D), movies (m), ffmpeg (f) | command, run in src/engine
cat > "$W/list" <<L
anim||make -s -C anim/tests check VPK=$T
audio|p|make -s -C audio/tests test VPK=$T
camera||make -s -C camera/tests check
clactors||make -s -C clactors/tests test
console||make -s -C console/tests test && make -s -C console/tests -f Makefile.ui test
entity|p|make -s -C entity/tests check VPK=$M
hud|p|make -s -C hud/tests check VPK=$T
input||make -s -C input/tests test
map|p|make -s -C map/tests check VPK=$M
menu||make -s -C menu/tests test
net||make -s -C net/tests test
net-link||$LINK -D_DEFAULT_SOURCE net/tests/net_link_selftest.c $LIBS -o $W/netlink && $W/netlink
net-state|p|$LINK net/tests/net_state_selftest.c $LIBS -o $W/netstate && mkdir -p $W/save11 && cd $W/save11 && set -o pipefail && $W/netstate $T $M $(ls "$P"/DEMO?.DEM 2>/dev/null | tr '\n' ' ') 2>&1 | grep -av '^INFO'
pcode-values||make -s -C pcode/tests check RCCDIR=$RCC
pcode-object||make -s -C pcode/tests -f Makefile.object check RCCDIR=$RCC
pcode-prims||make -s -C pcode/tests -f Makefile.prims check RCCDIR=$RCC
pcode-vm||make -s -C pcode/tests -f Makefile.vm check RCCDIR=$RCC
pcode-real|p|make -s -C pcode/tests -f Makefile.prims_realtest all && make -s -C pcode/tests -f Makefile.prims_probe all && cd pcode/tests && ./prims_realtest $M $T 'MAPS\\COMPANY.VBM'
physics|p|make -s -C physics/tests check VPK=$M
munge||make -s -C render/munge/tests check VPK=$T
project||make -s -C render/project/tests check
sprite|p|make -s -C render/sprite/tests check VPK=$T
render||make -s -C render/tests check
view||make -s -C render/view/tests check
gpu-light|p|$LINK gpu/tests/gpu_light_selftest.c $LIBS -o $W/gpul && $W/gpul $T $M
gpu-pack||$LINK gpu/tests/gpu_pack_selftest.c $LIBS -o $W/gpupack && $W/gpupack $W/t.pak
gpu-scene|p|$LINK gpu/tests/gpu_scene_selftest.c $LIBS -o $W/gpus && $W/gpus $T $M
gpu-scene-two|p|$LINK -D_DEFAULT_SOURCE -DPAL_JOBS_PTHREAD gpu/tests/gpu_scene_selftest.c ../pal/common/jobs.c $LIBS -lpthread -o $W/gpus2 && $W/gpus2 $T $M
render-world|p|make -s -C render/world/tests check VPK=$M
resource|p|make -s -C resource/tests check VPK=$T VPKTOOL=$W/tools/assets/build/vpktool
scene|p|make -s -C scene/tests realtest animtest sinktest MAPS=$M TNP=$T
scene-demo|d|make -s -C scene/tests demotest MAPS=$M TNP=$T DEMO=$P/DEMO1.DEM
tex|p|make -s -C tex/tests check VPK=$T
text|p|make -s -C text/tests test VPK=$T
trace||make -s -C trace/tests run
world||make -s -C world/tests -f Makefile.world check RCCDIR=$RCC
zone||make -s -C zone test
pal||make -s -C ../pal check
asset||make -s -C ../asset test
music|p|cc -std=c11 -O1 ../pal/tests/mds_selftest.c ../pal/common/mds_synth.c -o $W/mds && $W/mds
avi||cc $CF -g -fsanitize=address,undefined ../pal/tests/avi_selftest.c ../pal/common/avi.c ../pal/common/avi_play.c ../pal/common/moflex.c ../third_party/mobiclip/mobiclip.c -o $W/avi && $W/avi
moflex|f|python3 -I ../pal/tests/moflex_ffmpeg.py $W $W/moflex
avi-ffmpeg|m|cc $CF ../pal/tests/avi_dump.c ../pal/common/avi.c -o $W/avi_dump && python3 -I ../pal/tests/avi_ffmpeg.py $W/avi_dump $A
levels|p|$LINK tests/engine_level_selftest.c $LIBS -o $W/level && cd $W/save && $W/level $T $M
net-match|p|python3 -I tests/engine_net_match.py $ENG $T $M $W/netmatch
net-both|p|$LINK -D_DEFAULT_SOURCE -Wl,--wrap=NetLink_Send,--wrap=PAL_Time_Seconds tests/engine_net_selftest.c $LIBS -o $W/netboth && mkdir -p $W/save12 && cd $W/save12 && set -o pipefail && $W/netboth $T $M 2>&1 | grep -av 'INFO: '
netgame|p|$LINK tests/engine_netgame_selftest.c $LIBS -o $W/netgame && mkdir -p $W/save10 && cd $W/save10 && set -o pipefail && $W/netgame $T $M 2>&1 | grep -av 'INFO: '
update||$LINK -Wl,--wrap=PAL_Update -Wl,--wrap=PAL_UpdateCheck -Wl,--wrap=PAL_UpdateInstall -Wl,--wrap=PAL_UpdateCancel -Wl,--wrap=PAL_UpdateRestart -Wl,--wrap=PAL_UpdateDrop -Wl,--wrap=PAL_UpdateButtons -Wl,--wrap=PAL_Time_Seconds -Wl,--wrap=Engine_RequestQuit -Wl,--wrap=EnginePlayers_MusicPause -Wl,--wrap=Engine_FlicTitle -Wl,--wrap=Engine_FlicDemoLoop -Wl,--wrap=EngineLevel_InGame tests/engine_update_selftest.c $LIBS -o $W/update && $W/update
flics|p|$LINK -Wl,--wrap=PAL_Video_SetPalette tests/engine_flic_selftest.c $LIBS -o $W/flics && mkdir -p $W/save5 && cd $W/save5 && set -o pipefail && $W/flics $T $M 2>&1 | grep -av 'INFO: frame'
demo-loop|D|$LINK tests/engine_demo_selftest.c $LIBS -o $W/dloop && mkdir -p $W/save6 && cd $W/save6 && set -o pipefail && $W/dloop $T $M $P 2>&1 | grep -av 'INFO: frame'
frame|p|$LINK -Wl,--wrap=PAL_Time_Seconds,--wrap=Scene_SetAnimTime,--wrap=PAL_Video_GetFramebuffer tests/engine_frame_selftest.c $LIBS -o $W/framet && mkdir -p $W/save7 && cd $W/save7 && set -o pipefail && $W/framet $T $M 2>&1 | grep -av 'INFO: frame'
twocores|p|$LINK -D_DEFAULT_SOURCE -DPAL_JOBS_PTHREAD -Wl,--wrap=PAL_Video_GetFramebuffer,--wrap=Scene_RowBand,--wrap=PAL_Video_Update,--wrap=PAL_Video_UpdateAfter tests/engine_twocores_selftest.c ../pal/common/jobs.c $LIBS -lpthread -o $W/twocores && mkdir -p $W/save9 && cd $W/save9 && set -o pipefail && $W/twocores $T $M 2>&1 | grep -av 'INFO: '
parity||make -s -C $W/tools/parity selftest
saves|p|$LINK save/tests/save_selftest.c $LIBS -o $W/savet && mkdir -p $W/save2 && cd $W/save2 && $W/savet $T $M 100
settings|p|$LINK input/tests/settings_selftest.c $LIBS -o $W/settings && mkdir -p $W/save4 && cd $W/save4 && set -o pipefail && $W/settings $T $M 2>&1 | grep -av 'INFO: frame'
second|p|$LINK $(for f in PAL_Video_SecondScreen PAL_Video_PresentSecond PAL_Input_Touch PAL_Input_Gamepad PAL_Input_SetMouseHandler PAL_Time_Seconds PAL_FS_Flush Engine_FlicFrame EngineLevel_State PAL_Input_KeyboardOpen PAL_Input_KeyboardDone PAL_Video_Away PAL_Video_Update PAL_Video_GetFramebuffer; do printf -- '-Wl,--wrap=%s ' $f; done)tests/engine_second_selftest.c $LIBS -o $W/second && mkdir -p $W/save8 && cd $W/save8 && set -o pipefail && { $W/second $T $M nosize && $W/second $T $M; } 2>&1 | grep -av 'INFO: frame'
save-resume|p|python3 -I save/tests/save_resume.py $ENG $T $M $W/save3 COMPANY PRISON
tools|p|make -s -C $W/tools/assets test
bot-accepts||bash $W/tools/playthrough/tests/play_refuses_test.sh $W/tools/playthrough/play.py && echo "7 checks: OK"
bot-gap|p|$LINK -I$W/tools/playthrough -DNAVC='"nav.c"' $W/tools/playthrough/tests/nav_gap_test.c $LIBS -o $W/gap && $W/gap $T $M && echo "every place as the solid angle says: OK"
terminal|p|bash $W/tools/playthrough/tests/terminal_test.sh $ENG $T $M $W/terminal
boundary||make -s boundary CPPFLAGS="$CF"
provenance||python3 -I $R/tools/provenance_check.py > /dev/null && echo "every file has a statement: OK"
L
mkdir -p "$W/save3"
one() { IFS='|' read -r n need cmd <<<"$1"; l=$W/log/$n.log
  if { [ "$need" = p ] && [ -z "$P" ]; } || { [ "$need" = d ] && [ ! -f "$P/DEMO1.DEM" ]; } ||
     { [ "$need" = D ] && [ ! -f "$P/DEMO2.DEM" ]; } ||
     { [ "$need" = f ] && ! command -v ffmpeg > /dev/null; } ||
     { [ "$need" = m ] && { [ -z "$A" ] || ! command -v ffmpeg > /dev/null; }; }; then echo "skip $n (no game data)"; return; fi
  ( cd "$E" && export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy && eval "timeout -k 5 170 bash -c '${cmd//\'/\'\\\'\'}'" ) > "$l" 2>&1; rc=$?
  s=$(grep -aE '[0-9]+ (checks|failure|passed|differ)|checks passed|PASS|FAIL|OK|[0-9]+/[0-9]+|untextured|^wrote|no unregistered' "$l" | tail -1 | cut -c1-90)
  if [ $rc = 0 ] && { [ -z "$s" ] || grep -qaE '(^| )0/0 ' "$l"; }; then echo "BAD  $n: passed without testing anything"; else [ $rc = 0 ] && echo "ok   $n: $s" || echo "BAD  $n (rc=$rc): $s"; fi; }
export -f one; export W E P R A
grep -E "^[^|]*($K)" "$W/list" | tr '\n' '\0' | xargs -0 -P $J -I{} bash -c 'one "$0"' {} | sort -k2 | tee "$W/result"
# a suite nobody listed is a hole
for m in $(cd "$E" && find . -path '*tests/Makefile*' | sed 's#^\./##'); do d=${m%/Makefile*}; grep -q -- "-C $d" "$W/list" || echo "BAD  $m is not in the list of run_tests.sh"; done | tee -a "$W/result"
echo "$(grep -c '^ok' "$W/result") ok, $(grep -c '^BAD' "$W/result") bad, $(grep -c '^skip' "$W/result") skipped; logs in $W/log"
! grep -q '^BAD' "$W/result"
