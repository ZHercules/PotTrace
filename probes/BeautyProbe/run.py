"""Run a synthetic offline check, or an opt-in experiment in an isolated account."""
import argparse
import ctypes
import json
import os
from pathlib import Path
import site
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT/'out'
sys.path.insert(0, str(ROOT/'probes/PotPlayerProbe'))
sys.path.insert(0, str(ROOT/'probes/DirectShowProbe'))
from probe_tools import TOOLS
site.addsitedir(str(TOOLS/'python'))

import imageio_ffmpeg
from PIL import Image
from pattern import make_video, read
from probe import ProbeShader, Sample, check_target, measure


def offline(case, fps):
    video = case/'pattern.mp4'
    make_video(video, fps, 1)
    raw = subprocess.run([imageio_ffmpeg.get_ffmpeg_exe(), '-loglevel','error','-i',str(video),
                          '-vf','scale=480:270','-pix_fmt','rgb24','-f','rawvideo','-'],
                         stdout=subprocess.PIPE, timeout=30, check=True).stdout
    size = 480*270*3
    if len(raw) != fps*size:
        raise ValueError('incorrect decoded frame count')
    for i in range(fps):
        sample = read(Image.frombytes('RGB', (480,270), raw[i*size:(i+1)*size]))
        if sample.frame != i or abs(sample.delta) > 4:
            raise ValueError('test video did not survive encoding')
    for level in (0,32,64,96):
        (case/f'signal-{level}.hlsl').write_bytes(ProbeShader.source(level))
    return dict(fixture_verified=True, decoded_frames=fps, signal_passed=None)


def target(args):
    from registry_profile import user_sid
    descriptor = json.loads(args.descriptor.read_text(encoding='utf-8-sig'))
    exe = check_target(OUT, args.player, descriptor, user_sid())
    version = sys.getwindowsversion()
    if version.build < 22000 or version.product_type != 1:
        raise ValueError('Windows 11 workstation required')
    import win32api
    import psutil
    info = win32api.GetFileVersionInfo(str(exe.parent/'PotPlayer64.dll'), '\\')
    if (info['FileVersionMS'], info['FileVersionLS']) != (1 << 16 | 7, 23172 << 16):
        raise ValueError('expected PotPlayer 1.7.23172.0')
    shaders = exe.parent / 'PxShader'
    if not shaders.is_dir() or shaders.resolve() != shaders or shaders.is_junction():
        raise ValueError('a local PxShader folder is required')
    if list(shaders.glob('PotTraceCalibration*.txt')):
        raise ValueError('previous calibration shader still present')
    if any((p.info['name'] or '').lower() in {'potplayermini64.exe','potplayer64.exe','pottrace.exe'}
           for p in psutil.process_iter(['name'])):
        raise ValueError('close other players and PotTrace in the isolated environment')
    if list((exe.parent/'Extension/Playback/Statistics').glob('*PotTrace*')):
        raise ValueError('use a clean isolated copy without statistics for this experiment')
    return exe


def live(case, args, report):
    exe = target(args)
    import win32api
    import win32gui
    import win32process
    import winreg
    from PIL import ImageGrab
    from player_startup import wait_for_player_window
    from run_collector_probe import send
    from window_probe import windows

    ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    video = case/'pattern.mp4'
    make_video(video, args.fps)
    env = {k:v for k,v in os.environ.items() if not k.startswith('POTTRACE_')}
    env['WEBVIEW2_USER_DATA_FOLDER'] = str(case/'webview')
    player = hwnd = None
    start = {}
    rows = []
    target(args)
    writer = ProbeShader(exe.parent/'PxShader/PotTraceCalibration.txt')

    def owned():
        return (player is not None and player.poll() is None and hwnd and win32gui.IsWindow(hwnd)
                and win32process.GetWindowThreadProcessId(hwnd)[1] == player.pid
                and win32gui.GetClassName(hwnd) == 'PotPlayer64')

    def visible():
        if not owned() or win32gui.IsIconic(hwnd) or win32gui.GetForegroundWindow() != hwnd:
            raise ValueError('player lost focus or exited')
        left, top, right, bottom = win32gui.GetClientRect(hwnd)
        x,y = win32gui.ClientToScreen(hwnd, (left,top))
        bbox = x,y,x+right,y+bottom
        monitor = win32api.GetMonitorInfo(win32api.MonitorFromWindow(hwnd, 2))['Monitor']
        full = (x <= monitor[0] and y <= monitor[1] and bbox[2] >= monitor[2] and bbox[3] >= monitor[3])
        if full != args.fullscreen:
            raise ValueError('unexpected presentation layout')
        return bbox

    def sample():
        bbox = visible()
        state = send(hwnd,0x400,0x5006)
        position = send(hwnd,0x400,0x5004)
        picture = ImageGrab.grab(bbox=bbox, all_screens=True)
        reading = read(picture)
        if visible() != bbox or send(hwnd,0x400,0x5006) != state:
            raise ValueError('window or playback state changed during observation')
        return Sample(state,position,reading.frame,reading.delta)

    def reload_signal(level):
        visible()
        writer.write(level)
        visible()
        # The operator binds F8 to "Reload Pixel Shader list" in this account.
        # Never send global keystrokes, pause, step, seek or playback commands.
        win32gui.PostMessage(hwnd, 0x100, 0x77, 0x00420001)
        win32gui.PostMessage(hwnd, 0x101, 0x77, 0xC0420001)

    try:
        player = subprocess.Popen([str(exe),str(video),'/new'],cwd=exe.parent,env=env)
        hwnd = wait_for_player_window(player, lambda: dict(windows=windows(player.pid)), start, lambda _: None)
        print('Select PotTraceCalibration as the only pre-resize shader in this test account.\n'
              'Confirm D3D11, original decode mode, F8 bound to Reload Pixel Shader list.\n'
              f'Prepare {args.mode} mode. After confirmation focus the player within 5 seconds.',
              file=sys.stderr)
        if input('Type READY to measure: ').strip() != 'READY':
            raise ValueError('cancelled before measurement')
        time.sleep(5)
        visible()
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,r'Software\DAUM\PotPlayerMini64\Settings') as key:
            if winreg.QueryValueEx(key,'VideoRen2') != (15,winreg.REG_DWORD):
                raise ValueError('D3D11 profile not confirmed')
        if abs(send(hwnd,0x400,0x5002) - 45000) > 100:
            raise ValueError('unexpected media duration')
        result = measure(args.mode,reload_signal,sample,rows,hold=args.hold)
    finally:
        try:
            if owned():
                win32gui.PostMessage(hwnd,0x10,0,0)
            if player is not None:
                report['player_exit'] = player.wait(timeout=12)
        finally:
            (case/'observations.json').write_text(json.dumps(rows,indent=2),encoding='utf-8')
            if player is None or player.poll() is not None:
                writer.remove()
            else:
                report['cleanup_pending'] = True
    if report['player_exit'] != 0:
        raise ValueError('player did not exit cleanly')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode',choices=['offline','check','paused','playing'])
    parser.add_argument('--fps',type=int,choices=[30,60],default=30)
    parser.add_argument('--hold',type=int,choices=[10,60],default=10)
    parser.add_argument('--fullscreen',action='store_true')
    parser.add_argument('--player',type=Path,help='disposable player directory under out/')
    parser.add_argument('--descriptor',type=Path,help='registry_profile.py --fixture-description file')
    args = parser.parse_args()
    if args.mode != 'offline' and not (args.player and args.descriptor):
        parser.error('live modes require --player and --descriptor')
    OUT.mkdir(exist_ok=True)
    case = Path(tempfile.mkdtemp(prefix='beauty-probe-',dir=OUT))
    report = dict(mode=args.mode,fps=args.fps,fullscreen=args.fullscreen,case=case.name,
                  hold=args.hold if args.mode == 'paused' else None,signal_passed=None,
                  deployment_eligible=False,player_integration_verified=False)
    try:
        if args.mode == 'offline':
            report.update(offline(case,args.fps))
        elif args.mode == 'check':
            target(args)
            report['preflight'] = True
        else:
            report.update(live(case,args,report))
        return 0
    except Exception as error:
        if args.mode in ('playing','paused'):
            report['signal_passed'] = False
        report['error'] = str(error) if isinstance(error,ValueError) else type(error).__name__
        return 1
    finally:
        (case/'result.json').write_text(json.dumps(report,indent=2), encoding='utf-8')
        print(json.dumps(report))


if __name__ == '__main__':
    raise SystemExit(main())
