#!/usr/bin/env python3
"""Tests for tools/blockmap-view.py (the host helper of the visual view). Needs build/blockmap
(make test builds it). Runs the helper on test snapshots and reads its API like the page does.
SPDX-License-Identifier: Apache-2.0"""
import json, os, socket, subprocess, sys, time, urllib.error, urllib.request

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
fails = 0


def check(cond, what):
    global fails
    print(('ok   ' if cond else 'FAIL ') + what)
    fails += 0 if cond else 1


with socket.socket() as so:            # a free local port
    so.bind(('127.0.0.1', 0))
    port = so.getsockname()[1]
snaps = [os.path.join(ROOT, 'tests/snapshots', f) for f in ('deadlock3.snap', 'inversion.snap', 'clean.snap')]
p = subprocess.Popen([sys.executable, os.path.join(ROOT, 'tools/blockmap-view.py'), '--port', str(port), *snaps],
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
try:
    data = None
    for _ in range(50):
        try:
            data = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/api/reports'))
            break
        except OSError:
            time.sleep(0.1)
    check(data is not None, 'helper starts and answers')
    reps = data['reports']
    check(data['mode'] == 'files' and len(reps) == 3, 'three snapshots analysed and served')
    check(reps[0]['report']['deadlocked_threads'] > 0, 'deadlock snapshot reports a deadlock')
    check(reps[1]['report']['inversions'] == 1 and any('inversion_behind' in w for w in reps[1]['report']['waits']),
          'inversion snapshot carries the thread it is stuck behind')
    check(reps[2]['report']['ok'] is True, 'clean snapshot is ok')
    newer = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port}/api/reports?since=2'))['reports']
    check([r['seq'] for r in newer] == [3], 'since= returns only newer reports')
    page = urllib.request.urlopen(f'http://127.0.0.1:{port}/').read().decode()
    script = page.split('<script>')[1].replace('http://www.w3.org/2000/svg', '')
    check('<title>blockmap-view</title>' in page and 'http://' not in script and 'https://' not in script,
          'page is served and loads nothing from the network')
    try:
        urllib.request.urlopen(f'http://127.0.0.1:{port}/README.md')
        check(False, 'other paths are refused')
    except urllib.error.HTTPError as e:
        check(e.code == 404, 'other paths are refused')
    check('deadlock_group' in page and 'separate deadlocks' in page, 'the page lists unrelated deadlocks apart')
    # While the helper holds the port: a second one says so and names --port, no traceback.
    view = [sys.executable, os.path.join(ROOT, 'tools/blockmap-view.py')]
    r = subprocess.run([*view, '--port', str(port), snaps[0]], capture_output=True, text=True, timeout=20)
    check(r.returncode == 1 and '--port' in r.stderr and 'Traceback' not in r.stderr, 'a busy port is explained, with --port')
    # The flight recorder's text report: the view uses the snapshot saved beside it.
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        subprocess.run([os.path.join(ROOT, 'build/blockmap'), '-f', snaps[0], '-o', d], capture_output=True)
        txt = [os.path.join(d, f) for f in os.listdir(d) if f.endswith('.txt')]
        check(len(txt) == 1, 'the recorder saved a text report')
        with socket.socket() as so:
            so.bind(('127.0.0.1', 0))
            port2 = so.getsockname()[1]
        q = subprocess.Popen([*view, '--port', str(port2), txt[0]], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        got = None
        for _ in range(50):
            try:
                got = json.load(urllib.request.urlopen(f'http://127.0.0.1:{port2}/api/reports'))
                break
            except OSError:
                time.sleep(0.1)
        q.terminate()
        check(got is not None and got['reports'][0]['report']['deadlocked_threads'] > 0, "the recorder's .txt opens through its .snap")
        alone = os.path.join(d, 'alone.txt')
        open(alone, 'w').write(open(txt[0]).read())
        r = subprocess.run([*view, '--port', str(port2), alone], capture_output=True, text=True, timeout=20)
        check(r.returncode == 1 and '.snap' in r.stderr and 'Traceback' not in r.stderr, 'a text report with no snapshot is explained')
        junk = os.path.join(d, 'junk.snap')
        open(junk, 'w').write('junk\n')
        r = subprocess.run([*view, '--port', str(port2), junk], capture_output=True, text=True, timeout=20)
        check(r.returncode == 1 and 'Traceback' not in r.stderr, 'a file that is neither report nor snapshot is explained')
finally:
    p.terminate()
print(f'view: {"all checks passed" if not fails else str(fails) + " failed"}')
sys.exit(1 if fails else 0)
