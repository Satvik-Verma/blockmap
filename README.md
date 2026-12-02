# blockmap

![test](https://github.com/Satvik-Verma/blockmap/actions/workflows/test.yml/badge.svg)

Who is blocked on whom, on QNX 8.0: deadlocks, priority inversions and bottlenecks across
message passing, mutexes and joins, in one report.

```
# ./blockmap
blockmap: 117 threads in 22 processes, 3 waiting on another thread or server

DEADLOCK: 2 threads can never run again
  demo_deadlock/navd (3293206-1) prio 10  sent, not yet received by demo_deadlock/mapd (3305495-1)  for 1.6 s
  demo_deadlock/mapd (3305495-1) prio 10  waiting for a reply from demo_deadlock/navd (3293206-1)  for 1.7 s
```
Real output from QNX SDP 8.0 on an x86_64 QEMU image; every scenario is in
[docs/qnx-run.txt](docs/qnx-run.txt), unedited.

**Where to use it, and QNX's own caution.** blockmap reads the `/proc` filesystem. QNX's
[8.0 page on it](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.prog/topic/process_proc_filesystem.html)
says it is "intended for gathering information or controlling processes while debugging" and
that "you should not use it in production systems to control or monitor the behavior of
processes and threads". So blockmap is a debugging tool: for the bench, long soak tests and test
rigs. It is not meant to ship or run in a production system.

## What it finds
| Finding | Example from the demos |
|---|---|
| Deadlock over message passing | two servers that call each other (`demos/demo_deadlock.c`) |
| Deadlock over mutexes, and threads dragged into it | lock-order reversal, plus `main` joining one of them (`demo_mutex.c`) |
| Priority inversion | a priority-50 thread waiting on a server at 10 that a priority-30 thread starves, over a fixed-priority channel (`demo_inversion.c`); with `inherit`, the same program reports nothing |
| Bottleneck | six clients queued behind one slow storage thread (`demo_bottleneck.c`) |
| Parked requests | a shell whose read is held by the serial driver, with no thread working on it |
| A deadlock hidden in a busy system | 24-stage pipeline, 36 client threads, one 3-server cycle: reports exactly the 9 stuck threads and calls the rest slow-but-moving; about 190 threads analysed in under a tenth of a second on emulated QEMU (`demo_stress.c`; timings in [docs/qnx-run.txt](docs/qnx-run.txt)) |

Exit status 1 when a deadlock or priority inversion is found, so it can run in a test rig.

**Flight recorder:** `blockmap -w 2 -o /data/hangs` watches quietly and saves the snapshot and
report once for each new deadlock or inversion (it creates the folder, and refuses to start if
it cannot write there), so a hang on an unattended soak test leaves evidence that
`blockmap -f` can analyse later on any computer.

**Tutorial:** [Find a deadlock on QNX 8.0 in QEMU, with no root on the host machine](docs/TUTORIAL.md).

## Visual view (on the host)
The same reports as an interactive wait-for graph in the browser, live from the target:
```
tools/vm.sh view                               # live from the QEMU image; then open http://127.0.0.1:8765/
tools/vm.sh view --port 8799                   # if 8765 is taken
tools/blockmap-view.py --ssh "ssh -p 2222 -i vm/key -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@127.0.0.1"
                                               # any target you can ssh to (the -o options skip the host-key
                                               # question for a throwaway VM; leave them out for a real unit)
tools/blockmap-view.py report.json snap.txt    # or saved reports and snapshots
```
It runs `blockmap -j` on the target over ssh every 2 seconds (nothing to install on the target
beyond blockmap; `tools/vm.sh push build/qnx-x86_64/blockmap` puts it there). If ssh cannot
reach the target, the page and the terminal show ssh's own message. The deadlock cycle is red, an inversion shows both priorities and the thread
that has the CPU, bottlenecks show their queue, and clicking a thread follows its chain step by
step. A timeline records every report and lists each incident as it appears; click one to
look back at it. On a busy system it shows only the threads in a problem, with one click for
everything. One HTML file and the Python standard library: no packages, nothing loaded from
the network (checked by `tests/test_view.py`). The page also opens on its own: drop a
`blockmap -j` report onto it.

![The busy system (188 threads) live from QNX 8.0: the three-server cycle in red, the clients piled behind it, and the chain panel](docs/img/view-deadlock.png)
![The priority inversion: control at 50 stuck behind server, ready at 10, while logger at 30 has the CPU](docs/img/view-inversion.png)

## How this differs from QNX's own tools
QNX has good tools for this, and blockmap does not replace them: `pidin`, and in the Momentics
IDE the System Information views and the System Profiler. What was missing is a verdict, in one command, that a test can run by itself.

**The case it is for.** Picture a unit on a soak test that locks up about once a week, usually at night,
with nobody at the IDE. With blockmap, the test starts `blockmap -w 2 -o /data/hangs` (one scan
of about 190 threads takes under a tenth of a second, even on emulated QEMU). The next time it
locks up, the snapshot and the report are saved once the cycle is seen, at the next look. In
the morning you copy one small text file off the unit, and on a laptop, with no QNX target
attached, `blockmap -f` names the cycle, the threads in it and how long each has waited.

What is different, point by point:
- **pidin** lists each thread's state and what it is blocked on (a process, a channel, a mutex
  owner). blockmap reads the same kernel data through procfs, follows the chains across
  message passing, mutexes and joins, and names the cycle, the inversion or the bottleneck.
  Its mutex owners match pidin's (checked in [docs/qnx-run.txt](docs/qnx-run.txt)).
- **Momentics IDE, System Information** shows threads and what each is "Blocked on" (Process
  Information view), live from the target through the `qconn` agent. QNX's 8.0 page calls that
  view handy for detecting deadlock; it describes a table of threads you read, not an automatic
  cycle check. blockmap runs on the target by itself, with no IDE session and no host
  connection; it works over a serial console.
- **Momentics IDE, System Profiler** finds priority inversions in a kernel event trace, by
  reading the timeline as the 8.0 guide's "Detecting priority inversion" walks through. The
  kernel QNX 8.0 ships is already instrumented for this; you capture a trace and read it. It
  shows timing history, which blockmap does not have. blockmap flags an inversion that exists at
  the moment it looks, with no capture, and is meant to be the first look, with System Profiler
  for the why.
- What blockmap adds: an exit status for test rigs and CI (`1` on a deadlock or
  inversion), JSON output, a flight recorder that saves each new incident for later, and
  analysis of a saved snapshot on any computer.

## Use
```
blockmap              one report of the running system
blockmap -w 2         live view: redraw every 2 s, longest waits first, new waits marked
blockmap -d           Graphviz DOT instead of text (blockmap -d | dot -Tsvg > map.svg on a host)
blockmap -j           JSON instead of text, for test rigs and CI
blockmap -s > snap    save a snapshot; analyse it anywhere with blockmap -f snap
blockmap -w 2 -o DIR  flight recorder: save each new incident to DIR
blockmap -c           check the mutex-owner decoding on this system
```
The examples say `blockmap`: use the path you copied it to. On the quickstart and tutorial
image that is `/data/home/root/blockmap`, which is not on the shell's search path, so
`cd /data/home/root` and type `./blockmap -w 2 -o /data/hangs`. To analyse a saved snapshot on a
Linux computer, `make build/blockmap` builds the host version (`build/blockmap -f snap`).
With two unrelated deadlocks at once, the report lists them apart ("deadlock 1 of 2").
Visual view on the host: `tools/blockmap-view.py` (see above); it also opens a snapshot or a
report the flight recorder saved.
Run it as root (or with the PROCMGR_AID_XPROCESS_QUERY and _MEM_READ abilities) to see every
process and mutex owners. `blockmap -c` checks the mutex-owner decoding on the running system
(see below). Under load, run it above the busy threads: `on -p 60 blockmap`.

## How it works
It reads every thread's state through `/proc/<pid>/ctl` (`DCMD_PROC_TIDSTATUS`), builds a
wait-for graph and looks for sets of threads that nothing outside the set can release.
Mutex owners are not in the documented thread status (it gives the mutex's address), so blockmap decodes the mutex's owner
word, a layout QNX does not document (the same owner pidin prints). Before trusting it,
blockmap checks it on the running system: it blocks one of its own threads on a mutex another
of its threads holds, and reads it back through the same path it uses for every process. If
the decoded owner is not the holder, owners are left unknown and blockmap says so;
message-passing and join chains do not depend on it.
The state is read process by process, not in one atomic snapshot (pidin's page says the same of
pidin), so a busy system can change while it is read; a deadlock does not. Blocked times come
from `nsec_since_block`, which the 8.0 Programmer's Guide calls unsupported and always 0, but
which is filled in on the 8.0 image we measured and described in `<sys/debug.h>`.

Diagram, algorithms and what was measured on QNX 8.0 rather than taken from the docs:
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Design notes: [DESIGN.md](DESIGN.md).

## Try it in five minutes (QEMU, no root on the host)
Prerequisites, on a Linux x86_64 host:
- QNX SDP 8.0 (free for non-commercial use through QNX Everywhere), installed in your home folder.
- QEMU: `qemu-system-x86_64` on the PATH (Debian/Ubuntu: `sudo apt install qemu-system-x86`).
  Without root (Debian/Ubuntu): `apt-get download qemu-system-x86 qemu-system-common
  qemu-system-data seabios`, plus the libraries `ldd` reports missing for the unpacked binary
  (on Ubuntu with QEMU 10.2 that was libslirp0, libfdt1, libaio1t64, liburing2, libjpeg-turbo8,
  libpmem1, libndctl6, libdaxctl1, libibverbs1, librdmacm1t64, libnl-3-200, libnl-route-3-200);
  unpack each with `dpkg-deb -x <file>.deb ~/qemu` and set `QEMU_ROOT=~/qemu`. The scripts then
  run `$QEMU_ROOT/usr/bin/qemu-system-x86_64` with the libraries and firmware from that tree.
- `ssh`, `ssh-keygen`, `make` and a C compiler (for `make test`), and Python 3 for the visual view.
```
source ~/qnx800/qnxsdp-env.sh
tools/quickstart.sh
```
That builds blockmap and the demos with `qcc`, creates an ssh key and a QNX 8.0 image under
`vm/` with `mkqnximage` (first run only), boots it with user-mode networking, and runs every
demo, printing blockmap's report for each. Tested from a fresh clone without KVM: about 35
seconds the first time (including the image), under 20 seconds after that. Afterwards `tools/vm.sh ssh` gives a shell on the target and `tools/vm.sh stop`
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
make qnx-demos                 # the five demo programs (and probe_owner, which prints the owner layout)
make test                      # host tests of the analysis (any Linux, no QNX needed)
```
Copy `build/qnx-<arch>/blockmap` to any QNX 8.0 target and run it as root.

Repository layout: `src/` the tool, `demos/` the QNX demo programs, `tests/` host tests,
`viewer/` the visual view, `tools/` scripts, `docs/` architecture, tutorial and real output,
`demo/` the source material of the demo video (terminal recordings and narration).

## Licence
Copyright 2026 Satvik Verma. Apache-2.0 (see LICENSE). No third-party code. Built with an AI coding assistant (Claude Code).
