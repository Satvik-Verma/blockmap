# Tutorial: find a deadlock on QNX 8.0 in QEMU, with no root on the host machine

You will boot QNX 8.0 in QEMU on an ordinary Linux machine where you have no root (sudo) access, write two
small QNX programs that deadlock over message passing, see the hang with `pidin`, and then
find it automatically with `blockmap`. About 30 minutes. Inside the VM you log in as the QNX
target's own root user; that is root on the emulated system only, never on your machine.

What you learn:
- building a QEMU image with `mkqnximage`, and running it with user-mode networking (no
  bridge, no sudo);
- QNX message passing: `ChannelCreate`, `ConnectAttach`, `MsgSend`, `MsgReceive`, and the
  SEND-blocked and REPLY-blocked states;
- how a send cycle deadlocks, and how to read it in `pidin`;
- how the kernel exposes thread state through `/proc/<pid>/ctl` and `DCMD_PROC_TIDSTATUS`.

Tested on 2026-11-30 and again on 2026-12-02 with QNX SDP 8.0 (qcc, GCC 12.2.0) on Ubuntu 26.04
under WSL2, QEMU 10.2, without KVM.

## Prerequisites

- A Linux x86_64 machine with `ssh`, `ssh-keygen`, `git` and `make`.
- QNX SDP 8.0 in your home folder (step 1).
- QEMU's `qemu-system-x86_64`. With root: `sudo apt install qemu-system-x86` (Debian/Ubuntu).
  **Without root**, unpack the distro packages into your home folder:
  ```
  mkdir -p ~/qemu-debs ~/qemu && cd ~/qemu-debs
  apt-get download qemu-system-x86 qemu-system-common qemu-system-data seabios
  for d in *.deb; do dpkg-deb -x "$d" ~/qemu; done
  LD_LIBRARY_PATH=~/qemu/usr/lib/x86_64-linux-gnu ldd ~/qemu/usr/bin/qemu-system-x86_64 | grep 'not found'
  ```
  `apt-get download` needs no root. Download and unpack the same way every library the last
  line reports (on Ubuntu with QEMU 10.2: libslirp0, libfdt1, libaio1t64, liburing2,
  libjpeg-turbo8, libpmem1, libndctl6, libdaxctl1, libibverbs1, librdmacm1t64, libnl-3-200,
  libnl-route-3-200), until it reports nothing. Step 3 shows how to start this QEMU.

## 1. Get QNX SDP 8.0

QNX SDP 8.0 is free for non-commercial use through QNX Everywhere
(https://qnx.software/en/developers/get-started/qnx-everywhere). Create a myQNX account,
accept the non-commercial licence, then install the QNX Software Center and, from it, QNX
SDP 8.0. This tutorial assumes it is in `~/qnx800`.

Every terminal that builds for QNX needs the environment:

```
source ~/qnx800/qnxsdp-env.sh
qcc -V          # lists the targets, e.g. 12.2.0,gcc_ntox86_64 (default)
```

## 2. Build a QEMU image

`mkqnximage` builds a bootable image in the current (empty) directory. Make an ssh key for
the image's root login first; `mkqnximage` copies the public half into the image.

```
mkdir -p ~/qnx-vm/demo && cd ~/qnx-vm/demo
ssh-keygen -q -t ed25519 -N '' -f ~/qnx-vm/demo-key
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/qnx-vm/demo-key.pub \
           --secure-procfs=no --hostname=demo --noprompt
ls output        # ifs.bin (boot image) and disk-qemu.vmdk (disk)
```

`--secure-procfs=no` leaves `/proc/<pid>` readable by root without extra abilities, which the
tools below need. (The default is `yes`. This is a debugging setup: QNX's page on `/proc` says it is for debugging and
should not be used in production systems to control or monitor processes and threads.)

## 3. Run it without root on the host

`mkqnximage --run` starts QEMU with a bridged network, which needs sudo to set up. You can
skip that and use QEMU's user-mode networking, forwarding the image's ssh port to the host:

```
qemu-system-x86_64 -cpu max -smp 2 -m 1G \
  -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
  -netdev user,id=net0,hostfwd=tcp:127.0.0.1:2222-:22 -device virtio-net-pci,netdev=net0,romfile= \
  -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
  -kernel output/ifs.bin -nographic -serial mon:stdio
```

With the unpacked QEMU from the prerequisites, start the same command as
`LD_LIBRARY_PATH=~/qemu/usr/lib/x86_64-linux-gnu ~/qemu/usr/bin/qemu-system-x86_64 -L ~/qemu/usr/share/qemu -L ~/qemu/usr/share/seabios -cpu max ...`
(the `-L` options point QEMU at its firmware).

Two details that cost time if you miss them:
- **`-cpu max`**: QNX 8.0 did not boot on QEMU's default CPU model in our tests (it stopped
  after SeaBIOS with no output). If `/dev/kvm` is writable for you, `--enable-kvm --cpu host`
  is faster still.
- **`romfile=`** on the network device: without it QEMU looks for a network boot ROM that a
  minimal QEMU install may not have, and refuses to start.

After a few seconds (5 to 30, depending on the machine) the console shows `Startup complete`. In another terminal:

```
ssh -i ~/qnx-vm/demo-key -p 2222 -o StrictHostKeyChecking=no root@127.0.0.1
```

(Type `Ctrl-a x` in the QEMU console to stop the VM.)

## 4. Write a message-passing deadlock

QNX processes talk by synchronous message passing. A client calls `MsgSend()` and blocks:
first **SEND-blocked** until the server calls `MsgReceive()`, then **REPLY-blocked** until the
server calls `MsgReply()`. If a server, while handling a request, sends a message to the
very client that is waiting for its reply, neither can ever run again.

Save as `deadlock.c`:

```c
#include <stdio.h>
#include <unistd.h>
#include <sys/neutrino.h>

int main(void)
{
    int pipefd[2];
    char buf[16];
    pipe(pipefd);
    int ch_nav = ChannelCreate(0);                 /* navd's channel */
    pid_t navd = getpid();
    pid_t mapd = fork();
    if (mapd == 0) {                               /* child: mapd */
        int ch_map = ChannelCreate(0);
        write(pipefd[1], &ch_map, sizeof ch_map);  /* tell navd our channel id */
        int coid = ConnectAttach(0, navd, ch_nav, _NTO_SIDE_CHANNEL, 0);
        MsgSend(coid, "route?", 7, buf, sizeof buf);   /* waits for navd's reply */
        return 0;
    }
    int ch_map;
    read(pipefd[0], &ch_map, sizeof ch_map);
    printf("navd %d, mapd %d\n", navd, mapd);
    fflush(stdout);                                /* it never exits, so flush now */
    MsgReceive(ch_nav, buf, sizeof buf, NULL);     /* receive mapd's request... */
    int coid = ConnectAttach(0, mapd, ch_map, _NTO_SIDE_CHANNEL, 0);
    MsgSend(coid, "tile?", 6, buf, sizeof buf);    /* ...and, before replying, ask mapd */
    return 0;
}
```

Build it on the host and copy it in:

```
qcc -Vgcc_ntox86_64 -o deadlock deadlock.c
scp -i ~/qnx-vm/demo-key -P 2222 deadlock root@127.0.0.1:/data/home/root/
```

## 5. See it with pidin

On the target:

```
# cd /data/home/root
# ./deadlock &
navd 10592278, mapd 10604567
# pidin | grep deadlock
 10592278   1 ./deadlock                    10r SEND           10604567
 10604567   1 ./deadlock                    10r REPLY          10592278
```

Read it: navd (10592278) is SEND-blocked on mapd, meaning mapd has not received its message;
mapd is REPLY-blocked on navd, meaning navd received mapd's message and has not replied. Each
waits for the other. With two processes you can see it at a glance; on a real system with a
hundred processes you follow these chains by hand.

## 6. Find it automatically with blockmap

`blockmap` does that chase for you. Build it from https://github.com/Satvik-Verma/blockmap on
the host and copy it in:

```
git clone https://github.com/Satvik-Verma/blockmap.git && cd blockmap
make qnx
scp -i ~/qnx-vm/demo-key -P 2222 build/qnx-x86_64/blockmap root@127.0.0.1:/data/home/root/
```

On the target:

```
# ./blockmap
blockmap: 117 threads in 22 processes, 3 waiting on another thread or server

DEADLOCK: 2 threads can never run again
  deadlock (10592278-1) prio 10  sent, not yet received by deadlock (10604567-1)  for 4.1 s
  deadlock (10604567-1) prio 10  waiting for a reply from deadlock (10592278-1)  for 4.1 s

WAITING
  ksh (57351-1) prio 10  waiting for a reply from devc-ser8250 (49157): request held by the server, no thread working on it  for 555.4 s
# echo $?
1
```

The thread and process counts and the ids will differ on your image. The WAITING line is
normal: it is the shell on the serial console, whose read is held by the serial driver until
someone types. blockmap lists it because it is waiting on another process, but it is not in a
cycle, so it is not a problem.

Its exit status is 1 when it finds a deadlock or a priority inversion, so it can run in a
test script. Still in `/data/home/root`, `./blockmap -w 2 -o /data/hangs` watches quietly (it
creates the folder) and saves a snapshot and a report each time a new deadlock appears. Try
it: start it with `&`, run `./deadlock &` again, and after a few seconds `ls /data/hangs`
shows a `.snap` and a `.txt`. `blockmap -f` on the `.snap` analyses it later, on any computer
(`make build/blockmap` builds the Linux version in the clone).

## 7. How it works: thread state from /proc

Every process has a control file, `/proc/<pid>/ctl`. Opening it and asking
`DCMD_PROC_TIDSTATUS` returns one thread's status: its state (`STATE_SEND`, `STATE_REPLY`,
`STATE_MUTEX`...), its effective and real priority, and a `blocked` union that says what it is
waiting on. For SEND and REPLY that is the server's process id and channel id. Try it: save
this as `tidstatus.c`.

```c
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/procfs.h>
#include <sys/states.h>

static const char *state_name(int s)
{
    switch (s) {
    case STATE_RUNNING: return "RUNNING";
    case STATE_READY: return "READY";
    case STATE_RECEIVE: return "RECEIVE";
    case STATE_SEND: return "SEND";
    case STATE_REPLY: return "REPLY";
    case STATE_MUTEX: return "MUTEX";
    case STATE_JOIN: return "JOIN";
    case STATE_NANOSLEEP: return "NANOSLEEP";
    case STATE_SIGWAITINFO: return "SIGWAITINFO";
    default: return "other";
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s <pid>\n", argv[0]);
        return 2;
    }
    char path[64];
    snprintf(path, sizeof path, "/proc/%s/ctl", argv[1]);
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        perror(path);
        return 1;
    }
    procfs_status st;
    for (int tid = 1;; tid = st.tid + 1) {
        memset(&st, 0, sizeof st);
        st.tid = tid;               /* returns this thread, or the next higher one */
        if (devctl(fd, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) != EOK) break;
        printf("tid %d  %-8s prio %d", st.tid, state_name(st.state), st.priority);
        if (st.state == STATE_SEND || st.state == STATE_REPLY)
            printf("  waiting on pid %d chid %d", st.blocked.connect.pid, st.blocked.connect.chid);
        printf("\n");
    }
    close(fd);
    return 0;
}
```

Build it on the host, copy it in, and run it on each of the two deadlocked processes (the ids
`./deadlock` printed in step 5):

```
qcc -Vgcc_ntox86_64 -o tidstatus tidstatus.c
scp -i ~/qnx-vm/demo-key -P 2222 tidstatus root@127.0.0.1:/data/home/root/
```

On the target:

```
# ./tidstatus 10592278
tid 1  SEND     prio 10  waiting on pid 10604567 chid 1
# ./tidstatus 10604567
tid 1  REPLY    prio 10  waiting on pid 10592278 chid 1
```

That is the whole cycle in two lines: each process waits on the other's channel. blockmap
does this for every process in `/proc`, then follows the arrows.

Three things we found on QNX 8.0 that the documentation does not tell you:
- `last_chid` in the thread status reads -1 (the header marks it deprecated; the guide still lists
  it), so it no longer says which server thread received a client's message; you get the server process and channel.
- For a thread blocked on a mutex, `blocked.sync.id` is the address of the mutex's
  `__owner` word, 4 bytes into the `pthread_mutex_t` (pidin prints the start of the struct).
- That `__owner` word holds the owning thread id in bits 0-15 and the low 15 bits of the
  owner's process id in bits 16-30 (bit 31 marks waiters). Reading it from
  `/proc/<pid>/as` at `blocked.sync.id` tells you who holds the lock.

From here, a deadlock is a set of blocked threads that nothing outside the set can release,
and that is what blockmap computes.
