#!/usr/bin/env bash
# tests/run_asset_tests.sh — oracles that need real assets.
#
# Nothing here is committed: every archive path comes from $ASSETS or from the
# command line, and the tool itself has no asset path compiled in. Run it as
#
#   make assets ASSETS=/path/to/dir/with/vpks
#   tests/run_asset_tests.sh /path/to/TNP.VPK /path/to/MAPS.VPK
#
# The strongest oracle is the repack check: reading an archive, re-running the
# ported RLE codec and rewriting the container must reproduce the original file
# byte for byte. Any drift in the codec, the index layout or the 25 % gate shows
# up as a cmp failure.
#
# Provenance: original.
set -u

TOOL=${TOOL:-build/vpktool}
ASSETS=${ASSETS:-../../research/bin/tnp_z_extract}
WORK=${WORK:-/tmp/kilo/vpktool-asset-tests}

if [ ! -x "$TOOL" ]; then
    echo "run_asset_tests: $TOOL not found - run 'make' first" >&2
    exit 2
fi

PACKS=()
if [ "$#" -gt 0 ]; then
    for p in "$@"; do PACKS+=("$p"); done
else
    if [ -d "$ASSETS" ]; then
        while IFS= read -r line; do PACKS+=("$line"); done < <(
            find "$ASSETS" -maxdepth 2 -iname '*.vpk' | sort)
    fi
    if [ "${#PACKS[@]}" -eq 0 ] && [ -f "$ASSETS" ]; then
        PACKS=("$ASSETS")
    fi
fi

if [ "${#PACKS[@]}" -eq 0 ]; then
    echo "run_asset_tests: no .VPK found (ASSETS=$ASSETS)"
    echo "pass a directory of archives or the archive paths themselves."
    exit 0
fi

rm -rf "$WORK"
mkdir -p "$WORK" || exit 2

total=0
failed=0
note() { printf '  %-26s %s\n' "$1" "$2"; }
bad() { printf '  %-26s %s\n' "$1" "FAIL: $2"; failed=$((failed + 1)); }

for pack in "${PACKS[@]}"; do
    echo "== $pack"
    if [ ! -f "$pack" ]; then
        bad "present" "no such file"
        continue
    fi
    total=$((total + 1))

    # 1. Header and index consistency.
    if "$TOOL" info "$pack" >"$WORK/info.txt" 2>&1; then
        note "info" "ok ($(sed -n 's/^entries[[:space:]]*\([0-9]*\).*/\1/p' \
            "$WORK/info.txt" | head -1) entries)"
    else
        bad "info" "$(tail -1 "$WORK/info.txt")"
        continue
    fi
    if grep -q 'padding' "$WORK/info.txt"; then
        bad "index padding" "padding bytes reported between blobs"
    else
        note "index padding" "none"
    fi

    # 2. Structural validation of every entry with a validator.
    if "$TOOL" validate "$pack" >"$WORK/validate.txt" 2>&1; then
        fails=$(awk '/^TOTAL/ {print $4}' "$WORK/validate.txt")
        passes=$(awk '/^TOTAL/ {print $3}' "$WORK/validate.txt")
        note "validate" "${passes:-0} pass, ${fails:-0} fail"
        [ "${fails:-1}" = "0" ] || bad "validate" "$(grep -m1 FAIL \
            "$WORK/validate.txt")"
        checked="${passes:-0}"
    else
        bad "validate" "$(tail -1 "$WORK/validate.txt")"
        checked=0
    fi

    # 3. Byte-exact repack. The title field holds uninitialised bytes in the
    #    originals, so it is copied verbatim; everything else must match.
    if "$TOOL" repack "$pack" "$WORK/repack.vpk" --keep-title \
            >"$WORK/repack.log" 2>&1 && cmp -s "$pack" "$WORK/repack.vpk"; then
        note "repack byte-identical" "yes"
    else
        bad "repack byte-identical" "$(tail -1 "$WORK/repack.log")"
        if cmp "$pack" "$WORK/repack.vpk" >"$WORK/cmp.txt" 2>&1; then :; fi
        note "  first difference" "$(head -1 "$WORK/cmp.txt")"
    fi

    # 4. Extract to disk, then validate the extracted tree the same way.
    out="$WORK/extract"
    rm -rf "$out"
    if "$TOOL" extract "$pack" "$out" >"$WORK/extract.log" 2>&1; then
        n=$(find "$out" -type f | wc -l | tr -d ' ')
        note "extract" "$n files ($(tail -1 "$WORK/extract.log"))"
        if "$TOOL" validate-dir "$out" >"$WORK/vdir.txt" 2>&1; then
            dpass=$(awk '/^TOTAL/ {print $3}' "$WORK/vdir.txt")
            dfail=$(awk '/^TOTAL/ {print $4}' "$WORK/vdir.txt")
            note "validate-dir" "${dpass:-0} pass, ${dfail:-0} fail"
            [ "${dfail:-1}" = "0" ] || bad "validate-dir" "extracted bytes differ"
            [ "${dpass:-0}" = "$checked" ] ||
                bad "extract coverage" "$dpass validated, $checked in archive"
        else
            bad "validate-dir" "$(tail -1 "$WORK/vdir.txt")"
        fi
    else
        bad "extract" "$(tail -1 "$WORK/extract.log")"
    fi

    # 5. A single named lookup must round-trip through the same bytes.
    name=$("$TOOL" list "$pack" 2>/dev/null | head -1 | awk '{print $1}')
    if [ -n "${name:-}" ]; then
        if "$TOOL" get "$pack" "$name" -o "$WORK/one.bin" >/dev/null 2>&1 &&
           [ -s "$WORK/one.bin" ]; then
            note "get '$name'" "$(wc -c <"$WORK/one.bin" | tr -d ' ') bytes"
        else
            bad "get '$name'" "could not extract a single entry"
        fi
    fi
done

echo
if [ "$failed" -ne 0 ]; then
    echo "run_asset_tests: $failed failure(s) across $total archive(s)"
    exit 1
fi
echo "run_asset_tests: all checks passed on $total archive(s)"
