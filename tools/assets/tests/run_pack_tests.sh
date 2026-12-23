#!/usr/bin/env bash
# tests/run_pack_tests.sh — `vpktool extract` and `pack` against names and links
# that lead out of the directory. All content is made up.
#
# Provenance: original.
set -u

B=${BUILD:-build}
V=${VPKTOOL:-$B/vpktool}
W=$(mktemp -d "${TMPDIR:-/tmp}/tnp-pack.XXXXXX")
trap 'rm -rf "$W"' EXIT
n=0
bad=0
ok() { n=$((n + 1)); if ! eval "$2"; then bad=$((bad + 1)); echo "  FAIL $1"; fi; }

# --- extract: every PWN entry must be refused, the rest must arrive.
mkdir -p "$W/box/out" "$W/box/outside"
"$B/test_author" --hostile "$W" || exit 2
echo keep >"$W/box/outside/file"
echo keep >"$W/box/outside/hard"
ln -s ../outside "$W/box/out/LINKDIR"
ln -s ../outside/file "$W/box/out/LINKFILE.TXT"
ln "$W/box/outside/hard" "$W/box/out/HARD.TXT"
echo old >"$W/box/out/OK.TXT"
"$V" extract "$W/hostile.vpk" "$W/box/out" >"$W/log" 2>&1
rc=$?
ok "a pack with bad names must give exit code 1, not $rc" '[ $rc -eq 1 ]'
ok "a PWN entry was written" '[ -z "$(find "$W" -name "*PWN*")" ]'
ok "something appeared outside" '[ "$(cd "$W/box/outside" && echo *)" = "file hard" ]'
ok "a file outside was changed" '[ "$(cat "$W/box/outside/file" "$W/box/outside/hard" | sort -u)" = keep ]'
ok "the good entry is missing" '[ "$(cat "$W/box/out/OK.TXT")" = "entry 0" ]'
ok "the nested entry is missing" '[ "$(cat "$W/box/out/SUB/DEEP/OK.TXT")" = "entry 14" ]'
ok "the first of two equal names must count" '[ "$(cat "$W/box/out/DUP.TXT")" = "entry 9" ]'
ok "a hard link must be replaced" '[ "$(cat "$W/box/out/HARD.TXT")" = "entry 13" ]'
ok "4 extracted, 11 failed: $(tail -1 "$W/log")" 'grep -q "extracted 4 entries .* 11 failed" "$W/log"'

# --- pack: links and special files stay out, and a loop ends.
mkdir -p "$W/src/a"
echo tex >"$W/src/a/t.txt"
echo up >"$W/src/Zed.txt"
echo low >"$W/src/_x.txt"
ln -s /etc/hostname "$W/src/link.txt"
ln -s .. "$W/src/a/up"
ln -s "$W/box/outside" "$W/src/dir"
mkfifo "$W/src/pipe"
"$V" pack "$W/src" "$W/good.vpk" >"$W/log" 2>&1
rc=$?
ok "pack with links failed: $(tail -1 "$W/log")" '[ $rc -eq 0 ]'
ok "wrong entries or order" '[ "$("$V" list "$W/good.vpk" 2>/dev/null | cut -d" " -f1 | tr "\n" " ")" = "A\\T.TXT ZED.TXT _X.TXT " ]'
ok "4 skipped things are named" '[ "$(grep -c "^skipped" "$W/log")" -eq 4 ]'
"$V" extract "$W/good.vpk" "$W/again/deep/er" >/dev/null 2>&1
rc=$?
ok "a good pack must extract" '[ $rc -eq 0 ] && [ "$(cat "$W/again/deep/er/A/T.TXT")" = tex ]'
mkdir -p "$W/loop/a"
echo bad >"$W/loop/a/t.tex"
ln -s .. "$W/loop/a/up"
ok "validate-dir followed a link" '[ "$("$V" validate-dir "$W/loop" 2>/dev/null | grep -c "t.tex")" -eq 1 ]'

# --- pack: names that cannot be told apart, or that cannot be stored.
try() {
    rm -f "$W/no.vpk"
    "$V" pack "$W/$1" "$W/no.vpk" >"$W/log" 2>&1
    rc=$?
    ok "$2 was packed" '[ $rc -ne 0 ] && [ ! -e "$W/no.vpk" ]'
    rm -rf "${W:?}/$1"
}
mkdir -p "$W/t"; echo 1 >"$W/t/dup"; echo 2 >"$W/t/DUP"
if [ "$(ls "$W/t" | wc -l)" -eq 2 ]; then try t "a pair that differs in case"; fi
mkdir -p "$W/t"; echo 1 >"$W/t/a\\..\\..\\pwned"; try t "a backslash name"
mkdir -p "$W/t"; echo 1 >"$W/t/c:x"; try t "a drive letter"
mkdir -p "$W/t"; echo 1 >"$W/t/x."; try t "a trailing dot"
mkdir -p "$W/t"; : >"$W/t/empty"; try t "an empty file"
mkdir -p "$W/t/a"; echo 1 >"$W/t/A"; echo 1 >"$W/t/a/b"; echo 1 >"$W/t/A.B"
if [ -f "$W/t/A" ]; then try t "a file named like a directory"; fi

echo "pack tests: $n checks, $bad failures"
[ $bad -eq 0 ]
