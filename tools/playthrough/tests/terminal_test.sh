#!/bin/bash
# terminal_test.sh ENGINE TNP.VPK MAPS.VPK DIR : the locked terminal in COMPANY's library (src/engine/engine_rules.c), used every
# 2.7 seconds by a scripted player. By the original's rules the fourth use calls the guards. By the remastered ones a use
# does not count while the warning stands (5 s), so the same keys take seven presses for that, and a rule that is changed counts from
# the next level on.
#
# Provenance: original.
set -e
E=$(realpath "$1"); T=$(realpath "$2"); M=$(realpath "$3"); mkdir -p "$4"; cd "$4"
n=0 bad=0
is() { n=$((n + 1)); [ "$2" = "$3" ] || { bad=$((bad + 1)); echo "FAIL $1: $2, not $3"; }; }
keys() {    # NAME FIRST-FRAME COMMANDS... : stand before the terminal, press Use seven times
	local name=$1 at=$2 i; shift 2
	{ printf '%s\n' "$@"; echo "$at warp 1155 1938 -1088 32"; for i in 1 2 3 4 5 6 7; do echo "$((at + 80 * i)) tap e"; done; } > "$name.txt"
	timeout 150 "$E" --vpk "$T" --vpk "$M" --map 'MAPS\COMPANY.VBM' --no-intro --script "$name.txt" --frames $((at + 700)) > "$name.log" 2>&1
}
uses() { grep -ac "RULES: the library's terminal, use" "$1.log" || true; }
keys off 10
is "off: nobody looks" "$(uses off)" 0
keys late 10 "5 cmd remastered_rules 1"
is "switched on in a level: not in this one" "$(uses late)" 0
keys on 40 "5 cmd remastered_rules 1" "8 cmd reload"
is "on: every other press counts" "$(uses on)" 4
is "and the fourth is the last" "$(grep -a "terminal, use" on.log | tail -1 | grep -o '[0-9]*$')" 4
is "no fault" "$(grep -ac 'faults=0' on.log)" 1
[ $bad = 0 ] && echo "$n checks: OK"
[ $bad = 0 ]
