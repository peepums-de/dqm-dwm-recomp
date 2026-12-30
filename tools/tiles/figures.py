# Which figures (people, monsters, the party) the scenery hides, for every test state (12-23, round 23: a
# guard of map 00 lay inside a flight of steps, see-through, and no review had asked after the figures).
#
#   python tools/tiles/figures.py OUTDIR [--jobs 4] [--frame 60] [--all] STATE ...
#
# Renders each state hidden (OUTDIR/NAME.png, 1280x720, and NAME_gb.png, the Game Boy's picture) with
# DWM_FIG_SEEN=1 and prints a line for each figure: what the program knows of it, and how much of it is
# seen past the scenery. Without --all only the ones to look at: a third or more hidden, feet more than 3
# from the ground under them, or lying flat. A figure the game itself draws behind something is fine: look.
import concurrent.futures, os, re, shutil, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
ROM = os.path.join(ROOT, "local", "dwm.gbc")
EXE = os.environ.get("DWM_THOR_EXE") or os.path.join(ROOT, "build-win", "dwm-thor.exe")
HEADLESS = os.path.join(ROOT, "build-win", "dwm-headless.exe")
P = re.compile(r"figp (\d+) (\d+) member (-?\d+) list (\d+) box (-?\d+) (-?\d+) (-?\d+) (-?\d+) z (\S+) lift (\S+) rise (\S+) flat (\S+) ground (-?\d+) kind (-?\d+) mat (-?\d+)")


def run(state, out, frame):
    name = os.path.basename(state)[:-6]
    data, png = os.path.join(out, "data_" + name), os.path.join(out, name + ".png")
    os.makedirs(data, exist_ok=True)
    env = dict(os.environ, DWM_FIG_SEEN="1", SDL_AUDIO_DRIVER="dummy")
    try:
        r = subprocess.run([EXE, ROM, "--no-resume", "--data", data, "--state", state, "--diorama", "--size", "1280x720", "--shot", "%d:%s" % (frame, png)],
                           env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=60)
        subprocess.run([HEADLESS, ROM, "--state-in", state, "--frames", str(frame + 1), "--shot", "%d:%s" % (frame, png[:-4] + "_gb.png")],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
    except subprocess.TimeoutExpired: return name, None
    finally: shutil.rmtree(data, ignore_errors=True)
    # the last frame: its pieces, then their samples (the cards drawn are the pieces in order)
    pieces, last, seen = {}, {}, []
    for ln in r.stderr.decode("utf-8", "replace").splitlines():
        m = P.match(ln)
        if m:
            if m[1] == "0": pieces = {}
            pieces[int(m[1])] = m.groups()
        elif ln.startswith("figs end"): last, seen, cur = pieces, cur, []
        elif ln.startswith("figs "):
            f = ln.split()
            if f[1] == "0": cur = []
            cur.append((int(f[2]), int(f[3])))
    figs = {}
    for i, g in last.items():
        if i < len(seen):
            e = figs.setdefault(g[1], [g, 0, 0])
            e[1] += seen[i][0]; e[2] += seen[i][1]
    return name, list(figs.values())


def main():
    a, jobs, frame, every = sys.argv[1:], 4, 60, False
    if "--jobs" in a: i = a.index("--jobs"); jobs = int(a[i + 1]); del a[i:i + 2]
    if "--frame" in a: i = a.index("--frame"); frame = int(a[i + 1]); del a[i:i + 2]
    if "--all" in a: a.remove("--all"); every = True
    out, states = os.path.abspath(a[0]), a[1:]
    os.makedirs(out, exist_ok=True)
    n = 0
    with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
        for name, figs in ex.map(lambda s: run(s, out, frame), states):
            if figs is None: print(name, "NO PICTURE"); continue
            for g, s, t in figs:
                member, lst = int(g[2]), int(g[3])
                z, lift, rise, flat, ground = (float(x) for x in g[8:13])
                if not t: continue   # out of the picture
                n += 1
                why = []
                if s * 3 < t * 2: why.append("HIDDEN")
                if flat: why.append("FLAT")
                elif ground > -900 and abs(rise + min(lift, 0) - max(ground, -6)) > 3: why.append("FEET")
                if every or why:
                    print("%-14s %s %3d%% seen  x %s..%s y %s..%s z %.1f lift %.1f rise %.1f ground %d kind %s mat %s  %s" % (
                        name, "party%d" % member if member >= 0 and lst < 2 else "person" if lst < 2 else "next  ", 100 * s // t, g[4], g[6], g[5], g[7], z, lift, rise, ground, g[13], g[14], " ".join(why)), flush=True)
    print(n, "figures in", len(states), "states")


if __name__ == "__main__": main()
