# Every place the game can draw as a field, read from the ROM's own tables, against what was looked at
# (12-23: the tournament arena, map 5d, was missing from every review: the list of maps was the dumps
# harvest.sh had managed to make, and nothing compared it with the game).
#
#   python tools/tiles/coverage.py list              every place and its state in tools/tiles/reviewed.txt
#   python tools/tiles/coverage.py dump [MM ...]     local/tiles/map_MM.bin for the maps that have none (a warp
#                                                    onto a screen that exists), and one ver_MM_X_Y_vN.bin
#                                                    for each other picture a screen has
#   python tools/tiles/coverage.py states [MM ...]   local/scenes/states/map_MM_X_Y.state / ..._vN.state
#   python tools/tiles/coverage.py mark HOW NOTE ID ...   write HOW (reviewed, rendered, battle, gb, watched) for IDs
#   python tools/tiles/coverage.py check             exit 1 while any place has no reviewed proof, or no battle, or any scene
#                                                    was never watched
#
# A place (ID): MM_X_Y_vN, a screen of a fixed map with the first version N that has these tiles (the
# screen record's selector byte picks one: a door open, a warp there); floor_NN, a gate floor's tileset;
# battle_MM / battle_floor_NN, a battle on it. Maps that share a tileset and tiles share the picture: the
# first of them stands for all. reviewed: a blind reviewer passed it. gb: drawn as the game's own picture.
# script_MM_NN, scene_NAME: a scripted scene (tools/scenes.py lists them from the scripts); watched: played from start
# to end in Diorama (watch_scenes.py) and its pictures looked at.
import collections, json, os, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(1, os.path.join(ROOT, "tools"))
import scenes  # noqa: E402
LEDGER = os.path.join(HERE, "reviewed.txt")
HEADLESS = os.path.join(ROOT, "build-win", "dwm-headless.exe")
ROM = os.path.join(ROOT, "local", "dwm.gbc")
BASE = os.path.join(ROOT, "local", "diorama", "throne.state")


def places():
    """[{id, map, i, j, v, sel, ts, block, same: [ids of the same picture]}] in map order"""
    r = open(ROM, "rb").read()
    b = lambda a: r[0xb * 0x4000 + a - 0x4000]
    w = lambda a: b(a) | b(a + 1) << 8
    maps, starts = [], set()
    for m in range(112):                                  # the map records (00:26dd), the screens (0b:4b43)
        t = r[0x26dd + 8 * m:0x26e5 + 8 * m]
        W, H, lst = t[2] | t[3] << 8, t[4] | t[5] << 8, w(0x4b43 + 2 * m)
        s = []
        if 0x4000 <= lst < 0x8000:
            for j in range(H // 128):
                for i in range(W // 160):
                    p = w(lst + 2 * (4 * j + i))
                    if 0x4000 <= p < 0x8000: s.append((i, j, p)); starts.add(p)
        maps.append((m, "%02x:%02x" % (t[1], t[0]), s))
    seen = collections.OrderedDict()
    for m, ts, s in maps:
        for i, j, p in s:
            # a record holds six bytes a version and no count: it ends at the next record or at a list it names
            end, a, n = min([x for x in starts if x > p] + [0x8000]), p + 2, 0
            while a + 6 <= end:
                block, ob, wp = "%02x:%02x" % (b(a + 1), b(a)), w(a + 2), w(a + 4)
                if not (0x10 <= b(a + 1) < 0x40 and 0x4000 <= ob < 0x8000 and (0x4000 <= wp < 0x8000 or wp == 0xffff)): break
                end = min([end] + [x for x in (ob, wp) if p < x < 0x8000])
                e = dict(id="%02x_%d_%d_v%d" % (m, i, j, n), map=m, i=i, j=j, v=n, sel=w(p), ts=ts, block=block, same=[])
                k = (ts, block)
                if k in seen: seen[k]["same"].append(e["id"])
                else: seen[k] = e
                a += 6; n += 1
    return list(seen.values())


def wanted():
    """every ID that has to be in the ledger, with what it needs (reviewed or battle)"""
    P = places()
    need = [(p["id"], "reviewed") for p in P] + [("floor_%02x" % n, "reviewed") for n in range(16)]
    done = set()
    for p in P:
        if p["map"] not in done and p["v"] == 0 or p["map"] not in done:
            done.add(p["map"]); need.append(("battle_%02x" % p["map"], "battle"))
    return need + [("battle_floor_%02x" % n, "battle") for n in range(16)] + [(i, "watched") for i in scenes.wanted()]


def ledger():
    out = {}
    if os.path.exists(LEDGER):
        for ln in open(LEDGER, encoding="utf-8"):
            f = ln.split("#")[0].split(None, 2)
            if len(f) >= 2: out[f[0]] = (f[1], f[2].strip() if len(f) > 2 else "")
    return out


def warped(p, xy=None, frames=300, env=None, out=None, shot=None):
    """run the headless port from a warp to place p"""
    d = bytearray(open(BASE, "rb").read())
    base = len(d) - 0x10000
    x, y = xy or (p["i"] * 160 + 88, p["j"] * 128 + 72)
    d[base + p["sel"]] = p["v"]
    for a, v in ((0xc96c, 1), (0xc96d, p["map"]), (0xc96e, 0), (0xc96f, x & 255), (0xc970, x >> 8), (0xc971, y & 255), (0xc972, y >> 8), (0xc88f, 1)):
        d[base + a] = v
    tmp = os.path.join(ROOT, "local", "tiles", "warp_%s.state" % p["id"])
    open(tmp, "wb").write(d)
    a = [HEADLESS, ROM, "--state-in", tmp, "--frames", str(frames)]
    if out: a += ["--state-out", out]
    if shot: a += ["--shot", "%d:%s" % (frames - 1, shot)]
    if env: a += ["--diorama-dump", "%d:%s" % (frames - 10, tmp)]
    subprocess.run(a, env=dict(os.environ, **(env or {})), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    os.remove(tmp)
    for suf in ("_colour.png", "_height.png", "_ui.png", "_bushes.png"):
        if os.path.exists(tmp + suf): os.remove(tmp + suf)


def dump(only):
    import glob
    first = {}
    for p in places():
        if only and "%02x" % p["map"] not in only: continue
        T = os.path.join(ROOT, "local", "tiles")
        if p["map"] not in first:
            first[p["map"]] = True
            out = os.path.join(T, "map_%02x.bin" % p["map"])
            if not os.path.exists(out):
                warped(p, env={"HEADLESS_TILES": out})
                print("map %02x" % p["map"], "ok" if os.path.exists(out) else "NONE")
        if p["v"]:
            out = os.path.join(T, "ver_%s.bin" % p["id"])
            if not os.path.exists(out):
                warped(p, env={"HEADLESS_TILES": out})
                print(p["id"], "ok" if os.path.exists(out) else "NONE")


def states(only):
    """a state per place; a version stands where its screen's first state stands"""
    S = os.path.join(ROOT, "local", "scenes", "states")
    for p in places():
        if only and "%02x" % p["map"] not in only: continue
        name = "map_%02x_%d_%d" % (p["map"], p["i"], p["j"])
        first, out = os.path.join(S, name + ".state"), os.path.join(S, name + ("_v%d" % p["v"]) + ".state")
        xy = None
        if os.path.exists(first):
            g = open(first, "rb").read()[-0x10000:]
            xy = (g[0xff92] | g[0xff93] << 8, g[0xff95] | g[0xff96] << 8)
            if g[p["sel"]] == p["v"]: continue            # the first state shows this version already
        else: out = first
        if not os.path.exists(out): warped(p, xy, out=out); print(os.path.basename(out))


def report(full):
    L, bad = ledger(), []
    n = collections.Counter()
    for i, need in wanted():
        how = L.get(i, ("never", ""))[0]
        n[need, how] += 1
        ok = how == need or how == "gb"
        if not ok: bad.append((i, need, how))
        if full: print("%-14s %-9s %s" % (i, how, L.get(i, ("", ""))[1]))
    for (need, how), c in sorted(n.items()): print("%s wanted: %d %s" % (need, c, how))
    if bad: print("MISSING %d: %s" % (len(bad), " ".join("%s(%s)" % (i, h) for i, _, h in bad)))
    else: print("every place has a reviewed proof and a battle, every scene was watched")
    return 1 if bad else 0


def mark(how, note, ids):
    assert how in ("reviewed", "rendered", "battle", "gb", "watched"), how
    known = {i for i, _ in wanted()}
    L = ledger()
    for i in ids:
        if i not in known: sys.exit("no such place: " + i)
        L[i] = (how, note)
    with open(LEDGER, "w", encoding="utf-8", newline="\n") as f:
        f.write("# Which places of the game were looked at in Diorama (coverage.py; don't edit: coverage.py mark)\n")
        for i, _ in wanted():
            if i in L: f.write("%-14s %-9s %s\n" % (i, L[i][0], L[i][1]))


if __name__ == "__main__":
    c = sys.argv[1] if len(sys.argv) > 1 else ""
    if c == "list": report(True)
    elif c == "check": sys.exit(report(False))
    elif c == "dump": dump(sys.argv[2:])
    elif c == "states": states(sys.argv[2:])
    elif c == "mark": mark(sys.argv[2], sys.argv[3], sys.argv[4:])
    else: sys.exit("coverage.py list | check | dump | states | mark HOW NOTE ID ...")
