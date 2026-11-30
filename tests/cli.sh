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
rm -r "$D"
[ $fail = 0 ] && echo "cli: all checks passed"
exit $fail
