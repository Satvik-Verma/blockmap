# blockmap — design

Entry for the QNX Global Hackathon 2026, track Developer Tooling & Host Tools (also aimed at
the "Best Use of QNX-specific Technologies" bonus). Written 2026-11-29. Not robotics, not medical.

## The problem
QNX is built on synchronous message passing. When a system hangs, the question is always
"who is waiting on whom?". `pidin` answers it one line at a time: thread A is REPLY-blocked
on pid 400; then you look up pid 400, find its threads, see one is SEND-blocked on pid 300,
and follow the chain by hand. blockmap follows it for you and names the three things that
matter: a deadlock, a priority inversion, a bottleneck.

## What it does
`blockmap` on the target prints one report (or repeats with `-w`):
- **DEADLOCK**: the threads that can never run again, with the cycle spelled out.
- **PRIORITY INVERSION**: a high-priority thread stuck behind a thread running at a lower
  priority, i.e. priority inheritance did not reach the end of the chain.
- **WAITING**: every thread-to-thread wait in plain words.
- **BOTTLENECK**: the thread with the most others queued behind it.
`-d` writes Graphviz DOT for a picture on the host; `-s` writes a snapshot file; `-f` analyses
a snapshot anywhere, so a hang captured on a target can be examined on a laptop. Exit status
1 when a deadlock or inversion is found, so it can run in a test rig or a watchdog script.

## How it works
1. **Collect** (QNX only, `src/source_qnx.c`): walk `/proc`, open `/proc/<pid>/ctl`, and call
   `devctl(DCMD_PROC_TIDSTATUS)` for each thread. That gives state, effective and real
   priority, the last channel received on, and the `blocked` union: server pid and channel for
   SEND/REPLY, own channel for RECEIVE, thread id for JOIN, mutex address for MUTEX.
2. **Build the wait-for graph** (`src/graph.c`, portable). The kernel reports the server
   process and channel a client waits on, not the server thread. blockmap infers it: the
   candidates are the server's threads that last received on that channel and are not back in
   `MsgReceive()`. One candidate is a certain edge; several are drawn as possibilities.
3. **Deadlock**: the largest set of waiting threads in which every possible unblocker of
   every member is also in the set. Exact for certain edges, and conservative for inferred
   ones: a thread is reported only when all of its possible unblockers are stuck.
4. **Priority inversion**: follow certain edges to the end of the chain; if that thread's
   effective priority is lower than the waiter's, report it.
5. **Render** (`src/render.c`): text and DOT.

The split matters: everything except step 1 is plain C11 with no QNX headers, so it is
tested on any host from snapshot files (`make test`, AddressSanitizer and UBSan on).

## What is verified and what is not (2026-11-29)
- Verified on Linux: parsing, graph, deadlock, inversion, chain counting, rendering, the
  command line. 53 checks plus 7 command-line checks pass.
- Not verified: anything on QNX. `src/source_qnx.c` has never been compiled; it was written
  from the public QNX 8.0 docs. The docs do not say how to find a mutex's owner, so mutex
  waits are collected without an owner until that is worked out on a real system. Whether
  `last_chid` is good enough to pick the server thread also needs a real system.

## Plan once the QNX toolchain is available
Day 1: build with `qcc`, boot a QEMU image, run against the stock system, fix the collector.
Day 2: demo programs in `demos/` (QNX-only C): two servers that call each other (deadlock);
a three-level call chain over a fixed-priority channel (inversion); a slow server with ten
clients (bottleneck). Check blockmap's report against `pidin` for each.
Day 3: mutex owners, thread names, `-w` screen; aarch64 build.
Day 4: README with build and run steps for QEMU, demo recording, submission text.
If the toolchain is not there by Dec 3, the entry is dropped rather than submitted untested.

## Third-party parts
None. C11 and the QNX system headers only. Licence: Apache-2.0.
