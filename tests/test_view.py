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
finally:
    p.terminate()
print(f'view: {"all checks passed" if not fails else str(fails) + " failed"}')
sys.exit(1 if fails else 0)
