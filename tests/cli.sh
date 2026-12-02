#!/bin/sh
# Command-line behaviour of the host build: exit codes and output modes.
set -u
B=./build/blockmap
fail=0
check() { # description, expected status, actual status
    if [ "$2" != "$3" ]; then echo "FAIL $1: expected exit $2, got $3"; fail=1; fi
}
$B -f tests/snapshots/clean.snap >/dev/null;      check "clean system" 0 $?
$B -f tests/snapshots/deadlock2.snap >/dev/null;  check "deadlock" 1 $?
$B -f tests/snapshots/inversion.snap >/dev/null;  check "inversion" 1 $?
$B -f /nonexistent 2>/dev/null;                   check "missing file" 2 $?
$B 2>/dev/null;                                   check "live mode off QNX" 2 $?
$B -d -f tests/snapshots/deadlock2.snap | grep -q '^digraph blockmap'; check "dot output" 0 $?
$B -s -f tests/snapshots/clean.snap | $B -f - >/dev/null; check "raw output round-trips through stdin" 0 $?
w=$(COLUMNS=60 $B -f tests/snapshots/inversion.snap | awk '{ if (length($0) > m) m = length($0) } END { print m }')
[ "$w" -le 60 ]; check "wraps to COLUMNS=60 (widest line $w)" 0 $?
w=$($B -f tests/snapshots/inversion.snap | awk '{ if (length($0) > m) m = length($0) } END { print m }')
[ "$w" -gt 60 ]; check "no wrapping into a pipe" 0 $?
D=$(mktemp -d)
$B -f tests/snapshots/clean.snap -o "$D" >/dev/null;  check "recorder: nothing saved for a healthy system" 0 $?
[ -z "$(ls "$D")" ]; check "recorder: directory still empty" 0 $?
$B -f tests/snapshots/deadlock2.snap -o "$D" | grep -q "deadlocked threads 3, priority inversions 0  saved"; check "recorder: incident line" 0 $?
[ "$(ls "$D" | wc -l)" = 2 ]; check "recorder: snapshot and report saved" 0 $?
$B -f "$D"/blockmap-*.snap >/dev/null; check "recorder: saved snapshot analyses again (deadlock)" 1 $?
$B -f tests/snapshots/deadlock2.snap -o "$D/new/hangs" >/dev/null; check "recorder: missing folder created with parents" 1 $?
[ "$(ls "$D/new/hangs" | wc -l)" = 2 ]; check "recorder: saved into the created folder" 0 $?
touch "$D/afile"
$B -f tests/snapshots/deadlock2.snap -o "$D/afile/x" 2>"$D/err" >/dev/null; check "recorder: unusable folder is an error at startup" 2 $?
grep -q "cannot create" "$D/err"; check "recorder: says why" 0 $?
rm -r "$D"
$B -f tests/snapshots/two-deadlocks.snap | grep -q "deadlock 2 of 2: 3 threads"; check "two unrelated deadlocks are listed apart" 0 $?
$B -j -f tests/snapshots/two-deadlocks.snap | grep -q '"deadlocks":2'; check "json: counts the separate deadlocks" 0 $?
$B -j -f tests/snapshots/deadlock2.snap > "${TMPDIR:-/tmp}/bm.json"; check "json: exit status still 1 on a deadlock" 1 $?
python3 - "${TMPDIR:-/tmp}/bm.json" <<'PY'; check "json: valid, with the deadlock, the waits and the bottleneck" 0 $?
import json, sys
d = json.load(open(sys.argv[1]))
assert d["ok"] is False and d["deadlocked_threads"] == 3 and d["inversions"] == 0, d
assert any(w["deadlocked"] and w["kind"] == "reply" and w["thread"]["process"] == "navd" for w in d["waits"])
assert d["bottleneck"]["waiting"] == 2 and d["bottleneck"]["thread"]["pid"] == 300
assert d["bottleneck"]["deadlocked"] in (True, False)
assert all(w["server_process"] for w in d["waits"] if w["kind"] in ("send", "reply")), "server process named"
PY
$B -j -f tests/snapshots/inversion.snap | python3 -c "import json,sys; d=json.load(sys.stdin); w=[x for x in d['waits'] if 'inversion_behind' in x][0]; assert w['thread']['prio']==50 and w['inversion_behind']['prio']==10"; check "json: inversion names the low-priority holder" 0 $?
$B -j -f tests/snapshots/clean.snap | python3 -c "import json,sys; d=json.load(sys.stdin); assert d['ok'] is True and d['bottleneck'] is None"; check "json: healthy system is ok" 0 $?
printf 'P 1 a"b\\c\nT 1 1 READY 10 10 -1 - name"with\\quote\n' | $B -j -f - | python3 -c "import json,sys; json.load(sys.stdin)"; check "json: quotes and backslashes escaped" 0 $?
[ $fail = 0 ] && echo "cli: all checks passed"
exit $fail
