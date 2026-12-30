"""The PC version's own parts (src/app/desktop.h, desktop_pages.h), on copies: the first run's question for the ROM
with wrong files, a remembered ROM, one that has gone, the menus by keyboard events and mouse, SETTINGS' PC rows, the
Buttons page and the sign-in page. Hidden and silent, under a minute; exit 1 on a failure. Pictures: local/check_pc.
  python tools/check_pc.py [--exe FILE]"""
import argparse, os, shutil, subprocess, sys, zipfile
from concurrent.futures import ThreadPoolExecutor
a = argparse.ArgumentParser(); a.add_argument('--exe', default='build-win/dwm-thor.exe'); a = a.parse_args()
EXE = os.path.abspath(a.exe); W = os.path.abspath('local/check_pc').replace('\\', '/')
rd = lambda p: open(p, 'rb').read()
if b'--hidden' not in rd(EXE): sys.exit('this program does not know --hidden: a window would open on the desktop')
ROM = rd('local/dwm.gbc'); SAV, ST, LOGO = (rd('local/newgame/' + f) for f in ('dwm.sav', 'resume.state', 'title_logo.rgba'))
shutil.rmtree(W, ignore_errors=True); os.makedirs(W + '/files/J\u00f6rg \u30c9\u30e9 games')
F = W + '/files/'; GOOD = F + 'J\u00f6rg \u30c9\u30e9 games/my game.gbc'
def put(p, b): open(p, 'wb').write(b); return p
put(GOOD, ROM); put(F + 'notes.gbc', b'hello ' * 9000)
changed = bytearray(ROM); changed[0x150000] ^= 1; put(F + 'changed.gbc', bytes(changed))
other = bytearray(ROM); other[0x134:0x143] = b'OTHERGAME\0\0\0\0\0\0'; x = 0
for c in other[0x134:0x14d]: x = (x - c - 1) & 255
other[0x14d] = x; put(F + 'other.gbc', bytes(other))
with zipfile.ZipFile(F + 'game.zip', 'w') as z: z.writestr('game.gbc', ROM[:70000])
def data(name, files=None, ini=''):
    d = f'{W}/{name}'; shutil.rmtree(d, ignore_errors=True); os.makedirs(d); put(d + '/title_logo.rgba', LOGO)
    for f, b in (files or {}).items(): put(f'{d}/{f}', b)
    if ini: open(d + '/settings.ini', 'w').write(ini)
    return d
def go(d, args, end=0, rom=True, size='1280x720'):
    c = [EXE] + (['local/dwm.gbc'] if rom else []) + ['--data', d, '--start-screen', '--size', size] + args + (['--shot', f'{end}:{d}/end.png'] if end else [])
    r = subprocess.run(c, env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_START_BOOT='300'), capture_output=True, text=True, timeout=100)
    if r.returncode not in (0, 3): print(d, 'exit', r.returncode, r.stderr[-300:])
    return r.returncode
def keys(*names, at=130, step=12): return [y for i, n in enumerate(names) if n for y in ('--key', f'{at + step * i}:{n}')]
def page_rows():        # the Settings page's rows in their order, asked of the program
    d = data('rows'); subprocess.run([EXE, 'local/dwm.gbc', '--data', d, '--shot', f'2:{d}/end.png'], env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_PAGE_LIST=d + '/list.txt'),
                                     capture_output=True, timeout=60)
    return [l.split('\t')[1] for l in open(d + '/list.txt', encoding='utf8').read().splitlines()]
ROWS = page_rows()
def to(row, was='Display'):     # the keys from one row to another, the shorter way round
    n = (ROWS.index(row) - ROWS.index(was)) % len(ROWS); return ['Down'] * n if n * 2 <= len(ROWS) else ['Up'] * (len(ROWS) - n)
FLAGS = 0xc8eb          # wFieldModeFlags: bit 1 the field menu
mem = lambda s, q: s[len(s) - 65536 + q]
ini = lambda d, f='settings.ini': dict(l.split('=') for l in open(f'{d}/{f}').read().split())
res = []
def ok(n, w, v): res.append((n, w, bool(v)))
opening = lambda d: os.path.exists(d + '/resume.state') and mem(rd(d + '/resume.state'), 0xc88a) == 1 and mem(rd(d + '/resume.state'), 0xca8d) == 0
OLD = {'dwm.sav': SAV, 'resume.state': ST}
def t_first():
    d = data('first'); picks = [F + 'notes.gbc', F + 'game.zip', F + 'other.gbc', F + 'changed.gbc', F + 'gone.gbc', F, GOOD]
    r = go(d, [y for p in picks for y in ('--pick', p)], 200, rom=False)
    ok('first run', 'wrong files refused, the right one starts', r == 0 and os.path.exists(d + '/end.png') and os.path.exists(d + '/setup_6.png'))
    ok('first run', 'the place is kept, the file not copied', open(d + '/rom.txt', encoding='utf8').read() == GOOD and not os.path.exists(d + '/dwm.gbc'))
def t_none():
    d = data('none'); r = go(d, ['--pick', F + 'other.gbc'], 200, rom=False); ok('first run', 'closed without a game: nothing kept', r == 3 and not os.path.exists(d + '/rom.txt'))
def t_small():
    d = data('small'); go(d, ['--pick', F + 'changed.gbc'], 200, rom=False, size='640x480'); ok('first run', 'small window drawn', os.path.exists(d + '/setup_1.png'))
def t_gone():
    d = data('gone'); open(d + '/rom.txt', 'w', encoding='utf8').write(F + 'moved away.gbc'); env = d
    r = go(d, ['--pick', GOOD], 200, rom=False); ok('game file moved', 'chosen again', r == 0 and open(d + '/rom.txt', encoding='utf8').read() == GOOD)
def t_keys():
    d = data('keys'); go(d, keys('Space', 'Return', 'Return', 'Down', 'Return'), 700); ok('keyboard', 'a new game from the start screen', opening(d))
    d = data('keys2', OLD); go(d, keys('X', 'X'), 400); s = rd(d + '/resume.state'); ok('keyboard', 'Continue', mem(s, 0xc88a) == 1 and mem(s, 0xca8d) == mem(ST, 0xca8d) and rd(d + '/dwm.sav') == SAV)
def t_quit():
    d = data('quit', OLD); r = go(d, keys('Return', 'Up', 'Return'), 600); ok('keyboard', 'Quit closes it, the place kept', r == 0 and not os.path.exists(d + '/end.png') and rd(d + '/resume.state') == ST)
def t_ingame():
    d = data('ingame', OLD); go(d, keys('Return', 'Return', '', '', '', '', '', '', '', 'Escape'), 330); ok('in the game', 'Esc opens Settings', os.path.exists(d + '/end.png'))
    d = data('ingame2', OLD); r = go(d, keys('Return', 'Return', '', '', '', '', '', '', '', 'Escape', *to('Quit'), 'Return'), 800)
    s = rd(d + '/resume.state'); ok('in the game', 'Quit from Settings keeps the place', r == 0 and not os.path.exists(d + '/end.png') and mem(s, 0xca8d) == mem(ST, 0xca8d) and s != ST)
def t_settings():
    # Settings: Full screen, Window, Sound, one after the other
    d = data('settings', OLD, 'diorama=2\n'); k = keys('Return', 'Up', 'Up', 'Return', *to('Full screen'), 'Right', 'Down', 'Right', 'Down', 'Left'); go(d, k, 180 + 6 * len(k)); s = ini(d)
    ok('settings', 'full screen, window and sound kept', s.get('full_screen') == '1' and s.get('volume') == '2' and s.get('win_w') in ('800', '1600', '1920') and s.get('diorama') == '2')
# --- the Controls page. Names as settings.ini has them; a virtual controller presses by SDL's names (Xbox places)
BACK, START, L1, R1, L3, R3, L2, R2 = 4, 6, 9, 10, 7, 8, 100, 101
ORDER = ['a', 'b', 'start', 'select', 'up', 'down', 'left', 'right', 'menu', 'ff', 'auto', 'text', 'turbo', 'rewind', 'states', 'flag', 'save', 'load', 'full', 'display', 'border', 'filter']
TO_PAGE = ['Return', 'Up', 'Up', 'Return', *to('Controls'), 'Return']     # start screen, Settings, Controls: on A's first cell
AT = 130 + 12 * len(TO_PAGE)
def page(d, *names, pads=('xbox',), more=(), end=0, before=TO_PAGE):
    n = AT + 12 * len(names) + 40
    return go(d, [y for p in pads for y in ('--pad', p)] + keys(*before, *names) + [str(x) for x in more], end or n)
def binds(d): return {k: v for k, v in ini(d).items() if k[:4] in ('pad_', 'key_')} if os.path.exists(d + '/settings.ini') else {}
def press(frame, name, pad=0, hold=4): return ('--pad-press', f'{frame}:{pad}:{name}:{hold}')
at = lambda n: AT + 12 * n          # the frame of the n-th name after the page opened
def t_controls_pad():
    d = data('c_pad', OLD); page(d, 'Return', '', more=press(at(1), 'leftstick')); b = binds(d)
    ok('controls', 'A on L3, everything else as it was', b['pad_a'] == '7,3' and b['pad_b'] == '1,-1' and b['pad_menu'] == '2,6' and 'key_a' not in b)
    d = data('c_swap', OLD); page(d, 'Return', '', 'Return', more=press(at(1), 'leftshoulder')); b = binds(d)
    ok('controls', 'swap: A takes L1, Instant text gets A', b['pad_a'] == '9,3' and b['pad_text'] == '0,-1')
    d = data('c_noswap', OLD); page(d, 'Return', '', 'Escape', more=press(at(1), 'leftshoulder')); ok('controls', 'a swap refused changes nothing', not binds(d))
    d = data('c_trig', OLD); page(d, 'Down', 'Right', 'Return', '', 'Return', '', 'Down', 'Return', '', 'Down', 'Return', '', 'Return',
        more=press(at(3), 'righttrigger') + press(at(8), 'righty-') + press(at(11), 'rightstick')); b = binds(d)
    ok('controls', 'triggers and sticks count; a second button', b['pad_b'] == '1,101' and b['pad_auto'] == '-1,-1' and b['pad_start'] == '6,108' and b['pad_select'] == '4,8')
def t_controls_clear():
    d = data('c_clear', OLD); page(d, 'Left', 'Return', 'Down', 'Down', 'Return', 'Down', 'Return'); b = binds(d)
    ok('controls', 'Clear: A and Start keep one, Select none', b['pad_a'] == '0,-1' and b['pad_start'] == '6,-1' and b['pad_select'] == '-1,-1')
    d = data('c_need', OLD, 'pad_b=1,-1\npad_a=0,3\n'); page(d, 'Down', 'Down', 'Down', 'Return', '', 'Return', more=press(at(4), 'b')); b = binds(d)
    ok('controls', 'Select takes B by a swap', b['pad_select'] == '1,-1' and b['pad_b'] == '4,-1')
    d = data('c_need2', OLD, 'pad_select=-1,-1\n'); page(d, 'Down', 'Down', 'Down', 'Return', '', 'Return', more=press(at(4), 'b')); b = binds(d)
    ok('controls', "B's last button is not taken away", b.get('pad_b', '1,-1') == '1,-1' and b['pad_select'] == '-1,-1')
    d = data('c_reset', OLD, 'pad_a=7,-1\nkey_a=14,-1\n'); page(d, *['Up'] * 3, 'Return', 'Left', 'Return'); b = binds(d)
    ok('controls', "reset: the controller's only, after a question", not any(k[:3] == 'pad' for k in b) and b['key_a'] == '14,-1')
    d = data('c_reset2', OLD, 'pad_a=7,-1\n'); page(d, *['Up'] * 3, 'Return', 'Return'); ok('controls', 'reset: No is the first answer', binds(d)['pad_a'] == '7,-1')
def t_controls_wait():
    d = data('c_wait', OLD); page(d, 'Return', more=('--pace', '60:real') + press(at(1) + 420, 'leftstick'), end=at(1) + 500); ok('controls', 'waiting stops by itself', not binds(d))
    d = data('c_unplug', OLD); page(d, 'Return', more=('--pad-off', f'{at(1)}:0') + press(at(1) + 20, 'leftstick', 1), pads=('xbox', 'ps')); ok('controls', 'unplugged while waiting: the other one counts', binds(d)['pad_a'] == '7,3')
    d = data('c_none', OLD); page(d, 'Up', 'Return', 'Down', 'Return', pads=()); ok('controls', 'no controller: no wait, no crash', os.path.exists(d + '/end.png') and not binds(d))
def t_controls_keys():
    d = data('c_key', OLD); page(d, 'Return', 'K', pads=()); b = binds(d); ok('controls', 'keyboard: A is K', b['key_a'] == '14,-1' and b['key_b'] == '29,-1' and 'pad_a' not in b)
    page(d, 'Down', 'Return', 'K', 'Return', pads=()); b = binds(d); ok('controls', 'keyboard: B takes K, A gets Z', b['key_b'] == '14,-1' and b['key_a'] == '29,-1')
    page(d, 'Return', 'Escape', 'Return', pads=()); ok('controls', 'keyboard: Esc keeps it', binds(d)['key_a'] == '29,-1')
def trace(d, args):
    r = subprocess.run([EXE, 'local/dwm.gbc', '--data', d, '--size', '1280x720'] + [str(x) for x in args], capture_output=True, text=True, timeout=100,
                       env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_HELD_TRACE='1'))
    return [l[4:].split() for l in r.stderr.splitlines() if l.startswith('held')]
def t_game():
    # in the game: each action's usual button, then all of them on other buttons, read back by what the game is told
    names = ['a', 'b', 'back', 'start', 'dpright', 'dpleft', 'dpup', 'dpdown', 'x', 'lefttrigger', 'righttrigger', 'leftshoulder', 'rightshoulder', 'rightstick']
    acts = ['a', 'b', 'select', 'start', 'right', 'left', 'up', 'down', 'menu', 'ff', 'auto', 'text', 'turbo', 'flag']
    code = {'a': 0, 'b': 1, 'x': 2, 'back': 4, 'start': 6, 'leftstick': 7, 'rightstick': 8, 'leftshoulder': 9, 'rightshoulder': 10, 'dpup': 11, 'dpdown': 12, 'dpleft': 13,
            'dpright': 14, 'lefttrigger': 100, 'righttrigger': 101}
    def run(name, which, text=''):
        d = data(name, OLD, 'start_screen=0\n' + text); more = [y for i, n in enumerate(which) for y in press(20 + 12 * i, n)]
        return d, [x for x in trace(d, ['--pad', 'xbox'] + more + ['--shot', f'{40 + 12 * len(which)}:{d}/end.png']) if x]
    _, r = run('g_usual', names); want = [[a] for a in acts]; want[3] = ['start', 'menu']; want[8] = ['menu', 'spare_b']
    ok('in the game', 'the usual buttons do what they should', r == want or print(r))
    k = 5; moved = names[k:] + names[:k]
    text = ''.join(f'pad_{a}={code[n]},-1\n' for a, n in zip(acts, moved)); _, r = run('g_moved', moved, text); want = [[a] for a in acts]; want[8] = ['menu', 'spare_b']
    ok('in the game', 'every action on another button', r == want or print(r))
    d, r = run('g_state', ['leftstick'], 'pad_save=7,-1\n'); ok('in the game', 'Save state on L3', os.path.exists(d + '/state1.state'))
    flags = lambda d: mem(rd(d + '/resume.state'), FLAGS) & 2
    close = [y for i in range(6) for y in press(20 + 24 * i, 'b')]
    for nm, text, btn, up in (('menu_x', '', 'x', 1), ('menu_start', '', 'start', 1), ('menu_l3', 'pad_menu=7,-1\n', 'leftstick', 1), ('menu_off', 'pad_b=1,2\npad_menu=-1,-1\n', 'x', 0), ('menu_gone', 'pad_menu=7,-1\n', 'start', 0)):
        d = data('g_' + nm, OLD, 'start_screen=0\n' + text); trace(d, ['--pad', 'xbox', *close, *press(240, btn), '--shot', f'300:{d}/end.png'])
        ok('in the game', f'field menu, {nm}: ' + ('opens' if up else 'stays shut'), bool(flags(d)) == bool(up))
    d = data('g_shut', OLD, 'start_screen=0\n'); trace(d, ['--pad', 'xbox', *close, '--shot', f'300:{d}/end.png']); ok('in the game', 'field menu shut before those', not flags(d))
def t_every():
    # every action on another button, each checked by what it does in the start menu or the game
    ini_all = {'a': 7, 'b': 8, 'start': 9, 'select': 10, 'up': 108, 'down': 109, 'left': 106, 'right': 107}
    text = ''.join(f'pad_{k}={v},-1\n' for k, v in ini_all.items()) + 'pad_menu=2,-1\npad_text=-1,-1\npad_turbo=-1,-1\npad_flag=-1,-1\n'
    d = data('c_all', OLD, text)
    # title (any button), Down to New game, Up back, A Continue
    go(d, ['--pad', 'xbox'] + [str(x) for x in press(130, 'leftstick') + press(150, 'righty+') + press(170, 'righty-') + press(190, 'leftstick')], 400)
    s = rd(d + '/resume.state'); ok('controls', 'the start menu by the new buttons', mem(s, 0xc88a) == 1 and mem(s, 0xca8d) == mem(ST, 0xca8d) and s != ST)
    d = data('c_fall', OLD, text)
    go(d, ['--pad', 'xbox'] + [str(x) for x in press(130, 'a') + press(150, 'dpdown') + press(170, 'dpup') + press(190, 'a')], 400)
    s = rd(d + '/resume.state'); ok('controls', 'the usual buttons still work in the menus when they are nothing else', mem(s, 0xc88a) == 1 and s != ST)
    d = data('c_small', OLD, text)
    go(d, ['--pad', 'small'] + [str(x) for x in press(130, 'a') + press(150, 'dpdown') + press(170, 'dpup') + press(190, 'a')], 400)
    s = rd(d + '/resume.state'); ok('controls', 'a controller without those buttons has the usual ones', mem(s, 0xc88a) == 1 and s != ST)
    d = data('c_two', OLD)
    go(d, ['--pad', 'xbox', '--pad', 'ps'] + [str(x) for x in press(130, 'a', 1) + press(150, 'dpdown', 0) + press(170, 'dpup', 1) + press(190, 'a', 0)], 400)
    s = rd(d + '/resume.state'); ok('controls', 'two controllers at once', mem(s, 0xc88a) == 1 and s != ST)
def t_update():
    d = data('c_off', OLD, 'diorama=2\nstart_menu=0\nmenus=2\n'); go(d, ['--hidden', '--pad', 'xbox'], 150); b = ini(d)
    ok('update from 0.1.7', 'Menu button A: X stays a B, no button opens the menu', b['pad_b'] == '1,2' and b['pad_menu'] == '-1,-1' and b['key_menu'] == '-1,-1' and 'start_menu' not in b and b['diorama'] == '2')
    d = data('c_on', OLD, 'diorama=2\nstart_menu=1\n'); go(d, ['--hidden', '--pad', 'xbox'], 150); b = ini(d); ok('update from 0.1.7', 'Start or X: nothing changes', not any(k[:4] in ('pad_', 'key_') for k in b) and 'start_menu' not in b)
def t_login():
    d = data('login', OLD); go(d, keys('Return', 'Up', 'Up', 'Return', 'Up', 'Up', 'Up', 'Return') + ['--text', '240:Test_Name', '--key', '250:Tab', '--text', '262:secret'], 330)
    ok('sign-in', 'page drawn', os.path.exists(d + '/end.png'))
def t_mouse():
    M = lambda *p: [y for i, q in enumerate(p) for y in ('--mouse', f'{130 + 20 * i}:{q}')]
    d = data('mouse', OLD); go(d, M('600:300', '640:477:m'), 260); ok('mouse', 'title, then pointing', os.path.exists(d + '/end.png'))
    d = data('mouse2', OLD); r = go(d, M('600:300', MOUSE['Quit']), 600); ok('mouse', 'a click on Quit', r == 0 and not os.path.exists(d + '/end.png') and rd(d + '/resume.state') == ST)
    d = data('mouse3', OLD); go(d, M('600:300', MOUSE['VS'], MOUSE['Settings'], '100:640:r', MOUSE['Continue']), 420); s = rd(d + '/resume.state')
    ok('mouse', 'a greyed row does nothing, right click goes back, Continue', mem(s, 0xc88a) == 1 and mem(s, 0xca8d) == mem(ST, 0xca8d) and s != ST)
def t_real():
    # as a double click opens it (--hidden: no window, no sound): no ROM named, no test pace
    def real(d, args): return subprocess.run([EXE, '--hidden', '--data', d] + args, capture_output=True, text=True, timeout=100)
    d = data('real', OLD, 'diorama=2\nhooks=1\nscale=1\n'); r = real(d, ['--pick', GOOD, '--shot', '200:' + d + '/a.png'])
    s = ini(d); ok('double click', 'first time: asks, starts, keeps the window; the old settings stay', r.returncode == 0 and os.path.exists(d + '/a.png') and int(s.get('win_w', 0)) >= 640 and s['diorama'] == '2' and rd(d + '/dwm.sav') == SAV)
    r = real(d, keys('Return', 'Return') + ['--shot', '500:' + d + '/b.png']); s = rd(d + '/resume.state')
    ok('double click', 'second time: no question, Continue', r.returncode == 0 and os.path.exists(d + '/b.png') and mem(s, 0xc88a) == 1 and mem(s, 0xca8d) == mem(ST, 0xca8d) and s != ST and rd(d + '/dwm.sav') == SAV)
    p = subprocess.Popen([EXE, '--hidden', '--data', d, '--shot', '900:' + d + '/c.png'], stderr=subprocess.DEVNULL)
    import time; time.sleep(2); r = real(d, []); ok('double click', 'a second copy says it is open and closes', 'already open' in r.stderr); p.wait(100)
    open(d + '/rom.txt', 'w').write(F + 'moved away.gbc'); r = real(d, []); ok('double click', 'game file gone: asks again, nothing lost', r.returncode == 0 and os.path.exists(d + '/setup_0.png') and rd(d + '/dwm.sav') == SAV)
def t_menu_resume():
    # a save with the field menu open: the game's own picture is the same in every display (a parked C call kept its place:
    # hooks.c parked_keep), and Continue draws the map, not the start screen's
    from PIL import Image
    def gb(n, text):
        d = data('m_' + n, OLD, 'start_screen=0\nsgb_border=0\n' + text)
        subprocess.run([EXE, 'local/dwm.gbc', '--data', d, '--size', '640x360', '--shot-every', '20:' + d + '/s', '--shot', '230:' + d + '/end.png'] + [y for k in (40, 70, 100, 130) for y in ('--press', f'{k}:b')],
                       env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_SHOT_GB='1'), capture_output=True, timeout=100)
        return [Image.open(f'{d}/s_{k:05d}_gb.png').convert('RGB').tobytes() for k in range(20, 221, 20)]
    o = gb('o', 'diorama=0\n')
    for n, v in (('HD Enhanced', 2), ('Diorama', 1)): ok('menu open in the save', f'{n}: the game underneath is the same', gb(str(v), f'diorama={v}\n') == o)
    a, b = data('m_direct', OLD, 'start_screen=0\ndiorama=2\n'), data('m_go', OLD, 'diorama=2\n')
    subprocess.run([EXE, 'local/dwm.gbc', '--data', a, '--size', '640x360', '--shot', '120:' + a + '/end.png'], env=dict(os.environ, SDL_AUDIO_DRIVER='dummy'), capture_output=True, timeout=100)
    go(b, keys('Return', 'Return'), 262, size='640x360')
    x, y = (Image.open(d + '/end.png').convert('RGB').crop((0, 140, 640, 360)).tobytes() for d in (a, b)); off = sum(abs(p - q) > 40 for p, q in zip(x, y)) / len(x)
    ok('menu open in the save', 'Continue: the right map in HD Enhanced', off < 0.1 or print('unlike:', off))
MOUSE = {'Continue': '640:292', 'VS': '640:384', 'Settings': '640:477', 'Quit': '640:523'}
T = [t_real, t_menu_resume, t_first, t_none, t_small, t_gone, t_keys, t_quit, t_ingame, t_settings, t_controls_pad, t_controls_clear, t_controls_wait, t_controls_keys, t_every, t_game, t_update, t_login, t_mouse]
with ThreadPoolExecutor(5) as ex:
    for t, f in [(t, ex.submit(t)) for t in T]:
        try: f.result()
        except Exception as e: ok(t.__name__, repr(e)[:200], False)
for n, w, v in sorted(res): print('ok  ' if v else 'FAIL', n + ':', w)
sys.exit(not all(v for *_, v in res))
