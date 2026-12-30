"""Does the Diorama picture flash as you walk? Frame to frame, which no still shows (12-23).

  python tools/check_flicker.py [--exe build-win/dwm-thor.exe] [--rom local/dwm.gbc] [--sizes 1280x720]
                                [--hz 60] [--frames 420] [--keep DIR] [WALK ...]

A WALK is a state (NAME.state: a made-up walk from there, the same each time) or a recording of play
(NAME with NAME.inputs beside NAME.state: --replay). With none, the states in WALKS below that exist are
walked (STATE=x: another made-up walk from it). Each runs hidden and silent through `dwm-thor --replay --pace HZ --flicker FILE`: the app's own
loop on a clock of HZ pictures a second. In every picture 32 x 18 patches are averaged; three things fail:

  lift  the whole picture goes lighter or darker at once: the middle patch's change from one picture to
        the next, off the changes round it (the camera going past darker ground is steady), more than LIFT
        (of 255) past the Game Boy picture's own middle change. (12-23: the glare
        read the picture's corner pixel for everything past its edge: +6 on one step, -5 on the next.)
  blip  a patch that jumps and is back on the next picture, by more than BLIP, while the Game Boy picture
        did nothing of the kind.

  veil  a white fade at once (more than VEIL of the way) over a picture the Game Boy does not make lighter
        (12-23: every step on lava or swamp, for 8 frames).

Otherwise pictures with a fade, a message, a menu, a battle or a map change on either side are left out.
Exit 1 when any walk fails, 2 when none could run. Under a minute.
"""
import argparse, concurrent.futures as cf, os, random, shutil, subprocess, sys, tempfile
import numpy as np

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WALKS = ['local/diorama-work/cov/fl/floor_03_0.state=b', 'local/diorama-work/cov/fl/floor_0c_1.state', 'local/diorama-work/cov/fl/floor_0d_0.state=b', 'local/diorama-work/cov/fl/floor_0e_0.state', 'local/diorama-work/cov/fl/floor_06_0.state', 'local/scenes/states/map_00_0_0.state',
         'local/scenes/states/map_04_0_0.state', 'local/scenes/states/map_3d_0_0.state', 'local/scenes/states/map_46_0_0.state']
LIFT, BLIP, VEIL = 1.5, 45.0, 0.1
N = 32 * 18
REC = np.dtype([('mean', '<f4', N), ('top', 'u1', N), ('gb', '<f4', N)])


def walk_inputs(frames, seed):
    """buttons and flags a frame (src/app/assist.h): legs of 1 to 5 blocks, short stops, some of it running"""
    r, out = random.Random(seed), bytearray()
    while len(out) < frames * 2:
        d = r.choice([0x10, 0x20, 0x40, 0x80])
        b = 0x02 if r.random() < 0.3 else 0
        for _ in range(22 * r.randint(1, 5)):
            out += bytes([d | b, (2 if b else 0) | 4 | 8])   # REC_RUN, REC_GLIDE | REC_WORLD
        for _ in range(r.randint(0, 12)):
            out += bytes([0, 4 | 8])
    return bytes(out[:frames * 2])


def run(a, walk, size, tmp):
    walk, _, seed = walk.partition('=')
    name = os.path.splitext(os.path.basename(walk))[0]
    base = os.path.join(tmp, f'{name}_{size}')
    os.makedirs(base + '_data', exist_ok=True)
    stem = walk[:-6] if walk.endswith('.state') else walk
    if walk.endswith('.state') and not os.path.exists(stem + '.inputs'):
        shutil.copy(walk, base + '.state')
        with open(base + '.inputs', 'wb') as f:
            f.write(b'DWMREC1\0' + bytes([1]) + walk_inputs(a.frames, f'{name}{a.seed or seed}'))
        stem = base
    log = base + '.txt'
    cmd = [os.path.abspath(a.exe), os.path.abspath(a.rom), '--data', base + '_data', '--no-resume', '--diorama', '--replay', os.path.abspath(stem),
           '--pace', str(a.hz), '--size', size, '--flicker', log]
    with open(base + '.log', 'w') as f:
        try:
            rc = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=a.timeout).returncode
        except subprocess.TimeoutExpired:
            return name, size, 'timed out'
    if rc:
        return name, size, f'the program ended with {rc}: ' + open(base + '.log').read()[-200:]
    return name, size, measure(log)


def measure(log):
    rows = [l.split() for l in open(log)][1:]
    pics = np.fromfile(log + '.bin', REC)
    n = min(len(rows), len(pics))
    rows, m, gb = rows[:n], pics['mean'][:n], pics['gb'][:n]
    # game time shown mean max bloom over nan px pz fx fz fade heights colours map floor flags screen battle
    plain = np.array([r[2] == '1' and float(r[12]) == 0 and r[17] == '00' and float(r[19]) == 0 for r in rows])
    place = [(r[15], r[16]) for r in rows]
    same = np.array([place[i] == place[i + 1] for i in range(n - 1)])
    ok = plain[1:] & plain[:-1] & same
    fade, light = np.array([float(r[12]) for r in rows]), gb.mean(axis=1)
    veil = [i + 2 for i in range(n - 1) if same[i] and fade[i + 1] - fade[i] > VEIL and fade[i + 1] > VEIL and light[i + 1] - light[i] < 1 and float(rows[i + 1][19]) == 0]
    moved = sum(1 for i in range(n - 1) if ok[i] and rows[i][8:10] != rows[i + 1][8:10])
    d, g = np.diff(m, axis=0), np.diff(gb, axis=0)
    med = np.median(d, axis=1)
    med = med - np.array([np.median(med[max(i - 2, 0):i + 3]) for i in range(n - 1)])
    lift = np.where(ok, np.maximum(np.abs(med) - np.abs(np.median(g, axis=1)), 0), 0)
    ok2 = ok[1:] & ok[:-1]
    back = np.where(np.sign(d[1:]) != np.sign(d[:-1]), np.minimum(np.abs(d[1:]), np.abs(d[:-1])), 0)   # there and back
    own = np.abs(g[1:]).max(axis=1) + np.abs(g[:-1]).max(axis=1)      # (the patches are not over the same ground)
    blip = np.where(ok2, back.max(axis=1) - own, 0)
    return dict(pictures=int(ok.sum()), moved=moved, lifts=[int(i) + 2 for i in np.nonzero(lift > LIFT)[0]], lift=float(lift.max(initial=0)),
                blips=[int(i) + 2 for i in np.nonzero(blip > BLIP)[0]], blip=float(blip.max(initial=0)), veils=veil)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('walks', nargs='*')
    p.add_argument('--exe', default=os.path.join(HERE, 'build-win', 'dwm-thor.exe'))
    p.add_argument('--rom', default=os.path.join(HERE, 'local', 'dwm.gbc'))
    p.add_argument('--sizes', default='1280x720')
    p.add_argument('--hz', default='60')
    p.add_argument('--frames', type=int, default=360)
    p.add_argument('--seed', default='', help='another made-up walk')
    p.add_argument('--jobs', type=int, default=6)
    p.add_argument('--timeout', type=int, default=60)
    p.add_argument('--keep', help='keep the logs here')
    a = p.parse_args()
    walks = a.walks or [os.path.join(HERE, w) for w in WALKS]
    gone = [w for w in walks if not (os.path.exists(w.split('=')[0]) or os.path.exists(w + '.state'))]
    for w in gone:
        print('check_flicker: NOT RUN, no', w)
    walks = [w for w in walks if os.path.exists(w.split('=')[0]) or os.path.exists(w + '.state')]
    if not walks:
        print('check_flicker: no state to walk from')
        return 2
    tmp = a.keep or tempfile.mkdtemp(prefix='flicker')
    os.makedirs(tmp, exist_ok=True)
    bad = ran = 0
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for name, size, r in ex.map(lambda j: run(a, j[0], j[1], tmp), [(w, s) for w in walks for s in a.sizes.split(',')]):
            if isinstance(r, str):
                print(f'{name:16} {size:9} NOT RUN: {r}')
                bad += 1
                continue
            ran += r['pictures'] > 0
            fail = bool(r['lifts'] or r['blips'] or r['veils'])
            bad += fail
            print(f"{name:16} {size:9} {r['pictures']:4} pictures, {r['moved']:4} walking: lift {r['lift']:5.2f} ({len(r['lifts'])}), "
                  f"blip {r['blip']:6.1f} ({len(r['blips'])}), veil {len(r['veils'])}" + ('  FAILS at picture ' + ', '.join(map(str, (r['lifts'] + r['blips'] + r['veils'])[:6])) if fail else ''))
    if not a.keep:
        shutil.rmtree(tmp, ignore_errors=True)
    if not ran:
        print('check_flicker: no picture to judge')
        return 2
    print('flashes' if bad else 'no flashes')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
