#!/bin/bash
# play_refuses_test.sh PLAY.PY: which attempts play.py takes, with stand-ins for the bot
# Provenance: original.
p=$(readlink -f "$1"); d=$(mktemp -d "${TMPDIR:-/tmp}/refuse.XXXXXX"); cd "$d" || exit 2; echo "end" > X.plan; bad=0
try() {  # NAME WANT(0 taken, 1 refused) BODY
    printf '#!/bin/bash\nwhile [ $# -gt 0 ]; do [ "$1" = --record ] && k=$2; shift; done\nprintf "1 down e\\n2 up e\\n" > "$k"\necho "BOT f9 MAP step 1 (line 2 end) hp=700 pos=0,0,0 yaw=0: PLAN DONE"\n%s\n' "$3" > bot; chmod +x bot
    out=$(python3 "$p" --bot ./bot --vpk x --out "o_$1" --seeds 1 --jobs 1 --timeout 2 X.plan 2>&1); rc=$?
    if [ $rc = "$2" ] && { [ "$2" = 0 ] || [ ! -e "o_$1/route.keys" ]; }; then r=ok; else r=WRONG; bad=1; fi
    echo "$r $1: rc $rc: $(echo "$out" | head -1)"
}
try good     0 'echo "SCRIPTS: live=1 faults=0"'
try faults   1 'echo "SCRIPTS: live=1 faults=7"'
try noline   1 ':'
try earlier0 1 'echo "x faults=0"; echo "SCRIPTS: live=1 faults=2"'
try timeout  1 'echo "SCRIPTS: live=1 faults=0"; exec sleep 20'
try crash    1 'echo "SCRIPTS: live=1 faults=0"; kill -SEGV $$'
try rc3      1 'echo "SCRIPTS: live=1 faults=0"; exit 3'
rm -r "$d"; exit $bad
