# How blockmap works

```mermaid
flowchart LR
  subgraph target["QNX 8.0 target"]
    proc["/proc/&lt;pid&gt;/ctl<br/>DCMD_PROC_TIDSTATUS<br/>DCMD_PROC_THREADCTL"]
    as["/proc/&lt;pid&gt;/as<br/>mutex owner word"]
  end
  proc --> collect["collector<br/>src/source_qnx.c"]
  as --> collect
  collect --> snap["snapshot<br/>(text format, src/snapshot.c)"]
  file["saved snapshot<br/>blockmap -f"] --> snap
  snap --> graph["wait-for graph<br/>src/graph.c"]
  graph --> dl["deadlock:<br/>largest closed set"]
  graph --> inv["priority inversion"]
  graph --> bn["bottleneck:<br/>longest queue"]
  dl & inv & bn --> out["report<br/>text · JSON · Graphviz<br/>src/render.c"]
  out --> rec["flight recorder<br/>-w N -o DIR"]
```

Only the collector is QNX-specific. Everything from the snapshot onwards is portable C11 and
is tested on Linux, so a hang captured on a target can be analysed later on any computer.

## 1. Collect (QNX only, `src/source_qnx.c`)
For every process in `/proc`, open `/proc/<pid>/ctl` and call `devctl(DCMD_PROC_TIDSTATUS)`
for each thread (it returns the thread with the requested id or the next higher one). From
each status: state, effective and real priority, how long it has been blocked
(`nsec_since_block`), and the `blocked` union:

| State | What the kernel tells us | Edge |
|---|---|---|
| SEND | server pid and channel | to the server's possible repliers |
| REPLY | server pid and channel (the server has received) | to the server's possible repliers |
| RECEIVE | own channel | none: an idle server thread holds nothing |
| JOIN | thread id | to that thread (certain) |
| MUTEX | address of the mutex's owner word | to the owner, read from `/proc/<pid>/as` (when the self-check passes) |

Thread names come from `DCMD_PROC_THREADCTL` with `_NTO_TCTL_NAME`. blockmap skips its own
process.

## 2. Which server thread? (`src/graph.c`)
QNX 8.0 deprecated `last_chid`, so the kernel no longer says which server thread received a
client's message. blockmap narrows the candidates: threads of the server process that are not
idle in MsgReceive, not interrupt threads, and not themselves waiting on the client. One
candidate makes a certain edge; several make a set of possibilities, drawn dashed in the DOT output, faint in the visual view, and
reported as "server thread inferred". None means the server has parked the request (for
example a blocking read) and no thread is working on it.

## 3. Deadlock
The largest set S of waiting threads such that every possible unblocker of every member is
also in S. Nothing outside S can ever release anyone inside it. Exact for certain edges, and
conservative for inferred ones: a thread is reported only when all its possible unblockers
are stuck.

## 4. Priority inversion
Follow certain edges from a waiter to the end of its chain. If that thread runs at a lower
effective priority than the waiter, priority inheritance did not reach it (a fixed-priority
channel, a non-inheriting lock, or a client still SEND-blocked). With several possible
repliers: reported when all of them run below the waiter and at least one is READY, that is,
wants the CPU and is not getting it; the starved one named is the lowest-priority READY one.

## 5. Bottleneck and report (`src/render.c`)
The thread with the most waiters stacked behind it, transitively, counting each waiter once
even around a cycle. Output as text (wrapped to the terminal, headings coloured on a tty),
JSON (`-j`) or Graphviz (`-d`). Exit status 1 when a deadlock or inversion is found.

## 6. Live view and flight recorder (`src/main.c`, `src/watch.c`)
`-w N` redraws in place every N seconds, longest waits first, marking waits that appeared
since the last refresh. With `-o DIR` it runs quietly instead and saves the snapshot and the
report once for each new incident.

## Facts measured on QNX 8.0 rather than taken from the documentation
- `last_chid` reads -1 (the header marks it deprecated; the Programmer's Guide still lists it).
- `blocked.sync.id` is the address of the mutex's `__owner` word, 4 bytes into the struct.
- `__owner` = waiters flag (bit 31), owner pid & 0x7fff (bits 16-30), owner tid (bits 0-15);
  `demos/probe_owner.c` shows it, and it matches pidin. The layout is undocumented, so every
  run re-checks it first (`bm_owner_selfcheck` in `src/source_qnx.c`, shown by `blockmap -c`):
  owners are reported only if blockmap decodes its own test mutex correctly.
- `nsec_since_block` is filled in (the Programmer's Guide says it is always 0).
- QNX 8.0 does not boot on QEMU's default x86 CPU model; `-cpu max` or KVM works.

## Tests
- `tests/test_blockmap.c`: the analysis on hand-written and real-system snapshot shapes
  (111 checks, sanitizers on).
- `tests/cli.sh`: exit codes, text, DOT, JSON, wrapping, the recorder.
- On QNX: `tools/demo.sh` runs the five demo programs in `demos/` (deadlock, mutex, inversion,
  bottleneck, busy system), plus the same inversion with inheritance on, which must report
  nothing. `blockmap -c` runs the mutex-owner self-check; docs/qnx-run.txt also compares
  blockmap's owners with pidin's.
