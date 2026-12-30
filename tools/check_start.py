"""The start screen (app.c START_*), pressed through on copies: a new game with and without an old one, cancel at the
warning, continue from a resume point, from the Journal alone and from a place left on the game's own menu, and an old
game put back from its slot; the panel's States page on the start screen. Hidden and silent, about 20 s; exit 1 on a failure.
  python tools/check_start.py [--sav FILE] [--state FILE] [--exe FILE]   (a cartridge save with a Journal entry; a state in the field)"""
import argparse, hashlib, os, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
a = argparse.ArgumentParser()
a.add_argument('--sav', default='local/newgame/dwm.sav'); a.add_argument('--state', default='local/newgame/resume.state')
a.add_argument('--exe', default='build-win/dwm-thor.exe'); a.add_argument('--logo', default='local/newgame/title_logo.rgba')
a = a.parse_args(); a.exe = os.path.abspath(a.exe)
W = 'local/check_start'
rd = lambda p: open(p, 'rb').read()
SAV, ST = rd(a.sav), rd(a.state)
# a state is its header (80 bytes), the cartridge save, ..., the 64 KB the program sees
mem = lambda s, at: s[len(s) - 65536 + at]
save_of = lambda s: s[80:80 + 8192]
menu_state = bytearray(ST); menu_state[len(ST) - 65536 + 0xc88a] = 0; menu_state[len(ST) - 65536 + 0xc88b] = 1

def run(name, files, keys, looks=0, end=700, display=None, more=()):
    d = f'{W}/{name}'
    shutil.rmtree(d, ignore_errors=True); os.makedirs(d)
    if os.path.exists(a.logo): shutil.copy(a.logo, d)
    for f, b in files.items(): open(f'{d}/{f}', 'wb').write(b)
    if display is not None: open(f'{d}/settings.ini', 'w').write(f'diorama={display}\n')
    return again(name, keys, end, more)
def again(name, keys, end=700, more=()):
    d = f'{W}/{name}'; c = [a.exe, 'local/dwm.gbc', '--data', d, '--start-screen', '--size', '1280x720']
    for i, k in enumerate(keys):
        if k: c += ['--press', f'{120 + 40 * i}:{k}:6']
    r = subprocess.run(c + list(more) + ['--shot', f'{end}:{d}/end.png'], env=dict(os.environ, SDL_AUDIO_DRIVER='dummy', DWM_START_BOOT='300'), capture_output=True, text=True, timeout=100)
    if r.returncode: print(name, 'exit', r.returncode, r.stderr[-300:])
    return d
def look(d, f='resume.state'): return rd(f'{d}/{f}') if os.path.exists(f'{d}/{f}') else None
res = []
def ok(name, what, v): res.append((name, what, bool(v)))
opening = lambda s: s and mem(s, 0xc88a) == 1 and mem(s, 0xca8d) == 0        # in the game, no monsters yet
same_place = lambda s, t: s and all(mem(s, x) == mem(t, x) for x in (0xc88a, 0xc968, 0xca8d, 0xca8e, 0xca4b, 0xca4c))

NEW = ['a', 'down', 'a', 'down', 'a', 'a', 'down', 'a']     # title; to New game; the warning's Yes; the look; without RetroAchievements
OLD = {'dwm.sav': SAV, 'resume.state': ST}
def t_new_empty():
    n = 'new, no save'
    d = run('new_empty', {}, ['a', 'a', 'a', 'down', 'a']); ok(n, 'in the opening', opening(look(d))); ok(n, 'nothing kept', not os.path.exists(d + '/old-games'))
def t_new_old():
    n = 'new, over an old game'
    d = run('new_old', OLD, NEW); s = look(d)
    ok(n, 'in the opening', opening(s)); ok(n, 'the cartridge save is as it was', rd(d + '/dwm.sav') == SAV)
    ok(n, 'the old game is in slot 1', look(d, 'state1.state') == ST)
    b = d + '/old-games/' + os.listdir(d + '/old-games')[0]; ok(n, 'files kept', rd(b + '/dwm.sav') == SAV and rd(b + '/resume.state') == ST)
    # put back: the slot as the resume point (what the panel's States page loads)
    for f in ('dwm.sav',): os.remove(f'{d}/{f}')
    shutil.copy(d + '/state1.state', d + '/resume.state'); again('new_old', ['a', 'a'], 400)
    ok(n, 'put back from the slot: place and save', same_place(look(d), ST) and save_of(look(d)) == SAV)
def t_new_full():
    n = 'new, all slots full'
    d = run('new_full', dict(OLD, **{f'state{k}.state': b'x' for k in (1, 2, 3, 4)}), NEW)
    ok(n, 'in the opening', opening(look(d))); ok(n, 'slots untouched', all(look(d, f'state{k}.state') == b'x' for k in (1, 2, 3, 4)))
    ok(n, 'files kept', rd(d + '/old-games/' + os.listdir(d + '/old-games')[0] + '/resume.state') == ST)
def t_new_journal():
    n = 'new, over a Journal save alone'
    d = run('new_journal', {'dwm.sav': SAV}, NEW); k = look(d, 'state1.state')
    ok(n, 'in the opening', opening(look(d))); ok(n, 'the Journal\'s game is in slot 1', k and mem(k, 0xc88a) == 1 and mem(k, 0xca8d) == mem(ST, 0xca8d) and save_of(k) == SAV)
def t_cancel():
    for i, keys in enumerate((['a', 'down', 'a', 'a'], ['a', 'down', 'a', 'down', 'b'])):
        d = run(f'cancel{i}', OLD, keys, end=400); n = 'cancel at the warning'
        ok(n, 'nothing changed', look(d) == ST and rd(d + '/dwm.sav') == SAV and not os.path.exists(d + '/old-games') and not os.path.exists(d + '/state1.state'))
def t_resume():
    d = run('resume', OLD, ['a', 'a'], end=400); ok('continue, resume point', 'same place', same_place(look(d), ST) and rd(d + '/dwm.sav') == SAV)
def t_journal():
    for n, f in (('continue, Journal save alone', {}), ('continue, place left on the game\'s menu', {'resume.state': bytes(menu_state)})):
        d = run('journal%d' % len(f), dict(f, **{'dwm.sav': SAV}), ['a', 'a'], end=500); s = look(d)
        ok(n, 'in the game with the party', s and mem(s, 0xc88a) == 1 and mem(s, 0xca8d) == mem(ST, 0xca8d) > 0); ok(n, 'save as it was', rd(d + '/dwm.sav') == SAV)
def t_skip():   # up from New game with nothing saved must pass Breeding, VS Mode and Continue: Quit, Settings, then New game again
    d = run('skip', {}, ['a', 'up', 'up', 'up', 'a', 'a', 'down', 'a']); ok('greyed rows', 'passed over', opening(look(d)))
def t_displays():
    for v in (0, 1, 2):
        d = run(f'display{v}', OLD, NEW, display=v, end=700); ok(f'new, display {v}', 'in the opening', opening(look(d)))
PANEL = lambda *c: tuple(x for i, n in enumerate(c) for x in ('--command', f'{260 + 60 * i}:{n}'))   # what the panel sends: 100 + slot saves, 200 + slot loads
def t_slot_save():
    d = run('slot_save', dict(OLD, **{'state1.state': b'keep'}), ['a'], end=460, more=PANEL(101, 102, 1)); n = 'panel on the start screen, save'
    ok(n, 'nothing written', look(d, 'state1.state') == b'keep' and not os.path.exists(d + '/state2.state') and look(d) == ST and rd(d + '/dwm.sav') == SAV)
def t_slot_load():
    n = 'panel on the start screen, load'
    d = run('slot_bad', dict(OLD, **{'state1.state': b'x' * 400}), ['a'], end=460, more=PANEL(201, 203)); ok(n, 'an empty or broken slot changes nothing', look(d) == ST and rd(d + '/dwm.sav') == SAV)
    d = run('slot_load', OLD, NEW)                                                              # a new game: the old one goes to slot 1
    ok(n, 'the new game first', opening(look(d)))
    again('slot_load', ['a'], end=500, more=PANEL(201)); s = look(d)
    ok(n, 'the New game backup is back: place and save', same_place(s, ST) and save_of(s) == SAV and rd(d + '/dwm.sav') == SAV)
    again('slot_load', ['a', 'a'], end=500, more=('--command', '340:102')); s = look(d, 'state2.state')
    ok(n, 'after Continue a slot saves the game', same_place(s, ST) and save_of(s) == SAV)
T = [t_slot_save, t_slot_load, t_new_empty, t_new_old, t_new_full, t_new_journal, t_cancel, t_resume, t_journal, t_skip, t_displays]
with ThreadPoolExecutor(5) as ex:
    for t, f in [(t, ex.submit(t)) for t in T]:
        try: f.result()
        except Exception as e: ok(t.__name__, repr(e)[:200], False)
for n, w, v in sorted(res): print('ok  ' if v else 'FAIL', n + ':', w)
sys.exit(not all(v for *_, v in res))
