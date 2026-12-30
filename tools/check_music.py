"""Fast forward's own sound driver (src/hooks/ff_music.c) against the game's: run a frame to each of the game's, every
sound slot, driver variable and sound register must be the same after every frame. No sound, no window; about a minute.
  python tools/check_music.py ROM [--exe dwm-headless] STATE_OR_RECORDING...   (a recording: NAME.inputs; a state: random play)"""
import argparse, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
a = argparse.ArgumentParser(); a.add_argument('rom'); a.add_argument('files', nargs='+'); a.add_argument('--exe', default='build-win/dwm-headless.exe'); a.add_argument('--frames', default='3000'); a.add_argument('--jobs', type=int, default=8); a.add_argument('--app', help='dwm-thor.exe: its sound in fast forward too'); a.add_argument('--out', default='local/check_music'); a = a.parse_args(); a.exe = os.path.abspath(a.exe); a.app = a.app and os.path.abspath(a.app)
def one(j):
    f, hooks = j
    args = ['--replay', f[:-7]] if f.endswith('.inputs') else ['--state-in', f, '--random', '10:7', '--frames', a.frames]
    if hooks == 'on': args += ['--hooks', 'on', '--only', 'verified']
    try: r = subprocess.run([a.exe, a.rom] + args, env=dict(os.environ, HEADLESS_MUSIC='1'), capture_output=True, text=True, timeout=300)
    except subprocess.TimeoutExpired: return f, hooks, None, None, 'timeout'
    m = re.search(r'music: (\d+) frames differ, the sound started again (\d+) times', r.stdout)
    return f, hooks, int(m[1]) if m else None, int(m[2]) if m else 0, '\n'.join(l for l in r.stdout.splitlines() if l.startswith('music: frame'))[:400] or r.stderr[-200:]
bad = n = pieces = 0
with ThreadPoolExecutor(a.jobs) as e:
    for f, h, d, p, t in e.map(one, [(f, h) for f in a.files for h in (('on',) if f.endswith('.inputs') else ('off', 'on'))]):
        n += 1; pieces += p or 0
        if d != 0: bad += 1; print('FAIL', f, h, d, t)
print(f'{n} runs, {pieces} pieces of music, {bad} wrong')
if a.app:
    # what the app plays from the first state at each speed, at 60 pictures a second by a made-up clock, against x1: a thirtieth
    # of a second at a time, by its spectrum (the wave's phase moves by less than a frame)
    import shutil, numpy as np
    state = [f for f in a.files if not f.endswith('.inputs')][0]
    def play(j):
        name, args = j; d = os.path.abspath(f'{a.out}/{name}'); shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
        open(d + '/settings.ini', 'w').write('start_screen=0\nresume=0\ndiorama=0\n')
        r = subprocess.run([a.app, a.rom, '--data', d, '--size', '480x432', '--pace', '60', '--state', state] + args + ['--shot', '900:' + d + '/end.png'], timeout=120, capture_output=True,
                           env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_SOUND_OUT=d + '/sound.pcm', USERPROFILE=d, APPDATA=d))
        m = np.fromfile(d + '/sound.pcm', np.int16).reshape(-1, 2).mean(1); m = m[:len(m) // 1600 * 1600].reshape(-1, 1600)
        return np.log1p(np.abs(np.fft.rfft((m - m.mean(1, keepdims=True)) * np.hanning(1600), axis=1))[:, :300] / 500)
    J = [('x1', [])] + [(f'x{h / 2:g}', ['--command', f'60:{1000 + h}']) for h in (3, 4, 8)] + [('x4_then_off', ['--command', '60:1008', '--command', '1000:1000'])]
    with ThreadPoolExecutor(5) as e: S = dict(zip([j[0] for j in J], e.map(play, J)))
    cos = lambda x, y: float(x @ y / (np.linalg.norm(x) * np.linalg.norm(y) + 1e-9))
    for k in list(S)[1:]:
        v = [max(cos(S['x1'][q], b) for q in range(max(0, i - 6), min(len(S['x1']), i + 7))) for i, b in enumerate(S[k])]
        good = len(v) > 400 and min(v) > 0.9; bad += not good; print(('ok   ' if good else 'FAIL ') + f"{k}: like x1's music, {np.mean(v):.3f} on average, {min(v):.3f} at the worst")
sys.exit(bad > 0)
