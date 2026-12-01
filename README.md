# blockmap

![test](https://github.com/Satvik-Verma/blockmap/actions/workflows/test.yml/badge.svg)

Who is blocked on whom, on QNX 8.0: deadlocks, priority inversions and bottlenecks across
message passing, mutexes and joins, in one report.

```
# ./blockmap
blockmap: 117 threads in 22 processes, 3 waiting on another thread or server

DEADLOCK: 2 threads can never run again
  demo_deadlock/navd (2797590-1) prio 10  sent, not yet received by demo_deadlock/mapd (2809879-1)  for 1.0 s
  demo_deadlock/mapd (2809879-1) prio 10  waiting for a reply from demo_deadlock/navd (2797590-1)  for 1.0 s
```
Real output from QNX SDP 8.0 on an x86_64 QEMU image; every scenario is in
[docs/qnx-run.txt](docs/qnx-run.txt), unedited.

## What it finds
| Finding | Example from the demos |
|---|---|
| Deadlock over message passing | two servers that call each other (`demos/demo_deadlock.c`) |
| Deadlock over mutexes, and threads dragged into it | lock-order reversal, plus `main` joining one of them (`demo_mutex.c`) |
| Priority inversion | a priority-50 thread waiting on a server at 10 that a priority-30 thread starves, over a fixed-priority channel (`demo_inversion.c`); with `inherit`, the same program reports nothing |
| Bottleneck | six clients queued behind one slow storage thread (`demo_bottleneck.c`) |
| Parked requests | a shell whose read is held by the serial driver, with no thread working on it |
| A deadlock hidden in a busy system | 24-stage pipeline, 36 client threads, one 3-server cycle: reports exactly the 9 stuck threads and calls the rest slow-but-moving; 186 threads analysed in 0.06 s on emulated QEMU (`demo_stress.c`) |

Exit status 1 when a deadlock or priority inversion is found, so it can run in a test rig.

**Flight recorder:** `blockmap -w 2 -o /data/hangs` watches quietly and saves the snapshot and
report once for each new deadlock or inversion, so a hang in the field leaves evidence that
`blockmap -f` can analyse later on any computer.

**Tutorial:** [Find a deadlock on QNX 8.0 in QEMU, without root](docs/TUTORIAL.md).

## Use
```
blockmap              one report of the running system
blockmap -w 2         live view: redraw every 2 s, longest waits first, new waits marked
blockmap -d           Graphviz DOT instead of text (blockmap -d | dot -Tsvg > map.svg on a host)
blockmap -j           JSON instead of text, for test rigs and CI
blockmap -s > snap    save a snapshot; analyse it anywhere with blockmap -f snap
blockmap -w 2 -o DIR  flight recorder: save each new incident to DIR
```
Run it as root (or with the PROCMGR_AID_XPROCESS_QUERY and _MEM_READ abilities) to see every
process and mutex owners. Under load, run it above the busy threads: `on -p 60 blockmap`.

## How it works
It reads every thread's state through `/proc/<pid>/ctl` (`DCMD_PROC_TIDSTATUS`), builds a
wait-for graph and looks for sets of threads that nothing outside the set can release.
Diagram, algorithms and what was measured on QNX 8.0 rather than taken from the docs:
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Design notes: [DESIGN.md](DESIGN.md).

## Try it in five minutes (QEMU, no root)
You need QNX SDP 8.0 (free for non-commercial use through QNX Everywhere) and
`qemu-system-x86_64` on a Linux host.
```
source ~/qnx800/qnxsdp-env.sh
tools/quickstart.sh
```
That builds blockmap and the demos with `qcc`, creates an ssh key and a QNX 8.0 image under
`vm/` with `mkqnximage` (first run only), boots it with user-mode networking, and runs every
demo, printing blockmap's report for each. Tested from a fresh clone: about 30 seconds on the
second run. Afterwards `tools/vm.sh ssh` gives a shell on the target and `tools/vm.sh stop`
stops it. Step by step, by hand: [docs/TUTORIAL.md](docs/TUTORIAL.md).

## Build
| | |
|---|---|
| QNX version | QNX SDP 8.0 |
| Toolchain | `qcc` (GCC 12.2.0) from the SDP |
| Targets | x86_64 (run in QEMU), aarch64le (builds; not yet run on hardware) |
```
source ~/qnx800/qnxsdp-env.sh
make qnx                       # build/qnx-x86_64/blockmap
make qnx QNX_ARCH=aarch64le    # build/qnx-aarch64le/blockmap
make qnx-demos                 # the four demo programs
make test                      # host tests of the analysis (any Linux, no QNX needed)
```
Copy `build/qnx-<arch>/blockmap` to any QNX 8.0 target and run it as root.

## Licence
Apache-2.0. No third-party code. Built with an AI coding assistant (Claude Code).
