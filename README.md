# blockmap

Who is blocked on whom, on QNX 8.0: deadlocks, priority inversions and bottlenecks in
message passing, in one report.

**Status (2026-11-29): the analysis core runs and is tested on Linux from snapshot files.
The QNX collector is a draft that has not been compiled yet.** See DESIGN.md.

```
$ blockmap
blockmap: 4 threads in 3 processes, 3 waiting on another thread

DEADLOCK: 3 threads can never run again
  navd/main (300-1) prio 20  waiting for a reply from mapd/main (400-1)
  mapd/main (400-1) prio 20  sent, not yet received by navd/main (300-1)
  hmi/ui (500-1) prio 30  sent, not yet received by navd/main (300-1)
```
(The output above is from the sample snapshot `tests/snapshots/deadlock2.snap`, not yet from a live QNX system.)

## Build and test on a host
```
make test                                    # unit and command-line tests
./build/blockmap -f tests/snapshots/inversion.snap
./build/blockmap -d -f tests/snapshots/deadlock2.snap | dot -Tsvg > map.svg
```

## Build for QNX 8.0
To be written and checked once built: `source qnxsdp-env.sh && make qnx QNX_ARCH=x86_64`,
then run in a QEMU image.

## Licence
Apache-2.0. No third-party code. Built with an AI coding assistant.
