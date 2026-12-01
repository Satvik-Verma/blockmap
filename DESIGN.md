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

## Facts measured on QNX 8.0 rather than taken from the docs
- `last_chid` in the thread status is deprecated and reads -1, so the receiving server
  thread cannot be read from the kernel. blockmap narrows it down instead: not idle in
  MsgReceive, not an interrupt thread, not itself waiting on the client.
- For a thread blocked on a mutex, `blocked.sync.id` is the address of the mutex's `__owner`
  word (pidin prints the mutex 4 bytes lower, at the start of the struct).
- `__owner` holds the owner as: bit 31 = waiters present, bits 16-30 = owner pid & 0x7fff,
  bits 0-15 = owner tid (`demos/probe_owner.c`; it matches pidin's pid-tid column). The pid is
  truncated, so for shared mutexes blockmap matches it against the process list and gives up
  if two processes match.
- `nsec_since_block` is filled in (the 8.0 docs page says it is always 0), so reports show
  how long each thread has been blocked.
- QNX 8.0 does not boot on QEMU's default CPU model; `-cpu max` (or KVM) works.

## What is verified and what is not (2026-11-30)
- Ran on QNX SDP 8.0, x86_64, QEMU without KVM: the collector, all five demos (including a 186-thread busy system), the live view, a quiet system
  (nothing reported but a parked shell read), text and DOT output. Transcript in docs/qnx-run.txt.
- Host tests: 93 checks plus 23 command-line checks, with AddressSanitizer and UBSan, run by GitHub on every push.
- Built for aarch64le, not run there: QNX's QEMU board support for ARM is a separate package.
- Not handled yet: condition variables, semaphores and rwlocks are shown as states but not
  linked to an owner (they have none in the kernel's view); `-w` screen untested over a long run.
- Thread names need `/proc/<pid>/ctl` opened for writing; if a debugger already has it,
  names are skipped for that process.

## Third-party parts
None. C11 and the QNX system headers only. Licence: Apache-2.0.
