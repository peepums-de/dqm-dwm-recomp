"""No message window stands on another window (12-24: a player couldn't read a shop's menu under it). Each service, a
YES / NO question, the field menu and battles are run with scripted buttons, in both HD displays and several shapes of
display, and the program says where each window is drawn (DWM_WIN_CHECK). Hidden and silent; exit 1 on a failure.
  python tools/check_windows.py [--exe FILE] [--only TEXT] [--jobs N] [--quick]   (pictures: local/check_windows)"""
import argparse, os, random, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import debug_plays as dp
a = argparse.ArgumentParser()
a.add_argument('--exe', default='build-win/dwm-thor.exe'); a.add_argument('--only', default=''); a.add_argument('--jobs', type=int, default=6)
a.add_argument('--quick', action='store_true'); a.add_argument('--local', default='local'); a.add_argument('--out', default='check_windows'); a = a.parse_args()
EXE, L = os.path.abspath(a.exe), os.path.abspath(a.local).replace('\\', '/')
if b'DWM_WIN_CHECK' not in open(EXE, 'rb').read(): sys.exit('this program does not know DWM_WIN_CHECK')
OUT = L + '/' + a.out
shutil.rmtree(OUT, ignore_errors=True); os.makedirs(OUT)
SIZES = ['1920x1080', '2400x1080', '1280x960', '1240x1080']
BASE, ROOM = L + '/debug/svc_base.state', L + '/scenes/states/map_%s_0_0.state'


def keys(seed, first, names, n=60, step=14):
    r = random.Random(seed)
    return sum((['--press', '%d:%s:5' % (first + i * step, r.choice(names))] for i in range(n)), [])


def poke(text, at=1): return dp.pokes(text, at)


CASES = {}      # name: (state, arguments, frames)
PAD = ['a', 'a', 'a', 'a', 'down', 'down', 'right', 'up', 'b']
for n, (setup, opened) in dp.SERVICES.items():
    for s in (1, 2) if not a.quick else (1,):
        CASES['%s_%d' % (n, s)] = (BASE, poke(setup) + poke(opened, 3) + keys(s, 100, PAD), 950)
# a shop's own script where the message window would go to the top: rooms with someone behind the player
for m in ('1a', '1c', '1d', '1f', '24', '27', '42', '50'):
    CASES['shop_in_' + m] = (ROOM % m, poke(dp.SERVICES['svc_shop'][1]) + keys(3, 100, PAD, 30), 540)
CASES['shop_walk_50'] = (ROOM % '50', ['--press', '5:down:60', '--press', '70:left:16', '--press', '100:up:90', '--press', '200:a:6'] + keys(4, 320, PAD, 40), 900)
# a question (message $06ff ends in YES / NO), said by nobody in particular
for m in ('1a', '1d', '1f', '24', '27', '50', '04'):
    CASES['question_' + m] = (ROOM % m, poke(dp._ram('ff 06 ff ff') + ',' + dp._POKEC) + poke('c915=0,c916=0,c917=ff,c918=ff,c8eb=1', 5) + ['--press', '200:down:5', '--press', '230:up:5'], 260)
# the field menu: every page, items used, the Journal
for s in range(3, 6 if not a.quick else 4):
    CASES['menu_%d' % s] = (BASE, poke('ca51=1,ca52=2,ca53=3,ca54=4,ca55=5') + ['--press', '5:start:6'] + keys(s, 40, PAD), 900)
CASES['journal'] = (BASE, ['--press', '5:start:6', '--press', '40:right:5', '--press', '54:down:5', '--press', '70:a:5'] + keys(8, 100, ['a', 'a', 'down', 'up'], 50), 820)
# battles, their messages, menus and the level up at the end; a gate floor's bar with a message up
for n in ('diorama/battle1', 'diorama/enc_6740', 'debug/be_mid1', 'debug/bf_items'):
    CASES['battle_' + n.split('/')[1]] = ('%s/%s.state' % (L, n), ['--press', '2:start:5'] * (n == 'debug/bf_items') + keys(6, 20, ['a', 'a', 'a', 'down', 'right']), 900)
CASES['floor'] = (L + '/diorama/enc_6700.state', poke(dp._ram('11 02 ff ff') + ',' + dp._POKEC) + poke('c915=0,c916=0,c917=ff,c918=ff,c8eb=1', 5) + keys(7, 200, ['a'], 10), 400)

# every case on the Thor's shape in both displays; one of each on the other shapes, and with the other menu settings
JOBS = []
for n in CASES:
    if a.only not in n: continue
    one = not re.search(r'_[245]$', n)
    for d in ('diorama', 'enhanced'):
        JOBS.append((n, d, SIZES[0], 'menus=2'))
        if a.quick or not one: continue
        JOBS += [(n, d, z, 'menus=2') for z in (SIZES[1:] if d == 'diorama' else SIZES[2:3])]
        if d == 'diorama': JOBS.append((n, d, SIZES[0], 'menus=1\nparty_cards=0'))


def run(job):
    n, d, z, ini = job
    state, args, frames = CASES[n]
    w = '%s/%s_%s_%s_%s' % (OUT, n, d, z, re.sub(r'\W', '', ini))
    os.makedirs(w + '/data'); open(w + '/data/settings.ini', 'w').write(ini + '\n')
    cmd = [EXE, L + '/dwm.gbc', '--data', w + '/data', '--state', state, '--size', z, '--' + d, '--hidden', '--shot', '%d:%s/end.png' % (frames, w)] + args
    try: r = subprocess.run(cmd, capture_output=True, text=True, errors='replace', timeout=120, env={**os.environ, 'DWM_WIN_CHECK': '1'})
    except subprocess.TimeoutExpired: return job, ['no end after 120 s'], 0
    bad, shown, f = [], 0, 0
    if r.returncode: bad.append('exit %x' % (r.returncode & 0xffffffff))
    count, first = {}, None
    for line in r.stdout.splitlines():
        if not line.startswith('win '): continue
        f = int(line[4:line.index(':')]); first = f if first is None else first
        shown += ' M' in line
        for t in line.split(' ')[2:]:
            for m in re.findall(r'\[(ON:(.)[^]]*|OUT)\]', t):
                k = t[0] + (m[1] or '!')
                if k in ('UU', 'NN', 'VV') or (k[1] == '!' and k[0] not in 'MPAS'): continue   # the party's own boxes, the enemies' names, the game's menus on each other; the game's own page a little past the edge (Panels)
                count[k] = count.get(k, 0) + 1
                # (a single picture as a battle turns back into the field is nothing anyone reads; a battle's camera takes half a second to settle)
                if count[k] == (30 if k[0] == 'X' else 3): bad.append('%s at +%d: %s' % (k, f - first, line.split(':', 1)[1].strip()[:300]))
    shutil.rmtree(w + '/data', ignore_errors=True)
    return job, bad, shown


failed, none = 0, []
with ThreadPoolExecutor(a.jobs) as pool:
    for (n, d, z, i), bad, shown in pool.map(run, JOBS):
        if not shown and not bad: none.append('%s %s %s' % (n, d, z))
        if not bad: continue
        failed += 1
        print('FAIL %s %s %s %s' % (n, d, z, i.replace('\n', ' ')))
        for b in bad: print('    ' + b, flush=True)
print('%d runs, %d with a window on another; %d showed no message: %s' % (len(JOBS), failed, len(none), ', '.join(none[:12])))
sys.exit(failed > 0)
