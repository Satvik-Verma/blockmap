#!/usr/bin/env bash
# Runs each demo on the QNX VM and shows blockmap's report for it. The VM must be running
# (tools/vm.sh start). Usage: tools/demo.sh [deadlock|mutex|inversion|inherit|bottleneck|stress|system]...
set -euo pipefail
cd "$(dirname "$0")/.."
VM=tools/vm.sh
B=build/qnx-x86_64
# Stop demos left over from an earlier run first: a running program's file cannot be replaced.
$VM ssh 'slay -f -Q demo_deadlock demo_mutex demo_inversion demo_bottleneck demo_stress >/dev/null 2>&1; sleep 1; true'
$VM push $B/blockmap $B/demo_deadlock $B/demo_mutex $B/demo_inversion $B/demo_bottleneck $B/demo_stress
run() {   # name, demo command line, settle seconds
    echo "################ $1"
    local prog=${2%% *}
    # The demo's output goes to a file and stdin to /dev/null, or ssh would wait for it forever.
    timeout 60 $VM ssh "cd /data/home/root && ($2 </dev/null >/tmp/${prog#./}.out 2>&1 &) ; sleep $3; cat /tmp/${prog#./}.out; on -p 60 ./blockmap; echo \"(blockmap exit \$?)\"; slay -f -Q ${prog#./} >/dev/null 2>&1; true"
}
for s in "${@:-deadlock mutex inversion inherit bottleneck stress}"; do
    for x in $s; do
        case $x in
        deadlock)   run deadlock   "./demo_deadlock" 1 ;;
        mutex)      run mutex      "./demo_mutex" 1 ;;
        inversion)  run inversion  "./demo_inversion" 2 ;;
        inherit)    run inherit    "./demo_inversion inherit" 2 ;;
        bottleneck) run bottleneck "./demo_bottleneck" 3 ;;
        stress)     run stress     "./demo_stress" 3 ;;
        system)     echo "################ system"; $VM ssh "cd /data/home/root && on -p 60 ./blockmap" || true ;;
        *) echo "unknown scenario $x" >&2; exit 2 ;;
        esac
    done
done
