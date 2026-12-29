"""Real mpv, real local pipe and real database. Run on an isolated build in out/."""
import argparse
import json
import sqlite3
import subprocess
import time
import uuid
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("directory", type=Path)
parser.add_argument("first", type=Path)
parser.add_argument("second", type=Path)
parser.add_argument("--policy", action="store_true", help="exercise the plugin gate with the writer enabled")
args = parser.parse_args()
root = args.directory.resolve()
assert root.is_relative_to(Path(__file__).resolve().parents[2] / "out")
assert (root / "app/mpv.id").is_file()
first, second = args.first.resolve(strict=True), args.second.resolve(strict=True)
db = root / 'Data/pottrace.db'


def rows(table):
    if not db.exists():
        return []
    conn = sqlite3.connect(db.as_uri() + '?mode=ro', uri=True)
    try:
        if not conn.execute("select 1 from sqlite_master where type='table' and name=?", (table,)).fetchone():
            return []  # the first start can still be creating the schema
        return [json.loads(r[0]) for r in conn.execute(f'SELECT Payload FROM {table} ORDER BY rowid')]
    finally:
        conn.close()


def send(*args):
    ipc.write(json.dumps(dict(command=args, request_id=1)).encode() + b'\n')
    while True:
        response = json.loads(ipc.readline())
        if response.get('request_id') == 1:
            assert response['error'] == 'success', response
            return response.get('data')


def wait_until(condition, timeout=5):
    start = time.monotonic()
    while not condition():
        if time.monotonic() - start > timeout:
            raise AssertionError("condition not reached")
        time.sleep(.04)


def current():
    try:
        return Path(send('get_property', 'path'))
    except AssertionError:
        return None


def recording(path):
    # Switching can discard a short session before the next one is written.
    sessions = rows('Session')
    return len(sessions) > before and Path(sessions[-1]['SourcePath']) == path


def play(seconds, rate_change=False):
    send('set_property', 'pause', False)
    start = time.monotonic()
    if rate_change:
        time.sleep(2.5)
        send('set_property', 'speed', 1.25)
    time.sleep(max(0, start + seconds - time.monotonic()))
    send('set_property', 'pause', True)
    return round((time.monotonic() - start) * 1000)


before = len(rows('Session'))
pipe = r'\\.\pipe\PotTrace-Test-' + uuid.uuid4().hex
proc = subprocess.Popen([root / 'mpv.exe', '--vo=null', '--ao=null', '--pause', '--no-osc',
                         '--input-ipc-server=' + pipe, '--', first, second], cwd=root)
try:
    for _ in range(200):
        try:
            ipc = open(pipe, 'r+b', buffering=0)
            break
        except OSError:
            time.sleep(.05)
    else:
        raise RuntimeError('no mpv server')
    with ipc:
        wait_until(lambda: current() == first)
        wait_until(lambda: len(rows('Session')) == before + 1, timeout=12)
        if args.policy:
            # Change the plugin's policy independently. The already running host
            # still accepts events, so writer-side filtering cannot mask leakage.
            policy = root / 'Data/capture-policy.json'
            def change(enabled, paused, revision):
                temp = policy.with_suffix('.new')
                temp.write_text(json.dumps(dict(Enabled=enabled, RecordingPaused=paused,
                                                Revision=revision)), encoding="ascii")
                temp.replace(policy)
                time.sleep(.45)
            change(True, True, 2)
            stamp = rows('Session')[-1]['StayMs']
            send('playlist-next', 'force')
            wait_until(lambda: current() == second)
            time.sleep(.8)
            assert rows('Session')[-1]['StayMs'] == stamp, "paused plugin still emitted media events"
            change(False, False, 3)
            assert rows('Session')[-1]['StayMs'] == stamp, "disabled plugin sampled media"
            change(True, False, 4)
            wait_until(lambda: recording(second))
            assert rows('Session')[-1]['StayMs'] < 1000
            send('playlist-prev', 'force')
            wait_until(lambda: current() == first)
            wait_until(lambda: recording(first))
            print('PASS source pause, disable, switch and resume')
        time.sleep(1.2)
        assert not rows('Session')[-1]['PlayedMs']
        expected = play(6.3, True)
        time.sleep(.4)
        send('seek', 0, 'absolute+exact')
        send('set_property', 'speed', 1.0)
        time.sleep(.45)
        expected += play(5.8)
        time.sleep(.45)
        assert len(rows('Session')) == before + 1, 'queued video was counted'
        send('playlist-next', 'force')
        wait_until(lambda: current() == second)
        wait_until(lambda: len(rows('Session')) == before + 2)
        time.sleep(10.4)  # paused dwell alone makes a valid opening
        send('loadfile', str(first), 'append')
        end = send('get_property', 'duration')
        send('seek', end - .8, 'absolute+exact')
        send('set_property', 'pause', False)
        wait_until(lambda: current() == first)
        wait_until(lambda: len(rows('Session')) == before + 3)
        last = rows('Session')[-1]
        assert Path(last['SourcePath']) == first and not last['IsValid']
        assert last['MediaEpoch'] not in {s['MediaEpoch'] for s in rows('Session')[-3:-1]}
        time.sleep(.3)
        ipc.write(b'{"command":["quit"]}\n')
    assert proc.wait(timeout=6) == 0
finally:
    if proc.poll() is None:
        proc.terminate()
        proc.wait()
time.sleep(.5)
new = rows('Session')[before:]
assert len(new) == 2, len(new)  # closed short openings are discarded
session = new[0]
segments = [s for s in rows('Segment') if s['SessionId'] == session['SessionId']]
events = [e['Kind'] for e in rows('TimelineEvent') if e['SessionId'] == session['SessionId']]
print('sessions', [(s['StayMs'], s['PlayedMs'], s['IsValid'], s['EndReason']) for s in new])
print('expected played', expected, 'segments', [(s['StartMs'],s['EndMs'],s['PlayedMs']) for s in segments], events)
assert [Path(s['SourcePath']) for s in new] == [first,second]
assert len(set(s['MediaEpoch'] for s in new)) == 2
assert [s['IsValid'] for s in new] == [True,True]
assert 0 < new[1]['PlayedMs'] < 1200 and new[1]['EndReason'] == 'Completed'
assert all(s['EndedUtc'] for s in new)
assert abs(session['PlayedMs']-expected) < 240
assert session['StayMs'] - session['PlayedMs'] > 2000
assert len(segments) == 2 and all(s['StartMs'] < 200 and s['PlayedMs'] > 5000 for s in segments)
assert 'RateChanged' in events and 'Seeked' in events and 'Paused' in events
