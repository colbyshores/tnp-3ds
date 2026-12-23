#!/bin/sh
# check_vs_vpktool.sh — prove the engine's RES subsystem agrees with the
# independent slice-1 oracle.
#
#   VPK=/path/to/TNP.VPK ./check_vs_vpktool.sh [name ...]
#   ./check_vs_vpktool.sh /path/to/TNP.VPK [name ...]
#
# For every name: mount + load through Resource_LoadFile (PAL I/O, PAL memory,
# libasset codec), then extract the same entry with `vpktool get` and `cmp` the
# two byte streams. A mismatch is a real divergence in lookup, the container
# index, or the sentinel-RLE decoder — not a formatting difference.
#
# The default name set covers both branches of the reader: stored entries and
# RLE entries, a .SEQ, a .RPC, a .TEX and a .SFD. Override with NAMES="...".
#
# Provenance: original.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$here" || exit 1

# Treat $1 as the pack path only when it is an existing file; otherwise leave
# VPK from the environment and treat positionals as entry names (audit D7: the
# old 'VPK=$1' overwrote an env VPK with the first entry name).
if [ -n "${1:-}" ] && [ -f "$1" ]; then
    VPK=$1
    shift
fi
VPK=${VPK:-}
VPKTOOL=${VPKTOOL:-../../../../tools/assets/build/vpktool}
NAMES=${*:-${NAMES:-ANIMS.SEQ DEFAULT.RPC DEFAULT.TEX CONSOLE.SFD TEXTURES\\ACID01.TEX}}

if [ -z "$VPK" ]; then
    echo "usage: VPK=/path/to/TNP.VPK $0 [name ...]" >&2
    exit 2
fi
if [ ! -f "$VPK" ]; then
    echo "pack not found: $VPK" >&2
    exit 2
fi
if [ ! -x "$VPKTOOL" ]; then
    echo "oracle not built: $VPKTOOL (run: make -C tools/assets)" >&2
    exit 2
fi
if [ ! -x ./resource_selftest ]; then
    echo "selftest not built: run make here first" >&2
    exit 2
fi

work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT INT TERM

echo "== engine RES subsystem (mount + load) against $VPK"
./resource_selftest "$VPK" "$work" $NAMES || {
    echo "SELFTEST FAILED"
    exit 1
}

echo
echo "== byte comparison against $VPKTOOL get"
fails=0
count=0
for name in $NAMES; do
    count=$((count + 1))
    san=$(printf '%s' "$name" | tr '/\\' '__')
    if ! "$VPKTOOL" get "$VPK" "$name" -o "$work/oracle.bin" 2>/dev/null; then
        echo "  FAIL $name — oracle could not extract it"
        fails=$((fails + 1))
        continue
    fi
    if [ ! -f "$work/$san.bin" ]; then
        echo "  FAIL $name — engine produced no dump"
        fails=$((fails + 1))
        continue
    fi
    esize=$(wc -c < "$work/$san.bin" | tr -d ' ')
    osize=$(wc -c < "$work/oracle.bin" | tr -d ' ')
    if cmp -s "$work/$san.bin" "$work/oracle.bin"; then
        echo "  PASS $name — $esize bytes, byte-identical to vpktool"
    else
        echo "  FAIL $name — engine $esize bytes vs oracle $osize bytes, bytes differ"
        fails=$((fails + 1))
    fi
done

echo
if [ "$fails" -eq 0 ]; then
    echo "RESULT: $count/$count entries byte-identical between the engine RES subsystem and vpktool"
    exit 0
fi
echo "RESULT: $fails of $count entries differ"
exit 1
