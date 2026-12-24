"""The features for one screen (12-23: src/app/overlays.h, states_page.h, controls.h) on copies: fast forward's and auto
battle's buttons (one press flips once, held or trembling), older versions' button lists, rewind's history only with a
button, when the minimap and the battle icons show, the Save states window by keys, controller and mouse.
Hidden and silent, about a minute; exit 1 on a failure. Pictures: local/check_single.
  python tools/check_single.py [--exe FILE]"""
import argparse, os, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from PIL import Image, ImageChops
a = argparse.ArgumentParser(); a.add_argument('--exe', default='build-win/dwm-thor.exe'); a = a.parse_args()
EXE = os.path.abspath(a.exe); W = os.path.abspath('local/check_single').replace('\\', '/')
if b'--hidden' not in open(EXE, 'rb').read(): sys.exit('this program does not know --hidden: a window would open on the desktop')
FLOOR, BATTLE, ROOM = 'local/hd2d/enc_6700.state', 'local/hd2d/battle1.state', 'local/hd2d/throne.state'
shutil.rmtree(W, ignore_errors=True); os.makedirs(W)
rd = lambda p: open(p, 'rb').read()
res = []
def ok(n, w, v): res.append((n, w, bool(v)))
def go(name, state, args=(), ini='', end=60, size='1280x720', keep=False):
    d = f'{W}/{name}'
    if not keep:
        os.makedirs(d); open(d + '/settings.ini', 'w').write('start_screen=0\nresume=0\n' + ini)
    r = subprocess.run([EXE, 'local/dwm.gbc', '--data', d, '--size', size] + (['--state', state] if state else []) + [str(x) for x in args] + ['--shot', f'{end}:{d}/end.png'],
                       env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_HELD_TRACE='1', USERPROFILE=d, APPDATA=d), capture_output=True, text=True, timeout=100)
    if r.returncode: print(name, 'exit', r.returncode, r.stderr[-300:])
    sw = [l.split() for l in r.stderr.splitlines() if l.startswith('switch')]
    return d, [(int(x[1]), int(x[3]), int(x[5]), int(x[7])) for x in sw]     # frame, fast forward, auto battle, rewind's history
def binds(d): return {k: v for k, v in (l.split('=') for l in rd(d + '/settings.ini').decode().split()) if k[:4] in ('pad_', 'key_')}
def press(f, name, hold=4): return ['--pad-press', f'{f}:0:{name}:{hold}']
def keys(*names, at=30, step=12): return [y for i, n in enumerate(names) if n for y in ('--key', f'{at + step * i}:{n}')]
PAD = ['--pad', 'xbox']
flips = lambda s, k: sum(x[k] != y[k] for x, y in zip(s, s[1:]))
last = lambda s, k: s[-1][k]
def t_ff():
    for nm, st in (('floor', FLOOR), ('battle', BATTLE)):
        _, s = go('ff_hold_' + nm, st, PAD + press(20, 'lefttrigger', 300), end=400); ok('fast forward', f'{nm}: held for 300 frames, one step', flips(s, 1) == 1 and last(s, 1) == (3 if nm == 'floor' else 8))
        _, s = go('ff_steps_' + nm, st, PAD + [y for i in range(5) for y in press(20 + 20 * i, 'lefttrigger')], end=200); ok('fast forward', f'{nm}: a press a step', [x[1] for x in s] == ([0, 3, 4, 8, 0, 3] if nm == 'floor' else [0, 8, 0, 8, 0, 8]) or print(s))
    # a finger resting on the trigger's edge: over the line, a little under it, over again
    hover = [y for i in range(20) for y in press(20 + 6 * i, f'lefttrigger={(12500, 11000, 12100, 9000)[i % 4]}', 6)]
    _, s = go('ff_hover', FLOOR, PAD + hover, end=200); ok('fast forward', 'a trigger trembling at its edge flips once', flips(s, 1) == 1)
    _, s = go('ff_key', FLOOR, keys('Tab')); ok('fast forward', 'Tab turns it on', last(s, 1) == 3)
    d, s = go('ff_own', BATTLE, keys('Tab'), 'ff_speed=3\n'); ok('fast forward', 'a battle has the speed of the setting', last(s, 1) == 6)
    d, s = go('ff_into', 'local/hd2d/enc_6740.state', keys('Tab') + keys('Tab', at=400) + keys('Tab', at=430), end=500); ok('fast forward', 'a speed from the field goes on into the battle, a press there turns it off, the next has the battles\' speed', [x[1] for x in s] == [0, 3, 0, 8] or print(s))
    _, s = go('ff_start', FLOOR); ok('fast forward', 'off when the game opens', last(s, 1) == 0 and last(s, 2) == 0)
    # the card: while it runs, x1 for a second when it goes off (at 60 pictures a second), then gone
    for hd in (0, 1, 2):
        ini = f'hd2d={hd}\nminimap=0\nparty_cards=0\n'; box = (1040, 0, 1280, 110)
        shots = [go(f'ff_card{hd}_{n}_{e}', FLOOR, ['--pace', 60] + [y for i in range(n) for y in ('--key', f'{20 + 8 * i}:Tab')], ini, e)[0] for n, e in ((0, 60), (1, 60), (4, 70), (4, 130), (0, 130))]
        ok('fast forward', f'display {hd}: the card is there at x1.5', diff(shots[0], shots[1], box) > 0.05); ok('fast forward', f'display {hd}: x1 just after it goes off', diff(shots[0], shots[2], box) > 0.05); ok('fast forward', f'display {hd}: gone a second later', diff(shots[3], shots[4], box) < 0.02)
    _, s = go('ff_moved', FLOOR, PAD + press(20, 'lefttrigger') + press(60, 'leftstick', 40), 'pad_ff=7,-1\npad_auto=101,-1\n', end=140); ok('fast forward', 'on another button', flips(s, 1) == 1 and s[-1][0] >= 55)
def t_auto():
    _, s = go('au_hold', BATTLE, PAD + press(20, 'righttrigger', 200), end=300); ok('auto battle', 'held: one flip', flips(s, 2) == 1 and last(s, 2) == 1)
    _, s = go('au_off', BATTLE, PAD + press(20, 'righttrigger') + press(80, 'righttrigger'), end=120); ok('auto battle', 'pressed again: off', flips(s, 2) == 2 and last(s, 2) == 0)
    _, s = go('au_field', FLOOR, PAD + press(20, 'righttrigger'), end=60); ok('auto battle', 'nothing outside a battle', last(s, 2) == 0)
    _, s = go('au_key', BATTLE, keys('R')); ok('auto battle', 'R turns it on', last(s, 2) == 1)
def t_old():
    d, s = go('old_default', FLOOR, PAD); ok('older settings', 'no list of their own: rewind keeps no history', last(s, 3) == 0)
    cases = [('pad_a=0,3\npad_rewind=100,-1\npad_ff=101,-1\n', 'the old buttons: L2 fast forward, R2 auto battle', {'pad_rewind': '-1,-1', 'pad_auto': '101,-1', 'pad_ff': '100,-1'}, 0),
             ('pad_a=0,3\npad_rewind=7,-1\npad_ff=101,-1\n', 'rewind on L3 stays', {'pad_rewind': '7,-1', 'pad_auto': '101,-1', 'pad_ff': '100,-1'}, 1),
             ('pad_a=0,3\npad_rewind=100,7\npad_ff=101,8\npad_flag=-1,-1\n', 'second buttons stay', {'pad_rewind': '7,-1', 'pad_auto': '101,-1', 'pad_ff': '100,8'}, 1),
             ('pad_a=0,3\npad_rewind=100,-1\npad_ff=7,-1\n', 'fast forward on L3 stays', {'pad_rewind': '-1,-1', 'pad_auto': '101,-1', 'pad_ff': '7,-1'}, 0),
             ('pad_a=0,3\npad_rewind=101,-1\npad_ff=100,-1\n', 'the two swapped by the player: both stay', {'pad_rewind': '101,-1', 'pad_auto': '-1,-1', 'pad_ff': '100,-1'}, 1),
             ('pad_a=0,3\npad_rewind=-1,-1\npad_ff=101,-1\npad_turbo=100,-1\n', 'L2 in use: fast forward stays on R2, auto battle has none', {'pad_turbo': '100,-1', 'pad_auto': '-1,-1', 'pad_ff': '101,-1'}, 0),
             ('pad_a=0,3\npad_rewind=-1,-1\npad_ff=100,-1\npad_turbo=101,-1\n', 'R2 in use: auto battle has none', {'pad_ff': '100,-1', 'pad_auto': '-1,-1', 'pad_turbo': '101,-1'}, 0),
             ('key_a=27,-1\nkey_rewind=21,-1\n', 'keyboard: R goes to auto battle', {'key_rewind': '-1,-1', 'key_auto': '21,-1'}, 0),
             ('key_a=27,-1\nkey_rewind=10,-1\nkey_ff=21,-1\n', 'keyboard: R in use stays, rewind on G stays', {'key_rewind': '10,-1', 'key_ff': '21,-1', 'key_auto': '-1,-1'}, 1)]
    for i, (text, what, want, hist) in enumerate(cases):
        d, s = go(f'old_{i}', FLOOR, PAD, text + 'hd2d=2\nmenus=2\n'); go(f'old_{i}', FLOOR, ['--hidden'], keep=True); b = binds(d)     # --hidden: as a player's launch, the settings are written
        ok('older settings', what, all(b.get(k) == v for k, v in want.items()) and last(s, 3) == hist or print(what, b, s))
        _, s2 = go(f'old_{i}', FLOOR, PAD, keep=True); ok('older settings', what + ', and again at the next start', binds(d) == b and last(s2, 3) == hist)
        used = [c for k, v in b.items() if k[:4] == 'pad_' and k not in ('pad_menu', 'pad_b', 'pad_start') for c in v.split(',') if c != '-1']; ok('older settings', what + ': no button does two things', len(used) == len(set(used)))
def diff(x, y, box=None):
    p, q = (Image.open(f'{d}/end.png').convert('RGB') for d in (x, y)); im = ImageChops.difference(p, q)
    if box: im = im.crop(box)
    return sum(1 for v in im.convert('L').tobytes() if v > 60) / (im.width * im.height)
def t_map():
    corner = (900, 380, 1280, 720)
    menu = PAD + press(60, 'x', 8)
    for hd in (0, 1, 2):
        for nm, st, args, end, shown in (('floor', FLOOR, [], 60, 1), ('menu', FLOOR, menu, 200, 0), ('battle', BATTLE, [], 60, 0), ('castle', ROOM, [], 60, 0)):
            on, off = (go(f'map{hd}_{nm}_{v}', st, args, f'hd2d={hd}\nminimap={v}\n', end)[0] for v in (1, 0))
            x = diff(on, off, corner); ok('minimap', f'display {hd}, {nm}: ' + ('shown' if shown else 'hidden'), (x > 0.05) == bool(shown) or print(hd, nm, x))
def t_states():
    d, _ = go('st_keys', FLOOR, keys('F8', 'Return', at=30), 'key_states=65,-1\n', 60); ok('save states', 'a key of their own opens it, Save in an empty slot', os.path.exists(d + '/state1.state') and os.path.exists(d + '/state1.thumb'))
    first = rd(d + '/state1.state')
    go('st_keys', ROOM, keys('F8', 'Return', 'Return'), end=80, keep=True); ok('save states', 'saving over: Leave it is the first answer', rd(d + '/state1.state') == first)
    go('st_keys', ROOM, keys('F8', 'Return', 'Left', 'Return'), end=90, keep=True); ok('save states', 'Save over it', rd(d + '/state1.state') != first)
    go('st_keys', ROOM, keys('F8', 'Left', 'Return', 'Return'), end=90, keep=True); ok('save states', 'delete asks: Leave it', os.path.exists(d + '/state1.state'))
    go('st_keys', ROOM, keys('F8', 'Left', 'Return', 'Left', 'Return'), end=110, keep=True); ok('save states', 'delete', not os.path.exists(d + '/state1.state') and not os.path.exists(d + '/state1.thumb'))
    d, _ = go('st_pad', FLOOR, PAD + press(30, 'leftstick') + press(50, 'dpdown') + press(70, 'a'), 'pad_states=7,-1\npad_auto=101,-1\n', 100); ok('save states', 'on a controller button, slot 2', os.path.exists(d + '/state2.state') and not os.path.exists(d + '/state1.state'))
    # loading: the castle saved, loaded from a floor, the place kept at the next save
    d, _ = go('st_load', ROOM, keys('F8', 'Return'), 'key_states=65,-1\n', 60); m = lambda f, q: rd(f)[-65536 + q]
    go('st_load', FLOOR, keys('F8', 'Right', 'Return', 'Left', 'Return', '', 'F8', 'Down', 'Return'), end=170, keep=True)
    ok('save states', 'load goes back to the place', os.path.exists(d + '/state2.state') and m(d + '/state2.state', 0xc968) == m(d + '/state1.state', 0xc968) and m(d + '/state1.state', 0xc968) == m(ROOM, 0xc968))
    open(d + '/state3.state', 'wb').write(b'junk' * 500)
    _, _ = go('st_load', FLOOR, keys('F8', 'Down', 'Down', 'Right', 'Return'), end=110, keep=True); ok('save states', "a file that is no state can't be loaded, nothing lost", rd(d + '/state3.state') == b'junk' * 500)
def t_icons():
    # the two icons at the lower right: a click is a press
    for nm, k in (('fast forward', 1), ('auto battle', 2)):
        pts = [f'{20 + 6 * i}:1230:{568 + 6 * i}' for i in range(24)]
        _, s = go('ic_' + nm.replace(' ', '_'), BATTLE, [z for p in pts for z in ('--mouse', p)], end=200); ok('icons', f'{nm} by the mouse', flips(s, k) >= 1)
    _, s = go('ic_field', FLOOR, [z for i in range(24) for z in ('--mouse', f'{20 + 6 * i}:1230:{568 + 6 * i}')], 'minimap=0\n', end=200); ok('icons', 'nothing there outside a battle', flips(s, 1) == 0 and flips(s, 2) == 0)
T = [t_ff, t_auto, t_old, t_map, t_states, t_icons]
with ThreadPoolExecutor(5) as ex:
    for t, f in [(t, ex.submit(t)) for t in T]:
        try: f.result()
        except Exception as e: ok(t.__name__, repr(e)[:200], False)
for n, w, v in sorted(res): print('ok  ' if v else 'FAIL', n + ':', w)
sys.exit(not all(v for *_, v in res))
