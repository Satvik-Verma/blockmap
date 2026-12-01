#!/usr/bin/env python3
"""Record real terminal sessions on the QNX VM as asciicast v2 files.

Each scene opens a fresh interactive shell on the VM over ssh (through a pseudo-terminal),
types its commands at a human pace and records every byte that comes back, with timing.
Nothing is edited afterwards. Usage: tools/rec.py [scene ...]   (default: all)
"""
import json, os, pty, random, select, struct, subprocess, sys, termios, fcntl, time

COLS, ROWS = 128, 26
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "demo", "casts")
KEY = os.environ.get("VM_KEY", os.path.join(HERE, "..", "vm", "key"))
if not os.path.exists(KEY):
    sys.exit(f"no ssh key at {KEY}: set VM_KEY (never type a password into the recording)")
PORT = os.environ.get("VM_PORT", "2222")
SSH = ["ssh", "-tt", "-i", KEY, "-p", PORT, "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null",
       "-o", "LogLevel=ERROR", "root@127.0.0.1"]
SHELL = "cd /data/home/root && ENV=/dev/null PS1='# ' TERM=xterm exec sh -i"

# (command typed, seconds to wait after Enter)
SCENES = {
    "pidin":      [("./demo_deadlock &", 1.5), ("pidin | grep demo_", 2.5)],
    "deadlock":   [("./demo_deadlock &", 1.5), ("./blockmap", 3.0)],
    "mutex":      [("./demo_mutex &", 1.5), ("./blockmap", 3.0)],
    "inversion":  [("./demo_inversion &", 2.5), ("on -p 60 ./blockmap", 3.0)],
    "inherit":    [("./demo_inversion inherit &", 2.5), ("on -p 60 ./blockmap", 3.0)],
    "bottleneck": [("./demo_bottleneck &", 3.0), ("./blockmap", 3.0)],
    "live":       [("./demo_bottleneck &", 0.3), ("on -p 60 ./blockmap -w 1", 7.5), ("^C", 0.8)],
    "stress":     [("./demo_stress &", 2.5), ("on -p 60 ./blockmap -w 2", 4.5), ("^C", 0.8)],
    "recorder":   [("rm -rf /tmp/hangs; mkdir /tmp/hangs; on -p 60 ./blockmap -w 1 -o /tmp/hangs &", 1.5),
                   ("./demo_mutex &", 3.5), ("ls /tmp/hangs", 1.0), ("./blockmap -f /tmp/hangs/*.snap", 2.5)],
    "system":     [("./blockmap; echo \"exit status $?\"", 3.0), ("./demo_mutex & sleep 1; ./blockmap -j | head -c 160; echo; ./blockmap >/dev/null; echo \"exit status $?\"", 3.5)],
}
CLEANUP = "slay -f -Q demo_deadlock demo_mutex demo_inversion demo_bottleneck demo_stress blockmap >/dev/null 2>&1; true"


def ssh_run(cmd):
    subprocess.run(["ssh"] + SSH[2:] + [cmd], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, check=False)


def record(name, steps, rnd):
    ssh_run(CLEANUP)
    pid, fd = pty.fork()
    if pid == 0:
        os.execvp("ssh", SSH + [SHELL])
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", ROWS, COLS, 0, 0))
    events, t0 = [], None

    def pump(seconds):
        nonlocal t0
        end = time.monotonic() + seconds
        while True:
            left = end - time.monotonic()
            if left <= 0:
                return
            r, _, _ = select.select([fd], [], [], left)
            if r:
                try:
                    data = os.read(fd, 65536)
                except OSError:
                    return
                if not data:
                    return
                if t0 is not None:
                    events.append([round(time.monotonic() - t0, 4), "o", data.decode("utf-8", "replace")])

    pump(4.0)                    # login and the shell's start-up, not recorded
    t0 = time.monotonic()
    os.write(fd, b"\r")          # a fresh prompt as the first frame
    pump(0.8)
    for cmd, wait in steps:
        if cmd == "^C":                  # end a live view the way a person would
            os.write(fd, b"\x03")
            pump(wait)
            continue
        for ch in cmd:
            os.write(fd, ch.encode())
            pump(0.035 + rnd.random() * 0.05)
        pump(0.25)
        os.write(fd, b"\r")
        pump(wait)
        if cmd.endswith("&"):            # the demo prints a line after the prompt: give a fresh one
            os.write(fd, b"\r")
            pump(0.6)
    t0 = None                            # stop recording before leaving the shell
    os.write(fd, b"exit\r")
    pump(1.0)
    try:
        os.kill(pid, 9)
    except ProcessLookupError:
        pass
    os.waitpid(pid, 0)
    ssh_run(CLEANUP)
    header = {"version": 2, "width": COLS, "height": ROWS, "timestamp": int(time.time()),
              "title": f"blockmap demo: {name} (QNX SDP 8.0, x86_64 QEMU)", "env": {"TERM": "xterm"}}
    path = os.path.join(OUT, f"{name}.cast")
    with open(path, "w") as f:
        f.write(json.dumps(header) + "\n")
        for e in events:
            f.write(json.dumps(e) + "\n")
    print(f"{name}: {len(events)} events, {events[-1][0] if events else 0:.1f} s -> {path}")


def main():
    os.makedirs(OUT, exist_ok=True)
    names = sys.argv[1:] or list(SCENES)
    rnd = random.Random(7)
    for n in names:
        record(n, SCENES[n], rnd)


if __name__ == "__main__":
    main()
