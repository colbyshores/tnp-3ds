#!/bin/sh
# engine_netudp_smoke.sh — engine-level smoke for the --netudp transport selector
# (engine_main.c parse + Engine_NetUseUdp in engine_subsystems.c).
#
# It drives the built tnp_engine binary and asserts the exit codes that define the
# contract:
#   * --netudp with a live-but-unreachable peer (127.0.0.1:9, no listener) boots,
#     runs its frames, and exits 0 — no peer and no packets are required.
#   * --netudp with a rejected peer falls back to the loopback and still exits 0.
#   * malformed --netudp arguments are a usage error (exit 2).
#   * the default (no --netudp) loopback path is unchanged and exits 0.
#
# The engine is headless-safe, so no display is needed. Build first (or let this
# script build it). Exits non-zero on the first unexpected result.
#
# Provenance: original.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
engine_dir=$(CDPATH= cd -- "$here/.." && pwd)
bin="$engine_dir/tnp_engine"

if [ ! -x "$bin" ]; then
    echo "smoke: building tnp_engine ..."
    ( cd "$engine_dir" && make >/dev/null 2>&1 ) || { echo "smoke: build failed"; exit 1; }
fi
[ -x "$bin" ] || { echo "smoke: $bin not found after build"; exit 1; }

fails=0
run() {
    # run <expected-exit> <description> <args...>
    want=$1; desc=$2; shift 2
    "$bin" "$@" >/tmp/kilo_netudp_smoke.log 2>&1
    got=$?
    if [ "$got" = "$want" ]; then
        echo "  ok    $desc (exit $got)"
    else
        echo "  FAIL  $desc (expected $want, got $got)"
        sed 's/^/        | /' /tmp/kilo_netudp_smoke.log
        fails=$((fails + 1))
    fi
}

# The required smoke: UDP selected, no peer, one frame, clean exit, and the log
# must prove the UDP path was actually selected (not a silent fallback).
"$bin" --netudp 0 127.0.0.1:9 --frames 1 >/tmp/kilo_netudp_smoke.log 2>&1
got=$?
if [ "$got" = "0" ] && grep -q "UDP transport selected" /tmp/kilo_netudp_smoke.log; then
    echo "  ok    --netudp 0 127.0.0.1:9 --frames 1 (no peer, UDP selected)"
else
    echo "  FAIL  --netudp selection (exit $got)"
    sed 's/^/        | /' /tmp/kilo_netudp_smoke.log
    fails=$((fails + 1))
fi
# Fallback: a peer the PAL seam rejects keeps the loopback and still exits 0.
run 0 "--netudp 0 not-an-ip:9 --frames 1 (fallback" --netudp 0 not-an-ip:9 --frames 1
# Malformed arguments are usage errors (exit 2).
run 2 "--netudp 99999 127.0.0.1:9 (bad local port)" --netudp 99999 127.0.0.1:9 --frames 1
run 2 "--netudp 0 127.0.0.1 (peer missing :port)" --netudp 0 127.0.0.1 --frames 1
run 2 "--netudp 0 (missing peer)" --netudp 0
# Default loopback path is untouched.
run 0 "default loopback --frames 1" --frames 1

if [ "$fails" -eq 0 ]; then
    echo "engine_netudp_smoke: PASS"
    exit 0
fi
echo "engine_netudp_smoke: $fails failure(s)"
exit 1
