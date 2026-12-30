# Watch the game's scripted scenes in Diorama (12-23, round 23): each scene of tools/scenes.py played from its
# start to its end in a hidden run of the app, beside the Game Boy's picture.
#
#   python tools/tiles/watch_scenes.py run [ID ...] [--again] [--limit N] [--minutes M]   the scenes without a result, in story order
#   python tools/tiles/watch_scenes.py table         local/scenes23/results.txt: what the measures say, one line a run
#   python tools/tiles/watch_scenes.py sheet ID ...  local/scenes23/ID[_no|_lose]/strip.png again from the kept frames
#   python tools/tiles/watch_scenes.py board OUT.png NAME ...   several strips on one picture
#
# A run (src/app/watch.h, --watch) starts from local/diorama/throne.state with what the scene needs written in:
# its flags and variables (from the tests on its way), the screen's version that has the people it moves, and a
# warp to where a player would start it: beside the person, on the tile, or where the game puts one who arrives.
# `_no` answers NO, `_lose` loses the battles: only made when the first run left commands of the scene unrun.
import collections, json, os, re, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path[:0] = [HERE, os.path.join(ROOT, "tools")]
import scenes as S  # noqa: E402
OUT = os.environ.get("DWM_WATCH_OUT", os.path.join(ROOT, "local", "scenes23"))
EXE = os.environ.get("DWM_THOR_EXE", os.path.join(ROOT, "build-win", "dwm-thor.exe"))
BASE = os.path.join(ROOT, "local", "diorama", "throne.state")
STATES = [os.path.join(ROOT, "local", "scenes", "states")]
EVERY = int(os.environ.get("DWM_WATCH_EVERY", "20"))
SCREENS = S.screens()
WARPS = S.warps_in()


def spot(m, idx, sel, v):
    """a walkable place on a screen: where scene.py's state of it stands"""
    i, j = idx % 4, idx // 4
    for d in STATES:
        for n in ("map_%02x_%d_%d_v%d.state" % (m, i, j, v), "map_%02x_%d_%d.state" % (m, i, j)):
            p = os.path.join(d, n)
            if os.path.exists(p):
                g = open(p, "rb").read()[-0x10000:]
                return g[0xff92] | g[0xff93] << 8, g[0xff95] | g[0xff96] << 8
    return i * 160 + 88, j * 128 + 72


def setup(p):
    """(pokes {address: value}, (x, y), facing) for a scene"""
    m, mem, flags = p["map"], {}, {}
    not_ = collections.defaultdict(set)
    screen, notscreen = None, set()
    for c in p["cond"]:
        if c[0] == "flag": flags[c[1]] = c[2]
        elif c[0] == "byte":
            if c[3]: mem[c[1]] = c[2]
            else: not_[c[1]].add(c[2])
        elif c[0] == "screen":
            if c[2]: screen = c[1]
            else: notscreen.add(c[1])
        elif c[1] == "if 100 species" and c[3]: mem.update({a: 0xff for a in range(0xca94, 0xcab4)})
    who = max([i[1][0] & 255 for i in p["code"].values() if i[0] in S.MOVES or i[0] in (0x47, 0x48, 0x49, 0x4a)] + [0])
    xy, face, best = None, 2, None
    recs = SCREENS.get(m, [])
    if p["script"] and p["starts"]:
        for s in p["starts"]:
            g = s[6] if len(s) > 6 else m
            n = sum(1 for e in next(r[3] for r in SCREENS[g] if r[:3] == s[1:4]) if not e[0] & 0x80)
            bad = (n < who) * 4 + (s[2] in mem and mem[s[2]] != s[3]) * 8 + (s[3] in not_[s[2]]) * 8 + (screen is not None and s[1] != screen) * 8
            if best is None or bad < best[0]: best = (bad, s, g)
        _, s, m = best
        mem[s[2]] = s[3]
        i, j = s[1] % 4, s[1] // 4
        bx, by = s[4][2], s[4][3]
        # beside the person, on a tile people can stand on as far as the screen's lists say: below it first
        taken = {(e[2], e[3]) for r in SCREENS[m] if r[:3] == s[1:4] for e in r[3] if not e[0] & 0x80}
        dx, dy, face = 0, 0, 2
        if s[0] != "step":
            for dx, dy, face in ((0, 1, 2), (-1, 0, 3), (1, 0, 1), (0, -1, 0)):
                if (bx + dx, by + dy) not in taken and 0 <= bx + dx < 10 and 0 <= by + dy < 8: break
        xy = (i * 160 + (bx + dx) * 16 + 8, j * 128 + (by + dy) * 16 + 8)
    else:
        cand = [r for r in recs if (screen is None or r[0] == screen) and r[0] not in notscreen]
        def bad(r):
            n = sum(1 for e in r[3] if not e[0] & 0x80)
            return ((n < who) * 4 + (r[1] in mem and mem[r[1]] != r[2]) * 8 + (r[2] in not_[r[1]]) * 8, n - who if n >= who else 9, r[2])
        if cand:
            r = min(cand, key=bad)
            mem.setdefault(r[1], r[2])
            i, j = r[0] % 4, r[0] // 4
            here = [q for q, n in WARPS[m].most_common() if q[0] // 160 == i and q[1] // 128 == j]
            xy = here[0] if here else spot(m, *r[:3])
            # (walks in from below before anybody speaks: starts that much further down, not in front of the throne)
            up = 0
            for k in sorted(p["code"]):
                op, arg = p["code"][k][:2]
                if op == "msg": break
                if op == 0x0b and arg[0] & 255 == 0 and arg[1] > 32767: up += 65536 - arg[1]
            if up and xy[1] % 128 + up <= 124: xy = (xy[0], xy[1] + up)
    for a, bads in not_.items():
        if a not in mem: mem[a] = next(x for x in range(256) if x not in bads)
    return m, mem, flags, xy or (88, 72), face


def arena(m, mem):
    """what the counter's script does before a match (command 1f, ScriptCmdSetUpThreeEnemyBattle 04:5d5b, and in the
    coliseum 5c, which rolls its teams): the enemies, and the opponent's and the monsters' figures. Without it the
    match is against an empty record that asks to join, for ever"""
    out, first = {}, lambda t: S.r[0x14 * 0x4000 + 0xc1d + 25 * t]
    if m == 0x5d:
        c, k = mem.setdefault(0xd9ce, 0), min(mem.setdefault(0xd9cd, 0), 2)
        mem[0xd999] = 4 if c == 9 else (1, 1, 2, 3)[mem[0xd9cd]] if c == 8 else 0      # (the arena's story version: 06's script, BattleStateExit 50:640a)
        T = [0x1e1, 0x1e2, 0x1e3] if c == 9 else [0xe0 + 3 * (c * 3 + k) + i for i in range(3)]
        o = 4 * 0x4000 + 0x1e22 + 2 * (c * 3 + k)
        figs = [(S.r[o], S.r[o + 1])] + [(first(t) + 0x10 & 255, 1) for t in (T[1], T[0], T[2])]
    else:
        teams = [[0xe0 + 9 * n + i for i in range(3)] for n in range(3)]
        T = teams[min(mem.get(0xd9cd, 0), 2)]
        figs = [(first(t) + 0x10 & 255, 1) for t in T]
        for a, t in ((0xd9d1, teams[1]), (0xd9d9, teams[2])):
            for i, x in enumerate(t): out[a + 2 * i], out[a + 2 * i + 1] = x & 255, x >> 8
        out[0xd9d0] = 1      # (the prize: an item)
    for i, x in enumerate(T): out[0xda03 + 2 * i], out[0xda04 + 2 * i] = x & 255, x >> 8
    for i, (a, b) in enumerate(figs): out[0xd7ca + 2 * i], out[0xd7cb + 2 * i] = a, b
    out.update({0xda02: 2, 0xda09: 1})
    return out


def make_state(p, path):
    d = bytearray(open(BASE, "rb").read())
    b = len(d) - 0x10000
    m, mem, flags, (x, y), face = setup(p)
    if m in (0x5d, 0x52):
        for a, v in arena(m, mem).items(): d[b + a] = v
    for n in range(0x100, 0x180): d[b + 0xd99b + n // 8] &= ~(0x80 >> (n & 7)) & 255        # (nothing of the end of the story)
    for n in range(0xe0, 0x100): d[b + 0xd99b + n // 8] &= ~(0x80 >> (n & 7)) & 255
    for n, on in flags.items():
        k, bit = b + 0xd99b + n // 8, 0x80 >> (n & 7)
        d[k] = d[k] | bit if on else d[k] & ~bit
    floor = m == 0x70
    if floor: x, y = 0, 0
    for a, v in [(0xc96c, 1), (0xc96d, 0 if floor else m), (0xc96e, 0x80 if floor else 0), (0xc96f, x & 255), (0xc970, x >> 8), (0xc971, y & 255), (0xc972, y >> 8),
                 (0xc88f, 1), (0xc935, 3), (0xc939, 1), (0xc93a, 9)] + [(0xca51 + i, 0xff) for i in range(20)] + list(mem.items()):
        d[b + a] = v
    if p["map"] == 0x5d or p["map"] == 0x52: d[b + 0xc936] = 0
    for k in range(0, 0x40, 8): d[b + 0xc180 + k:b + 0xc188 + k] = bytes([0x2b, 0x3e, 0x49, 0x42, 0xf0, 0xf0, 0xf0, 0xf0])   # (the names a message puts in: without an end they print for ever)
    open(path, "wb").write(d)
    return mem


LONGEST = int(os.environ.get("DWM_WATCH_MAX", "9000"))     # frames (45_00 and the endings run longer)
MODES = {o[0]: o[2] for o in S.OTHER}


def run(p, how=""):
    """one run: how "" the plain one, "no", "lose". Writes local/scenes23/ID[_how]/ and result.json"""
    name = p["id"] + ("_" + how if how else "")
    d = os.path.join(OUT, name)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.join(d, "f")); os.makedirs(os.path.join(OUT, "data", name), exist_ok=True)
    st = os.path.join(d, "start.state")
    log = os.path.join(d, "log.txt").replace("\\", "/")
    a = [EXE, S.ROM, "--no-resume", "--data", os.path.join(OUT, "data", name), "--diorama", "--size", os.environ.get("DWM_WATCH_SIZE", "640x360"),
         "--shot-every", "%d:%s" % (EVERY, os.path.join(d, "f", "f"))]
    env = dict(os.environ, DWM_SHOT_GB="1", DWM_UI_CHECK="1", SDL_AUDIO_DRIVER="dummy")
    if p["id"] in MODES:
        mode, sub = MODES[p["id"]]
        frames = {"scene_intro": 2000, "scene_title": 2600, "scene_start_menu": 900, "scene_staff_roll": 4500}.get(p["id"], 1500)
        a += ["--watch", "%s:0:0:m" % log, "--watch-max", str(frames)]
        if mode or sub:
            a += ["--state", BASE] + [x for k, v in ((0xc88a, mode), (0xc88b, sub), (0xc88c, 0), (0xc88d, 0), (0xc88e, 1)) for x in ("--poke", "5:%x=%x" % (k, v))]
        elif p["id"] == "scene_title": a += ["--press", "300:a", "--press", "420:a", "--press", "540:a", "--press", "2000:start"]
    else:
        env["DWM_WATCH_MEM"] = ",".join("%x=%x" % x for x in make_state(p, st).items() if x[0] >= 0xd900)
        a += ["--state", st, "--watch", "%s:%x:%x:%s" % (log, p["map"], p["script"], {"": "y", "no": "n", "lose": "l"}[how]), "--watch-max", str(LONGEST)]
    t = time.time()
    try:
        r = subprocess.run(a, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=max(170, LONGEST // 50))
        code, err = r.returncode, r.stderr.decode("utf-8", "replace")
    except subprocess.TimeoutExpired as e: code, err = "timeout", (e.stderr or b"").decode("utf-8", "replace")
    open(os.path.join(d, "err.txt"), "w", encoding="utf-8").write(err)
    res = measure(p, d, code, err)
    res.update(secs=round(time.time() - t), how=how)
    json.dump(res, open(os.path.join(d, "result.json"), "w"), indent=1)
    if os.path.exists(st): os.remove(st)
    shutil.rmtree(os.path.join(OUT, "data", name), ignore_errors=True)
    return res


def measure(p, d, code, err):
    from PIL import Image, ImageStat
    L = open(os.path.join(d, "log.txt"), encoding="utf-8").read().splitlines() if os.path.exists(os.path.join(d, "log.txt")) else []
    seen = {int(x.split()[4], 16) for x in L if " word " in x and int(x.split()[2], 16) == p["map"]} if "code" in p else set()
    # a command that goes straight on is never seen at a frame's end: what ran is what lies on the way between two seen words
    ran = set(seen)
    if "code" in p:
        C = p["code"]
        def before(x):   # a word is seen at the command's last operand: the command it belongs to
            for a, i in C.items():
                if i[0] in ("msg", "end"): n = 1
                else: n = 1 + S.OPS[i[0]][1]
                if a <= x < a + 2 * n: return a
        at = [before(int(x.split()[4], 16)) for x in L if " word " in x and int(x.split()[2], 16) == p["map"]]
        at = [x for x in at if x is not None]
        ran = set(at)
        for x, y in zip(at, at[1:]):
            # the shortest way of commands from x to y
            prev, todo = {x: None}, [x]
            while todo and y not in prev:
                q = todo.pop(0)
                for z in C[q][2:4]:
                    if z in C and z not in prev: prev[z] = q; todo.append(z)
            while y in prev and y is not None: ran.add(y); y = prev[y]
        ends = [a for a, i in C.items() if i[2] is None and i[3] is None]
        shows = {a for a, i in C.items() if i[0] in S.MOVES | S.PATCH | S.SCREEN | S.BATTLES | S.WARPS or i[0] == "msg"}
    last = next((x for x in L if " end " in x and "frames3d" in x), "")
    out = dict(id=p["id"], code=code, began=bool(re.search(r"began 1", last)), over=" end over" in last, frames=int(last.split()[0]) if last else 0)
    for k in ("frames3d", "flat", "missing", "outside"):
        q = re.search(k + r" (\d+)", last)
        out[k] = int(q.group(1)) if q else None
    if "code" in p:
        out.update(ran=len(ran), of=len(C), shown=len(ran & shows), shows=len(shows), reached_first=p["first"] in ran,
                   unrun=["%04x" % a for a in sorted(shows - ran)])
        out["reached_end"] = any(a in ran for a in ends) or out["over"] and p["first"] in ran
    # the frames: one colour here and not on the Game Boy
    F = sorted(f for f in os.listdir(os.path.join(d, "f")) if not f.endswith("_gb.png"))
    blank = []
    for f in F:
        h = Image.open(os.path.join(d, "f", f)).convert("RGB").resize((160, 90)); g = Image.open(os.path.join(d, "f", f[:-4] + "_gb.png")).convert("RGB")
        s, q = max(ImageStat.Stat(h).stddev), max(ImageStat.Stat(g).stddev)
        if s < 6 and q > 25: blank.append(int(f[2:7]))
    out["blank"] = blank
    out["none"] = sorted(set(re.findall(r"none frame \d+ (line \d+ map \w+ floor \d flags \w+ mode \w+)", err)))
    out["uicheck"] = len(re.findall(r"^uicheck", err, re.M))
    out["what"] = [x for x in L if " missing " in x and " end " not in x or " outside " in x and " end " not in x][:40]
    sheet(d, F)
    return out


def key_frames(d, F, most=12):
    """the frames that differ most from each other (the field, not the letters of a message), in order"""
    from PIL import Image, ImageChops, ImageStat
    T = [(f, Image.open(os.path.join(d, "f", f)).convert("RGB").resize((80, 45), Image.BILINEAR).crop((0, 0, 80, 29))) for f in F]
    if not T: return []
    def diff(a, b):
        s = ImageStat.Stat(ImageChops.difference(a[1], b[1]))
        return max(s.mean) * 2 + max(s.stddev)
    keep, far = [0], [1e9] * len(T)
    while len(keep) < min(most, len(T)):
        for k in range(len(T)): far[k] = min(far[k], diff(T[k], T[keep[-1]]))
        k = max(range(len(T)), key=lambda x: far[x])
        if far[k] < 4: break
        keep.append(k)
    return [T[k][0] for k in sorted(keep)]


def spread_frames(d, F, most=10):
    """frames spread over the scene's time, the battles and the warp's waves left out: the key frames alone are mostly those"""
    log = os.path.join(d, "log.txt")
    if not os.path.exists(log): return []
    from PIL import Image, ImageChops, ImageStat
    out, mode, at, warp = [], 1, {}, []
    for x in open(log, encoding="utf-8"):
        q = x.split()
        if len(q) > 2 and q[1] == "mode": at[int(q[0])] = int(q[2], 16)
        if len(q) > 4 and q[1] == "mode" and at: warp.append(int(q[0]))
    ev = sorted(at.items())
    for f in F:
        n = int(f[2:7]); mode = next((m for t, m in reversed(ev) if t <= n), 1)
        if mode == 2 or any(0 < t - n < 160 for t in warp if at.get(t) == 1 and t > 60): continue
        out.append(f)
    if len(out) <= most: return out
    return [out[round(i * (len(out) - 1) / (most - 1))] for i in range(most)]


def sheet(d, F, most=12):
    """strip.png: the scene's key frames, the 3D picture (cut to its middle) with the Game Boy's in its corner"""
    from PIL import Image, ImageDraw
    K = sorted(set(key_frames(d, F, 10)) | set(spread_frames(d, F, 14)))
    w, hh = 304, 200
    o = Image.new("RGB", (6 * (w + 4), max(1, (len(K) + 5) // 6) * (hh + 4)), (90, 20, 90))
    for n, f in enumerate(K):
        g = Image.open(os.path.join(d, "f", f[:-4] + "_gb.png")).convert("RGB"); h = Image.open(os.path.join(d, "f", f)).convert("RGB")
        x, y = n % 6 * (w + 4), n // 6 * (hh + 4)
        o.paste(h.resize((356, 200), Image.LANCZOS).crop((26, 0, 330, 200)), (x, y)); o.paste(g.resize((89, 80), Image.LANCZOS), (x + w - 89, y + hh - 80))
        ImageDraw.Draw(o).text((x + 2, y + 1), str(int(f[2:7])), fill=(255, 0, 255))
    o.save(os.path.join(d, "strip.png"))


def board(names, out):
    """several scenes' strips on one picture, each under its name"""
    from PIL import Image, ImageDraw
    A = [(n, Image.open(os.path.join(OUT, n, "strip.png"))) for n in names if os.path.exists(os.path.join(OUT, n, "strip.png"))]
    o = Image.new("RGB", (max(a.width for _, a in A), sum(a.height + 14 for _, a in A)))
    y = 0
    for n, a in A:
        ImageDraw.Draw(o).text((4, y + 1), n, fill=(255, 255, 0)); o.paste(a, (0, y + 14)); y += a.height + 14
    o.save(out)


def result(name):
    f = os.path.join(OUT, name, "result.json")
    return json.load(open(f)) if os.path.exists(f) else None


def job(p):
    r = result(p["id"]) or run(p)
    print(brief(r), flush=True)
    if "code" not in p: return
    C, left = p["code"], set(r["unrun"])
    for how, addr in (("no", S.YESNO), ("lose", S.LOST)):
        if any(i[0] == 0x15 and i[1][0] == addr for i in C.values()) and left and not result(p["id"] + "_" + how):
            r = run(p, how); left &= set(r["unrun"])
            print(brief(r), flush=True)


def brief(r):
    n = r["id"] + ("_" + r["how"] if r["how"] else "")
    s = "%-20s %5d frames %3ds " % (n, r["frames"], r["secs"])
    if "of" in r: s += "%s %s shown %d/%d " % ("began" if r["began"] else "NOT BEGUN", "over" if r["over"] else "NOT OVER", r["shown"], r["shows"])
    s += "flat %s missing %s outside %s" % (r["flat"], r["missing"], r["outside"])
    if r["blank"]: s += " BLANK %s" % r["blank"][:6]
    if r["code"] != 0: s += " EXIT %s" % r["code"]
    if r["none"]: s += " | " + "; ".join(r["none"][:3])
    return s


def main():
    a = sys.argv[1:]
    c = a.pop(0) if a else ""
    again = "--again" in a and not a.remove("--again")
    limit, minutes = 999, 1.7
    for k in ("--limit", "--minutes"):
        if k in a:
            i = a.index(k); v = float(a[i + 1]); del a[i:i + 2]
            if k == "--limit": limit = int(v)
            else: minutes = v
    P = [dict(id=o[0]) for o in S.OTHER] + [p for p in S.story() if p["kind"] == "scene" and p["used"]]
    if c == "run":
        os.makedirs(OUT, exist_ok=True)
        todo = [p for p in P if p["id"] in a] if a else [p for p in P if "code" not in p or not S.owner(p)]
        if again:
            for p in todo:
                for s in ("", "_no", "_lose"): shutil.rmtree(os.path.join(OUT, p["id"] + s), ignore_errors=True)
        todo = [p for p in todo if not result(p["id"])][:limit]
        t0 = time.time()
        def one(p):
            if time.time() - t0 < minutes * 60: job(p)
        with ThreadPoolExecutor(int(os.environ.get("DWM_RENDER_JOBS", "4"))) as ex: list(ex.map(one, todo))
        print("left: %d" % sum(not result(p["id"]) for p in todo))
    elif c == "table":
        with open(os.path.join(OUT, "results.txt"), "w", encoding="utf-8") as f:
            for p in P:
                for s in ("", "_no", "_lose"):
                    r = result(p["id"] + s)
                    if r: f.write(brief(r) + "\n")
        print(open(os.path.join(OUT, "results.txt"), encoding="utf-8").read())
    elif c == "board": board(a[1:], a[0])
    elif c == "sheet":
        for n in a:
            d = os.path.join(OUT, n); sheet(d, sorted(f for f in os.listdir(os.path.join(d, "f")) if not f.endswith("_gb.png")))
    else: sys.exit("watch_scenes.py run [ID ...] [--again] [--limit N] [--minutes M] | table | board OUT NAME ... | sheet ID ...")


if __name__ == "__main__": main()
