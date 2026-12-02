#!/usr/bin/env python3
"""blockmap-view: the visual view of blockmap, on the host. Python 3 standard library only.

Live, from a QNX target over ssh (runs `blockmap -j` there every few seconds):
    tools/vm.sh view                     # the QEMU image from tools/quickstart.sh
    tools/blockmap-view.py --ssh "ssh -p 2222 -i vm/key -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null root@127.0.0.1"
From files (a JSON report from `blockmap -j`, or a snapshot from `blockmap -s`, which is
analysed with the host build of blockmap):
    tools/blockmap-view.py report.json  snap1.txt ...
Then open http://127.0.0.1:8765/ (another port: --port N). The page (viewer/index.html) also works without this
helper: open it directly and drop a JSON report onto it.
SPDX-License-Identifier: Apache-2.0
"""
import argparse, http.server, json, os, shlex, subprocess, sys, threading, time

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
PAGE = os.path.join(ROOT, 'viewer', 'index.html')
HOST_BLOCKMAP = os.path.join(ROOT, 'build', 'blockmap')

state = {'mode': 'files', 'source': '', 'reports': [], 'error': None, 'seq': 0}
lock = threading.Lock()


def add_report(report, label):
    with lock:
        state['seq'] += 1
        state['reports'].append({'seq': state['seq'], 't': time.time(), 'label': label, 'report': report})
        del state['reports'][:-300]           # keep the last 300 polls (10 minutes at 2 s)
        state['error'] = None


def parse_output(out, rc, err='', via_ssh=False):
    if rc not in (0, 1):                      # 1 means "found a deadlock or inversion", not a failure
        last = ' '.join(err.strip().splitlines()[-2:])[:300]
        if via_ssh and rc == 255:             # ssh's own failure, not blockmap's
            raise RuntimeError(f'ssh could not reach the target: {last or "no message"}')
        raise RuntimeError(f'blockmap exited with {rc}' + (f': {last}' if last else ''))
    return json.loads(out)


def load_file(path):
    text = open(path, encoding='utf-8', errors='replace').read()
    if text.lstrip().startswith('{'):
        return json.loads(text)
    if text.lstrip().startswith('blockmap:'):
        # A text report (the flight recorder's .txt, or blockmap's screen output). The graph
        # needs the data: use the snapshot the recorder saved beside it.
        snap = os.path.splitext(path)[0] + '.snap'
        if os.path.exists(snap):
            print(f'blockmap-view: {os.path.basename(path)} is a text report; using {os.path.basename(snap)} saved with it', file=sys.stderr)
            return load_file(snap)
        sys.exit(f'{path} is a text report, which has no data to draw. Pass the .snap file the flight recorder '
                 'saved with it, a snapshot from blockmap -s, or the output of blockmap -j.')
    if not os.access(HOST_BLOCKMAP, os.X_OK):
        sys.exit(f'{path} is a snapshot; build the host blockmap first (make test), or pass blockmap -j output')
    r = subprocess.run([HOST_BLOCKMAP, '-j', '-f', path], capture_output=True, text=True)
    try:
        return parse_output(r.stdout, r.returncode, r.stderr)
    except (RuntimeError, ValueError) as e:
        sys.exit(f'{path} is not a blockmap -j report or a blockmap -s snapshot ({str(e)[:200]})')


def poll_ssh(ssh, remote, every):
    # BatchMode: never stop at a password or host-key question (there is no terminal to answer it).
    cmd = shlex.split(ssh)
    cmd = cmd[:1] + ['-o', 'BatchMode=yes'] + cmd[1:] + [remote]
    while True:
        try:
            r = subprocess.run(cmd, capture_output=True, text=True, timeout=max(10, every * 4), stdin=subprocess.DEVNULL)
            add_report(parse_output(r.stdout, r.returncode, r.stderr, via_ssh=True), 'live')
        except Exception as e:                # keep polling; the page shows the error
            msg = str(e)[:320]
            with lock:
                if msg != state['error']:
                    print(f'blockmap-view: {msg}', file=sys.stderr, flush=True)
                state['error'] = msg
        time.sleep(every)


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body, ctype):
        self.send_response(code)
        self.send_header('Content-Type', ctype)
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = self.path.split('?')[0]
        if path in ('/', '/index.html'):
            return self.send(200, open(PAGE, 'rb').read(), 'text/html; charset=utf-8')
        if path == '/api/reports':
            since = 0
            if '?since=' in self.path:
                try:
                    since = int(self.path.split('?since=')[1].split('&')[0])
                except ValueError:
                    since = 0
            with lock:
                body = {'mode': state['mode'], 'source': state['source'], 'error': state['error'],
                        'reports': [r for r in state['reports'] if r['seq'] > since]}
            return self.send(200, json.dumps(body).encode(), 'application/json')
        self.send(404, b'not found', 'text/plain')


def main():
    ap = argparse.ArgumentParser(description='Visual view of blockmap reports.')
    ap.add_argument('files', nargs='*', help='blockmap -j reports or blockmap -s snapshots')
    ap.add_argument('--ssh', help='ssh command for the target, e.g. "ssh -p 2222 -i vm/key root@127.0.0.1"')
    ap.add_argument('--remote', default='/data/home/root/blockmap -j', help='command run on the target')
    ap.add_argument('--every', type=float, default=2.0, help='seconds between live polls')
    ap.add_argument('--port', type=int, default=8765, help='local port for the page (default 8765)')
    a = ap.parse_args()
    if not a.ssh and not a.files:
        ap.error('give --ssh for live mode, or report/snapshot files')
    try:
        srv = http.server.ThreadingHTTPServer(('127.0.0.1', a.port), Handler)   # local only
    except OSError as e:
        sys.exit(f'blockmap-view: port {a.port} on this computer is not free ({e.strerror}). Choose another with --port N, for example --port {a.port + 1}.')
    for f in a.files:
        add_report(load_file(f), os.path.basename(f))
        state['source'] = state['source'] or ', '.join(os.path.basename(x) for x in a.files)
    if a.ssh:
        state['mode'], state['source'] = 'live', a.remote
        threading.Thread(target=poll_ssh, args=(a.ssh, a.remote, a.every), daemon=True).start()
    print(f'blockmap-view: http://127.0.0.1:{a.port}/  ({state["mode"]}; Ctrl+C to stop)', flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == '__main__':
    main()
