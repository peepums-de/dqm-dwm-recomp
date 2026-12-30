# The scene tool: read a map as what it is (platforms, cliffs, doors, ladders...), build it, check it,
# and make proof sheets. Design: Fable's tool design (12-18); catalog format: tools/tiles/catalog/README.md.
#
#   python tools/tiles/scene.py build MM        catalog + scenes/MM.txt fixes -> tools/tiles/levels/MM.txt
#                                               (what the port builds from) and local/scenes/MM.json
#                                               and each other version of its screens (ver_MM_X_Y_vN.bin, tools/
#                                               tiles/coverage.py dump: a door open, a stall, a warp there):
#                                               its own grids in the levels file, told by the screen's tiles
#   MM can be a version (02_2_0_v1) for at, overlay, check and proof (state local/cov/MM_X_Y_vN.state).
#   python tools/tiles/scene.py at MM C R       one tile: key, palette, role, level, and the line that decided it
#   python tools/tiles/scene.py overlay MM      local/scenes/MM_overlay.png: tinted by level, roles marked
#   python tools/tiles/scene.py check MM        the port's own build (DWM_DIORAMA_SCENE_DUMP) against the scene:
#                                               S1 walkable flat, S2 ground never a face, S5/R3 one object
#                                               one piece, R2 nothing far above the map's top level, S9
#                                               every tile labelled, W3 (tilesets with place=sky in
#                                               materials.txt) no water anywhere and nothing solid where
#                                               the picture is open sky. Exit 1 on a failure
#   python tools/tiles/scene.py proof MM [--user]  local/proofs/MM_X_Y.png per screen (agent sheet: original,
#                                               overlay, game camera, side, top, the checks; --user: original,
#                                               game camera, side view, notes)
#
# Needs the map's dump (local/tiles/map_MM.bin) and, for check and proof, its screen states
# (local/scenes/states/map_MM_X_Y.state). Everything it writes under local/ is game graphics: never
# commit or upload it.
import collections, glob, json, os, struct, subprocess, sys

sys.path.insert(0, os.path.dirname(__file__))
import tiles
from tiledump import Dump, rgb, TW, TH

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CATALOG = os.path.join(HERE, "catalog")
SCENES = os.path.join(HERE, "scenes")
OUT = os.path.join(ROOT, "local", "scenes")
PROOFS = os.path.join(ROOT, "local", "proofs")
EXE = os.environ.get("DWM_THOR_EXE") or os.path.join(ROOT, "build-win", "dwm-thor.exe")   # (a frozen copy: proofs while the build moves on)
ROM = os.path.join(ROOT, "local", "dwm.gbc")
K_VOID, K_FLOOR, K_WALL, K_WATER, K_LEAVES, K_BANK, K_BUSH, K_SKY = range(8)
WALK = (K_FLOOR, K_BANK, K_BUSH, K_WATER)
# a tile's role as the port reads it (DioramaLevels.roles)
ROLE_CHARS = {"ground": "g", "face": "f", "top": "t", "void": "v", "liquid": "q", "edge": "e", "canopy": "c", "backdrop": "b", "backwall": "w",
              "fringe": "r", "shore": "y", "box": "x",
              "bush": "c", "stairs": "g", "object": "f", "slope": "s"}


def keys_of(spec):
    out = set()
    for part in spec.split(","):
        a, _, b = part.partition("-")
        out.update(range(int(a, 16), int(b or a, 16) + 1))
    return out


def params_of(words):
    return dict(w.split("=", 1) if "=" in w else (w, True) for w in words)


def load_catalogs():
    """{tileset: {'name', 'view', 'lines': [...], 'stamps': [...]}}"""
    out = {}
    for path in sorted(glob.glob(os.path.join(CATALOG, "*.txt"))):
        fam = {"name": None, "view": "room", "lines": [], "stamps": []}
        tilesets = []
        for n, line in enumerate(open(path), 1):
            words = line.split("#")[0].split()
            if not words: continue
            src = "%s:%d" % (os.path.relpath(path, ROOT).replace("\\", "/"), n)
            if words[0] == "family":
                fam["name"] = words[1]
                p = params_of(words[2:])
                i = words.index("tilesets")
                tilesets = words[i + 1].split(",")
                fam["view"] = words[words.index("view") + 1] if "view" in words else p.get("view", "room")
            elif words[0] == "stamp":
                name, size = words[1], words[2]
                w, h = (int(x) for x in size.split("x"))
                cells, k = [], 3
                for row in range(h):
                    cells.append([None if t == "*" else int(t, 16) for t in words[k:k + w]])
                    k += w
                    if row < h - 1:
                        assert words[k] == "/", (src, words[k])
                        k += 1
                fam["stamps"].append({"name": name, "w": w, "h": h, "cells": cells, "role": words[k], "what": words[k + 1],
                                      "params": params_of(words[k + 2:]), "src": src})
            else:
                spec, _, pal = words[0].partition("@")
                fam["lines"].append({"keys": keys_of(spec), "pal": int(pal) if pal else None, "role": words[1],
                                     "what": words[2] if len(words) > 2 else "", "params": params_of(words[3:]), "src": src})
        for ts in tilesets: out[ts] = fam
    return out


def load_fixes(m):
    """scenes/MM.txt: 'fix cA-B rC-D ROLE WHAT [k=v...] [level=X]' and 'note ...' lines"""
    path = os.path.join(SCENES, "%02x.txt" % m)
    fixes = []
    if not os.path.exists(path): return fixes
    for n, line in enumerate(open(path), 1):
        words = line.split("#")[0].split()
        if not words or words[0] != "fix": continue
        c0, _, c1 = words[1][1:].partition("-")
        r0, _, r1 = words[2][1:].partition("-")
        fixes.append({"c": (int(c0), int(c1 or c0)), "r": (int(r0), int(r1 or r0)), "role": words[3],
                      "what": words[4] if len(words) > 4 else "", "params": params_of(words[5:]),
                      "src": "tools/tiles/scenes/%02x.txt:%d" % (m, n)})
    return fixes


VER = None   # a version of one screen, "X_Y_vN": what every step below reads instead of the map's first picture


def dump_of(m, first=False):
    if VER and not first: return Dump(os.path.join(ROOT, "local/tiles/ver_%02x_%s.bin" % (m, VER)))
    return Dump(os.path.join(ROOT, "local/tiles/map_%02x.bin" % m))


def tag(m):
    return "%02x_%s" % (m, VER) if VER else "%02x" % m


def versions(m):
    """["X_Y_vN"] whose picture isn't the map's own dump's"""
    d, out = dump_of(m, True), []
    for p in sorted(glob.glob(os.path.join(ROOT, "local", "tiles", "ver_%02x_*.bin" % m))):
        v = os.path.basename(p)[7:-4]
        x, y = (int(k) for k in v.split("_")[:2])
        if Dump(p).screens[y * 4 + x][1:3] != d.screens[y * 4 + x][1:3]: out.append(v)
    return out


def screen_sig(s):
    """what tells a screen's versions apart (diorama_scene.c block_sig): 16 bits of an FNV-1a hash for each
    16 x 16 block (its four tiles, then their attributes), in hex"""
    out = ""
    for b in range(80):
        h = 0x811c9dc5
        for part in s[1:3]:
            for q in range(4): h = ((h ^ part[(b // 10 * 2 + q // 2) * TW + b % 10 * 2 + q % 2]) * 0x01000193) & 0xffffffff
        out += "%04x" % ((h >> 16 ^ h) & 0xffff)
    return out


def classify(m):
    """per tile: dict(key, pal, kind, role, what, params, why, obj); and the objects (stamp instances)"""
    d = dump_of(m)
    fam = load_catalogs().get(d.tileset)
    tw, th = d.w // 8, d.h // 8
    t = [[None] * tw for _ in range(th)]
    for tx, ty, key, k, mound in tiles.tiles_of(d):
        t[ty][tx] = {"key": key, "pal": d.at(tx, ty)[1] & 7, "kind": k, "role": None, "what": "", "params": {}, "why": "unlabelled", "obj": -1}
    objs = []
    if fam:
        for st in fam["stamps"]:
            for y in range(th - st["h"] + 1):
                for x in range(tw - st["w"] + 1):
                    ok = all(st["cells"][j][i] is None or (t[y + j][x + i] and t[y + j][x + i]["key"] == st["cells"][j][i]
                                                           and t[y + j][x + i]["obj"] < 0)
                             for j in range(st["h"]) for i in range(st["w"]))
                    if not ok: continue
                    oid = len(objs)
                    objs.append({"id": oid, "stamp": st["name"], "c": x, "r": y, "w": st["w"], "h": st["h"], "role": st["role"],
                                 "what": st["what"], "params": st["params"]})
                    for j in range(st["h"]):
                        for i in range(st["w"]):
                            c = t[y + j][x + i]
                            if c: c.update(role=st["role"], what=st["what"], params=st["params"], why=st["src"] + " stamp " + st["name"], obj=oid)
        for y in range(th):
            for x in range(tw):
                c = t[y][x]
                if not c or c["obj"] >= 0: continue
                hit = [l for l in fam["lines"] if c["key"] in l["keys"] and l["pal"] == c["pal"]] or \
                      [l for l in fam["lines"] if c["key"] in l["keys"] and l["pal"] is None]
                if hit: c.update(role=hit[0]["role"], what=hit[0]["what"], params=hit[0]["params"], why=hit[0]["src"])
    for f in load_fixes(m):
        for y in range(f["r"][0], f["r"][1] + 1):
            for x in range(f["c"][0], f["c"][1] + 1):
                if 0 <= y < th and 0 <= x < tw and t[y][x] and fix_holds(f, m, d, t[y][x], x, y, fam):
                    if f["role"] == "keep": continue   # (only its level=: what the tile is stays the catalog's)
                    t[y][x].update(role=f["role"], what=f["what"], params=f["params"], why=f["src"])
    return d, fam, t, objs


_first = {}


def fix_holds(f, m, d, c, x, y, fam):
    """a fix is written for the map's first picture: in another version it holds where the tile is the
    same, has no role of its own or one of the same kind (a warp's swirl on the floor). ver=X_Y_vN: that
    version only (12-23, round 23)"""
    if "ver" in f["params"]: return f["params"]["ver"] == VER
    if not VER: return True
    if m not in _first: _first[m] = dump_of(m, True)
    a, b = _first[m].at(x, y), d.at(x, y)
    if a == b: return True
    if not a or not c["role"]: return bool(a)
    key, pal = ((a[1] >> 3) & 1) << 8 | a[0], a[1] & 7
    was = [l["role"] for l in fam["lines"] if key in l["keys"] and l["pal"] in (pal, None)] if fam else []
    return bool(was) and was[0] == c["role"]


def host(c):
    """the role a tile's structure is solved as: a decal as its host"""
    if not c or not c["role"]: return None
    if c["role"] == "decal": return c["params"].get("on", "face")
    if c["role"] in ("edge", "object"): return "face"
    if c["role"] in ("stairs", "bush", "box", "slope"): return "ground"
    return c["role"]


def build(m, quiet=False):
    """the map's levels file: its first picture, then the grids of each other version's screen"""
    global VER
    keep, VER = VER, None
    first = build_one(m, quiet)
    letters = dict(first["levels"])       # (a version's own heights get letters after the map's)
    parts, out = [], first
    d0 = dump_of(m)
    for v in versions(m) if first["family"] else []:
        VER = v
        s = build_one(m, quiet)
        for h in s["levels"].values():
            if h not in letters.values(): letters[chr(65 + len(letters))] = h
        to = {k: next(q for q in letters if letters[q] == h) for k, h in s["levels"].items()}
        s["grid"] = ["".join(to.get(c, c) for c in row) for row in s["grid"]]
        s["levels"] = letters
        json.dump(s, open(os.path.join(OUT, tag(m) + ".json"), "w"))
        x, y = (int(k) for k in v.split("_")[:2])
        cut = lambda rows: [r[x * TW:x * TW + TW] for r in rows[y * TH:y * TH + TH]]
        parts.append((v, x, y, screen_sig(dump_of(m).screens[y * 4 + x]), cut(s["grid"]), cut(s["roles"])))
        other = sorted({(c // TW, r // TH) for r in range(s["h"]) for c in range(s["w"]) if (c // TW, r // TH) != (x, y)
                        and (s["grid"][r][c], s["roles"][r][c]) != (first["grid"][r][c], first["roles"][r][c])})
        if other and not quiet: print("  %s would change screens %s too: they keep the first version's grids" % (v, other))
        if v == keep: out = s
    VER = None
    write_levels(m, first, letters, d0, parts)
    VER = keep
    return out


def write_levels(m, s, letters, d, parts):
    fam = load_catalogs().get(d.tileset)
    os.makedirs(tiles.LEVELS, exist_ok=True)
    with open(os.path.join(tiles.LEVELS, "%02x.txt" % m), "w") as f:
        f.write("# map %02x, tileset %s: written by tools/tiles/scene.py build from tools/tiles/catalog/%s.txt and\n"
                "# tools/tiles/scenes/%02x.txt. Don't edit: fix the catalog or the scene file and build again.\n" % (
                    m, d.tileset, fam["name"] if fam else "?", m))
        f.write("map %02x\n" % m)
        if fam and fam["view"] != "room": f.write("view %s\n" % fam["view"])
        for k in letters: f.write("level %s %d\n" % (k, letters[k]))
        f.write("grid\n" + "".join(r + "\n" for r in s["grid"]))
        f.write("roles\n" + "".join(r + "\n" for r in s["roles"]))
        # what tells the screens apart, and a role a tile number for a screen that is none of them: never
        # open sky where the catalog has another reading
        for i, scr in enumerate(d.screens):
            if scr: f.write("screen %d_%d %s\n" % (i % 4, i // 4, screen_sig(scr)))
        keys = ["?"] * 512
        for l in (fam["lines"] if fam else []):
            ch = "l" if l["what"].startswith("ladder") else "h" if l["params"].get("on") == "ground" else "d" if l["role"] == "decal" else \
                 "k" if l["params"].get("rim") else "m" if l["what"] == "mist" else ROLE_CHARS.get(l["role"], "?")
            for k in l["keys"]:
                if keys[k] in "?v": keys[k] = ch
        for st in (fam["stamps"] if fam else []):
            for k in (k for row in st["cells"] for k in row if k is not None):
                if keys[k] == "?": keys[k] = "h" if st["params"].get("on") == "ground" else "d"
        for i in range(0, 512, 64): f.write("keys %s\n" % "".join(keys[i:i + 64]))
        for v, x, y, h, grid, roles in parts:
            f.write("version %s %s\ngrid\n" % (v, h) + "".join(r + "\n" for r in grid) + "roles\n" + "".join(r + "\n" for r in roles))


def build_one(m, quiet=False):
    d, fam, t, objs = classify(m)
    th, tw = len(t), len(t[0])
    H = lambda x, y: host(t[y][x]) if 0 <= x < tw and 0 <= y < th else None
    # platforms: ground tiles side by side (whatever the collision says)
    comp = [[-1] * tw for _ in range(th)]
    n = 0
    for y in range(th):
        for x in range(tw):
            if comp[y][x] >= 0 or H(x, y) not in ("ground", "liquid"): continue
            stack = [(x, y)]
            comp[y][x] = n
            while stack:
                a, b = stack.pop()
                for c, e in ((a - 1, b), (a + 1, b), (a, b - 1), (a, b + 1)):
                    if 0 <= c < tw and 0 <= e < th and comp[e][c] < 0 and H(c, e) in ("ground", "liquid"):
                        comp[e][c] = n
                        stack.append((c, e))
            n += 1
    # drops: in each column, a platform, then only faces (decals on faces count as their face), then
    # the next platform below: that many rows x 8. A ladder's column says it outright (weighted).
    votes = collections.defaultdict(collections.Counter)
    for x in range(tw):
        y = 0
        while y < th:
            if comp[y][x] < 0: y += 1; continue
            top = comp[y][x]
            while y < th and comp[y][x] == top: y += 1
            y0 = y
            ladder = False
            while y < th and H(x, y) == "face":
                ladder |= t[y][x]["what"].startswith("ladder")
                y += 1
            if y < th and y > y0 and comp[y][x] >= 0 and comp[y][x] != top:
                votes[(top, comp[y][x])][(y - y0) * 8] += 100 if ladder else 1
    drop = {pair: c.most_common(1)[0][0] for pair, c in votes.items()}
    conflicts = {"%d>%d" % pair: dict(c) for pair, c in votes.items() if len(c) > 1}
    adj = collections.defaultdict(list)
    for (a, b), dh in drop.items():
        adj[a].append((b, -dh))
        adj[b].append((a, dh))
    height, cycles = {}, []
    if VER and drop:
        # another version of one screen (12-23, round 23): the platforms the first picture has keep their
        # heights; a new one hangs from the nearest of them (a ladder's word first, then the least drop:
        # 01's landing took the 96 px of trunk over its far end for its height, not the 32 under the deck)
        was, wd = json.load(open(os.path.join(OUT, "%02x.json" % m))), dump_of(m, True)
        pin = collections.defaultdict(collections.Counter)
        for y in range(th):
            for x in range(tw):
                if comp[y][x] >= 0 and was["comp"][y][x] >= 0 and wd.at(x, y) == d.at(x, y): pin[comp[y][x]][was["levels"][was["grid"][y][x]]] += 1
        for c, k in pin.items(): height[c] = k.most_common(1)[0][0]
        while True:
            near = [(max(votes[p].values()) < 100, dh, p) for p, dh in drop.items() if (p[0] in height) != (p[1] in height)]
            if not near: break
            _, dh, (a, b) = min(near)
            if a in height: height[b] = height[a] - dh
            else: height[a] = height[b] + dh
    for start in range(n):
        if start in height or start not in adj: continue
        group, q = {start: 0}, [start]
        while q:
            c = q.pop()
            for o, dh in adj[c]:
                if o not in group: group[o] = group[c] + dh; q.append(o)
                elif group[o] != group[c] + dh: cycles.append((c, o, group[c] + dh - group[o]))
        low = min(group.values())
        for c, h in group.items(): height[c] = h - low
    if not drop: height = {c: 0 for c in range(n)}   # nothing over anything: one level (02's island)
    levels = sorted(set(height.values()), reverse=True)
    # a fix may place something at a height no platform has (level=-400: the far treetops): a level of its own
    for f in load_fixes(m):
        lv = f["params"].get("level", "")
        if lv.lstrip("-").isdigit() and int(lv) not in levels: levels.append(int(lv))
    levels.sort(reverse=True)
    letter = {h: chr(65 + i) for i, h in enumerate(levels)}
    grid = [["?"] * tw for _ in range(th)]
    def ground(x, y):
        c = comp[y][x]
        return letter[height[c]] if c >= 0 and c in height else None
    for y in range(th):
        for x in range(tw):
            if ground(x, y): grid[y][x] = ground(x, y)
            elif H(x, y) == "void": grid[y][x] = "."
    # faces, canopy, tops: bark between two things in a column is one wall, so each run of them takes
    # one level: the platform right under it (a cliff rises from its back), else the one right over it
    # (it hangs from its front), else (a column of bark with no platform: the trunk's edge) the level
    # most of its rows have beside it
    # a deck's front lip (a rim: catalog param rim) is the deck's own: the level of the ground over it
    for x in range(tw):
        for y in range(1, th):
            c = t[y][x]
            if grid[y][x] == "?" and c and c["role"] == "face" and c["params"].get("rim") and grid[y - 1][x] not in "?.":
                grid[y][x] = grid[y - 1][x]
    runs = []
    for x in range(tw):
        y = 0
        while y < th:
            if grid[y][x] != "?" or H(x, y) in (None, "void"): y += 1; continue
            y0 = y
            while y < th and grid[y][x] == "?" and H(x, y) not in (None, "void"): y += 1
            below = ground(x, y) if y < th else None
            above = ground(x, y0 - 1) if y0 > 0 else None
            ch = below or above
            cut = y0
            if below:
                # a cliff rising from its platform's back (picture row y * 8 at its height) stops at
                # the next level up (96 over the top level: the trunk over the top door): rows above
                # that are the terraces' beside them
                lv = {v: k for k, v in letter.items()}[below]
                up = [h for h in levels if h > lv]
                top = min(up) if up else lv + 96
                plane = y * 8 + lv
                cut = max(y0, min(y, -(-(plane - top) // 8)))
            if ch:
                for b in range(cut, y): grid[b][x] = ch
            if not ch or cut > y0: runs.append((x, y0, cut if ch else y))
    # what is left (bark with no platform under or over it: the trunk's edges) is the trunk itself,
    # the wall at the back: the highest level beside any of its rows, one level for the whole run, so
    # it goes straight down behind the terraces with no bark shelf at each of their heights
    pillar = {(x, y) for x, y0, y1 in runs for y in range(y0, y1)}
    for x, y0, y1 in runs:
        seen = []
        for y in range(y0, y1):
            for dd in range(1, tw):
                hit = [grid[y][c] for c in (x - dd, x + dd) if 0 <= c < tw and grid[y][c] not in "?."]
                if hit: seen += hit; break
        if seen:
            for y in range(y0, y1): grid[y][x] = min(seen)
    # one object, one level: every tile of a stamp takes its bottom-left tile's
    for o in objs:
        ch = grid[o["r"] + o["h"] - 1][o["c"]]
        for j in range(o["h"]):
            for i in range(o["w"]): grid[o["r"] + j][o["c"] + i] = ch
    for f in load_fixes(m):
        if "level" in f["params"]:
            for y in range(f["r"][0], f["r"][1] + 1):
                lv = f["params"]["level"]
                for x in range(f["c"][0], f["c"][1] + 1):
                    if t[y][x] and t[y][x]["why"] == f["src"]: grid[y][x] = letter[int(lv)] if lv.lstrip("-").isdigit() else lv
    roles = [["?"] * tw for _ in range(th)]
    for y in range(th):
        for x in range(tw):
            c = t[y][x]
            if not c or not c["role"]: continue
            r = c["role"]
            if r == "decal":
                if c["what"].startswith("ladder"): ch = "l"
                elif c["params"].get("on", "face") == "ground": ch = "h"
                else: ch = "d"
            elif r == "face" and c["what"] == "mist": ch = "m"
            elif r == "face" and c["params"].get("rim"): ch = "k"   # a platform's own front edge
            elif r in ("ground", "face") and c["params"].get("brink"): ch = {"ground": "j", "face": "i"}[r]
            else: ch = ROLE_CHARS.get(r, "?")
            # the trunk's edge (bark with no platform over or under it): one upright pillar (p, n mist)
            if fam and fam["view"] == "tree" and (x, y) in pillar: ch = {"f": "p", "m": "n"}.get(ch, ch)
            roles[y][x] = ch
    os.makedirs(OUT, exist_ok=True)
    scene = {"map": m, "tileset": d.tileset, "family": fam["name"] if fam else None, "w": tw, "h": th,
             "levels": {letter[h]: h for h in levels}, "grid": ["".join(r) for r in grid], "roles": ["".join(r) for r in roles],
             "regions": [{"id": c, "height": height.get(c), "tiles": sum(1 for y in range(th) for x in range(tw) if comp[y][x] == c)} for c in range(n)],
             "drops": {"%d>%d" % k: v for k, v in drop.items()}, "conflicts": conflicts, "cycles": cycles,
             "tiles": [[{k: c[k] for k in ("key", "pal", "kind", "role", "what", "why", "obj")} if c else None for c in row] for row in t],
             "comp": comp, "objects": objs}
    json.dump(scene, open(os.path.join(OUT, tag(m) + ".json"), "w"))
    if not quiet:
        unl = collections.Counter("%03x@%d" % (c["key"], c["pal"]) for row in t for c in row if c and not c["role"])
        print("map %s (%s, %s): %d platforms, levels %s, %d objects, %d unlabelled keys%s" % (
            tag(m), d.tileset, fam["name"] if fam else "no catalog", n, levels, len(objs), len(unl),
            (": " + " ".join(k for k, _ in unl.most_common(12))) if unl else ""))
        for k, v in conflicts.items(): print("  drop disagreement %s: %s (px: votes; ladders count 100)" % (k, v))
        for c in cycles: print("  cycle %d-%d off by %d px" % c)
        unreached = [c for c in range(n) if c not in height]
        if unreached: print("  %d platforms join nothing (%s tiles): their tiles take the row's nearest level" % (
            len(unreached), ", ".join(str(r["tiles"]) for r in scene["regions"] if r["id"] in unreached)))
    return scene


def load_scene(m):
    p = os.path.join(OUT, tag(m) + ".json")
    return json.load(open(p)) if os.path.exists(p) else build(m, quiet=True)


def at(m, c, r):
    s = load_scene(m)
    t = s["tiles"][r][c]
    if not t: print("no tile"); return
    print("map %02x c%d r%d: key %03x palette %d, collision %s" % (m, c, r, t["key"], t["pal"], "walkable" if t["kind"] in WALK else "solid"))
    print("  role %s %s  <- %s" % (t["role"], t["what"], t["why"]))
    if t["obj"] >= 0:
        o = s["objects"][t["obj"]]
        print("  part of %s #%d (c%d r%d %dx%d)" % (o["stamp"], o["id"], o["c"], o["r"], o["w"], o["h"]))
    ch = s["grid"][r][c]
    print("  level %s (%s px), port role '%s'" % (ch, s["levels"].get(ch, "-"), s["roles"][r][c]))
    if s["comp"][r][c] >= 0: print("  platform %d" % s["comp"][r][c])


def map_picture(d, S):
    from PIL import Image
    im = Image.new("RGB", (d.w * S, d.h * S))
    px = im.load()
    for tx, ty, key, k, mound in tiles.tiles_of(d):
        pal = d.pal_of(tx, ty)
        p = d.tile_pixels(key & 255, key >> 8)
        for i in range(64):
            c = rgb(pal[p[i]])
            for yy in range(S):
                for xx in range(S): px[(tx * 8 + i % 8) * S + xx, (ty * 8 + i // 8) * S + yy] = c
    return im


COLOURS = [(255, 80, 80), (255, 170, 40), (240, 240, 60), (80, 220, 80), (60, 200, 255), (110, 110, 255),
           (220, 90, 255), (255, 120, 190), (160, 255, 200), (200, 160, 100)]


def overlay(m, S=3, fails=()):
    from PIL import Image, ImageDraw
    s = load_scene(m)
    d = dump_of(m)
    im = map_picture(d, S)
    px = im.load()
    tw, th = s["w"], s["h"]
    for ty in range(th):
        for tx in range(tw):
            ch, role = s["grid"][ty][tx], s["roles"][ty][tx]
            tint = (90, 140, 255) if ch == "." else (128, 128, 128) if ch == "?" else COLOURS[(ord(ch) - 65) % len(COLOURS)]
            a = 0.55 if role in "gh" else 0.25
            for yy in range(8 * S):
                for xx in range(8 * S):
                    X, Y = tx * 8 * S + xx, ty * 8 * S + yy
                    c = px[X, Y]
                    px[X, Y] = tuple(int(c[j] * (1 - a) + tint[j] * a) for j in range(3))
    dr = ImageDraw.Draw(im)
    for ty in range(th):
        for tx in range(tw):
            ch, role = s["grid"][ty][tx], s["roles"][ty][tx]
            X, Y = tx * 8 * S, ty * 8 * S
            if role == "?":
                dr.rectangle([X + 1, Y + 1, X + 8 * S - 2, Y + 8 * S - 2], outline=(255, 0, 255), width=2)
            if ch in "?." : continue
            if role in "gh" or (tx % 2 == 0 and ty % 2 == 0):
                dr.rectangle([X + 1, Y + 1, X + 10, Y + 11], fill=(0, 0, 0) if role in "gh" else (60, 60, 60))
                dr.text((X + 3, Y + 1), ch, fill=(255, 255, 255))
    for o in s["objects"]:
        X, Y = o["c"] * 8 * S, o["r"] * 8 * S
        dr.rectangle([X, Y, X + o["w"] * 8 * S - 1, Y + o["h"] * 8 * S - 1], outline=(0, 255, 255), width=2)
        dr.text((X + 2, Y + o["h"] * 8 * S - 11), o["stamp"], fill=(0, 255, 255))
    for code, c, r, msg in fails:
        X, Y = c * 8 * S, r * 8 * S
        dr.rectangle([X, Y, X + 8 * S - 1, Y + 8 * S - 1], outline=(255, 0, 0), width=3)
        dr.text((X + 2, Y + 12), code, fill=(255, 0, 0))
    y = 4
    for k in sorted(s["levels"]):
        dr.rectangle([4, y, 120, y + 14], fill=(0, 0, 0))
        dr.rectangle([6, y + 2, 16, y + 12], fill=COLOURS[(ord(k) - 65) % len(COLOURS)])
        dr.text((22, y + 2), "%s  %d px" % (k, s["levels"][k]), fill=(255, 255, 255))
        y += 16
    return im


def states(m):
    if VER:
        name = "%02x_%s.state" % (m, VER)
        return [p for p in (os.path.join(ROOT, "local", "cov", name), os.path.join(OUT, "states", "map_" + name)) if os.path.exists(p)][:1]
    return sorted(p for p in glob.glob(os.path.join(OUT, "states", "map_%02x_*.state" % m)) if not p.endswith("_w.state"))


def make_states(m, base=os.path.join(ROOT, "local", "diorama", "throne.state")):
    """a state per screen with the party warped onto the walkable block nearest the screen's middle
    (the game's 16 x 16 blocks: all four tiles walkable ground), 300 frames on"""
    s = load_scene(m)
    tw, th = s["w"], s["h"]
    os.makedirs(os.path.join(OUT, "states"), exist_ok=True)
    def ok(bx, by):
        cells = [(bx * 2 + i, by * 2 + j) for i in (0, 1) for j in (0, 1)]
        return all(c < tw and r < th and s["tiles"][r][c] and s["tiles"][r][c]["kind"] in WALK and s["roles"][r][c] in "gh?"
                   for c, r in cells)
    jobs = []
    for sy in range(th // TH):
        for sx in range(tw // TW):
            cx, cy = sx * TW // 2 + 5, sy * TH // 2 + 4      # the middle block of the screen
            if not any(s["tiles"][sy * TH + j][sx * TW + i] for j in range(TH) for i in range(TW)): continue   # no screen there
            # plain ground: tiles whose key is among the screen's commonest walkable ones (a conveyor's
            # arrows, a warp, a marking are walkable too, but would carry the party off or start a warp)
            from collections import Counter
            n = Counter(s["tiles"][r][c]["key"] for r in range(sy * TH, (sy + 1) * TH) for c in range(sx * TW, (sx + 1) * TW)
                        if r < th and c < tw and s["tiles"][r][c] and s["tiles"][r][c]["kind"] in WALK)
            common, got = set(), 0
            for k, c in n.most_common():
                if got >= sum(n.values()) * 0.6: break
                common.add(k); got += c
            def plain(bx, by):
                return all(s["tiles"][by * 2 + j][bx * 2 + i]["key"] in common for i in (0, 1) for j in (0, 1))
            cand = [((bx - cx) ** 2 + (by - cy) ** 2 * 2, bx, by) for by in range(sy * TH // 2, (sy + 1) * TH // 2)
                    for bx in range(sx * TW // 2, (sx + 1) * TW // 2) if ok(bx, by)]
            cand = [c for c in cand if plain(c[1], c[2])] or cand
            if not cand: print("screen %d,%d: no walkable block" % (sx, sy)); continue
            _, bx, by = min(cand)
            w = os.path.join(OUT, "states", "map_%02x_%d_%d_w.state" % (m, sx, sy))
            st = os.path.join(OUT, "states", "map_%02x_%d_%d.state" % (m, sx, sy))
            subprocess.run([sys.executable, os.path.join(ROOT, "local", "diorama", "warp.py"), base, w, str(m), "0", str(bx * 16 + 8), str(by * 16 + 8)], check=True)
            jobs.append(subprocess.Popen([os.path.join(ROOT, "build-win", "dwm-headless.exe"), ROM, "--state-in", w, "--frames", "300", "--state-out", st],
                                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            print("screen %d,%d: party at block %d,%d (tiles c%d r%d)" % (sx, sy, bx, by, bx * 2, by * 2))
    for j in jobs: j.wait(timeout=180)
    for p in glob.glob(os.path.join(OUT, "states", "map_%02x_*_w.state" % m)): os.remove(p)


def render(state, out, view=None, data=None, size="1280x720", env_extra=None, frame=60):
    env = dict(os.environ)
    env.pop("DWM_DIORAMA_VIEW", None)
    if view: env["DWM_DIORAMA_VIEW"] = view
    if env_extra: env.update(env_extra)
    data = data or os.path.join(OUT, "data", os.path.basename(out).replace(".png", ""))
    os.makedirs(data, exist_ok=True)
    return subprocess.Popen([EXE, ROM, "--no-resume", "--data", data, "--state", state, "--diorama", "--size", size,
                             "--shot", "%d:%s" % (frame, out)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def scene_dump(m):
    st = states(m)
    if not st: sys.exit("no states in local/scenes/states for map %02x" % m)
    path = os.path.join(OUT, tag(m) + ".scn")
    if os.path.exists(path): os.remove(path)
    p = render(st[0], os.path.join(OUT, "dump_%s.png" % tag(m)), size="320x180", env_extra={"DWM_DIORAMA_SCENE_DUMP": path}, frame=3)
    p.wait(timeout=180)
    b = open(path, "rb").read()
    assert b[:7] == b"DWMSCN1"
    mm, W, H = struct.unpack("<3H", b[7:13])
    o = 13
    cls = b[o:o + W * H]; o += W * H
    lift = struct.unpack("<%dh" % (W * H), b[o:o + 2 * W * H]); o += 2 * W * H
    plane = struct.unpack("<%dh" % (W * H), b[o:o + 2 * W * H]); o += 2 * W * H
    height = struct.unpack("<%dh" % (W * H), b[o:o + 2 * W * H])
    return W, H, cls, lift, plane, height


def dump_file(m, env, ext):
    st = states(m)
    if not st: sys.exit("no states in local/scenes/states for map %02x" % m)
    path = os.path.join(OUT, "%s.%s" % (tag(m), ext))
    if os.path.exists(path): os.remove(path)
    render(st[0], os.path.join(OUT, "dump_%s.png" % tag(m)), size="320x180", env_extra={env: path}, frame=3).wait(timeout=180)
    return open(path, "rb").read()


def sky_fails(m):
    """W3 (the user, 12-22: 04's blue was a gap in the leaves, "thats not a pond"): in a place in the air
    (materials.txt place=sky) nothing is water, and what the game draws as open sky is open: its sky
    tiles, and in the leaves round an island (role fringe) the pixels joined to them by their colour
    number. None where the map's tileset is no such place."""
    d = dump_of(m)
    mats = tiles.load_table().get(d.tileset, {})
    if mats.get(-5) != "sky": return None
    fails, tw, th = [], d.w // 8, d.h // 8
    for k in sorted(k for k, v in mats.items() if k >= 0 and v == "water"): fails.append(("W3", 0, 0, "tile %03x is labelled water in a place in the sky" % k))
    b = dump_file(m, "DWM_DIORAMA_HEIGHT_DUMP", "hgt")
    W, H = struct.unpack("<2H", b[:4])
    kinds = b[4 + 3 * W * H:4 + 3 * W * H + tw * th]
    for i, k in enumerate(kinds):
        if k == K_WATER: fails.append(("W3", i % tw, i // tw, "built as water"))

    def label(c, r):
        a = d.at(c, r)
        return mats.get(((a[1] >> 3) & 1) << 8 | a[0]) if a else None
    if d.tileset not in load_catalogs():
        for i, k in enumerate(kinds):
            if label(i % tw, i // tw) == "sky" and k != K_SKY: fails.append(("W3", i % tw, i // tw, "sky tile built solid (kind %d)" % k))
        return fails
    s = build_one(m, quiet=True) if not VER else build(m, quiet=True)
    cls = scene_dump(m)[2]
    mat = open(os.path.join(OUT, tag(m) + ".scn"), "rb").read()[-W * H:]   # (the dump's last part: each pixel's material)
    wet = collections.Counter((i % W // 8, i // W // 8) for i in range(W * H) if mat[i] == 128)
    fails += [("W3", c, r, "%d pixels of water" % n) for (c, r), n in sorted(wet.items())]
    num, air, st = bytearray(W * H), bytearray(W * H), []
    for r in range(th):
        for c in range(tw):
            a = d.at(c, r)
            if not a: continue
            p = d.tile_pixels(a[0], (a[1] >> 3) & 1)
            sky = label(c, r) == "sky"
            for q in range(64):
                i = (r * 8 + q // 8) * W + c * 8 + q % 8
                num[i] = p[q]
                if sky: air[i] = 1; st.append(i)
    while st:
        i = st.pop(); x = i % W
        for n in ([i - 1] if x else []) + ([i + 1] if x < W - 1 else []) + ([i - W] if i >= W else []) + ([i + W] if i < W * (H - 1) else []):
            if not air[n] and num[n] == num[i] and s["roles"][n // W // 8][n % W // 8] == "r": air[n] = 1; st.append(n)
    bad = collections.Counter((i % W // 8, i // W // 8) for i in range(W * H) if air[i] and cls[i] != 3)
    return fails + [("W3", c, r, "%d of its open sky pixels are solid" % n) for (c, r), n in sorted(bad.items(), key=lambda q: (q[0][1], q[0][0]))]


def check(m, quiet=False):
    w3 = sky_fails(m)
    if w3 is not None and dump_of(m).tileset not in load_catalogs():   # (not built from roles: W3 is all there is to check)
        if not quiet:
            print("map %02x: W3 %s (not built from roles: no other check)" % (m, "%d FAIL" % len(w3) if w3 else "ok"))
            for f in w3[:40]: print("  %s c%d r%d: %s" % f)
        return w3, {"W3": len(w3)}, {}
    if dump_of(m).tileset not in load_catalogs():   # (nor any label a check reads: 5e, all white; round 23)
        if not quiet: print("map %02x: nothing to check (not built from roles, no open sky)" % m)
        return [], {}, {}
    s = build_one(m, quiet=True) if not VER else build(m, quiet=True)
    W, H, cls, lift, plane, height = scene_dump(m)
    tw, th = s["w"], s["h"]
    assert W == tw * 8 and H == th * 8, "the dump and the scene differ in size"
    fails = list(w3 or [])   # (code, c, r, message)
    G, FACE, TOP, VOID, LIQ = 0, 1, 2, 3, 4
    # S9 every tile labelled
    for r in range(th):
        for c in range(tw):
            t = s["tiles"][r][c]
            if t and not t["role"]: fails.append(("S9", c, r, "key %03x@%d has no role" % (t["key"], t["pal"])))
    # S1 walkable is flat at its platform's height; S2 a ground tile is never a face
    lv = s["levels"]
    area = collections.Counter(); kept = collections.Counter()
    for r in range(th):
        for c in range(tw):
            role, ch = s["roles"][r][c], s["grid"][r][c]
            if role not in "gh": continue
            want = lv.get(ch)
            bad = 0
            for y in range(r * 8, r * 8 + 8):
                for x in range(c * 8, c * 8 + 8):
                    i = y * W + x
                    area[ch] += 1
                    if cls[i] in (G, LIQ) and (want is None or lift[i] == want): kept[ch] += 1
                    else: bad += 1
            if bad: fails.append(("S1" if s["tiles"][r][c]["kind"] in WALK else "S2", c, r, "%d of 64 ground pixels not flat at %s" % (bad, want)))
    # S5 / R3 one object, one piece: neighbouring pixels of a stamp, or of a ladder run, within 2.5 px in 3D
    def pt(i):
        return (i % W, lift[i], i // W + lift[i])
    groups = [[(o["c"] + a, o["r"] + b) for a in range(o["w"]) for b in range(o["h"])] for o in s["objects"]]
    seen = set()
    for r in range(th):
        for c in range(tw):
            if s["roles"][r][c] != "l" or (c, r) in seen: continue
            run, y = [], r
            while y < th and s["roles"][y][c] == "l": run.append((c, y)); seen.add((c, y)); y += 1
            groups.append(run)
    for g in groups:
        cells = set(g)
        worst, where = 0, None
        for (c, r) in g:
            for y in range(r * 8, r * 8 + 8):
                for x in range(c * 8, c * 8 + 8):
                    i = y * W + x
                    if cls[i] == VOID: continue
                    for j, (nx, ny) in ((i + 1, (x + 1, y)), (i + W, (x, y + 1))):
                        if nx >= W or ny >= H or (nx // 8, ny // 8) not in cells or cls[j] == VOID: continue
                        a, b = pt(i), pt(j)
                        dd = max(abs(a[k] - b[k]) for k in range(3))
                        if dd > worst: worst, where = dd, (x // 8, y // 8)
        if worst > 3: fails.append(("R3", where[0], where[1], "one object torn %d px apart" % worst))
    # R2 nothing far above the map's top level (a tower from an edge)
    top = max(lv.values()) if lv else 0
    for r in range(th):
        for c in range(tw):
            m_ = max((lift[y * W + x] for y in range(r * 8, r * 8 + 8) for x in range(c * 8, c * 8 + 8) if cls[y * W + x] != VOID), default=0)
            # the trunk's edge pillar (and the leaves on its top): tall on purpose (user 12-18)
            rr = r
            while rr < th and s["roles"][rr][c] in "ct": rr += 1
            if rr < th and s["roles"][rr][c] in "pn": continue
            if m_ > top + 160: fails.append(("R2", c, r, "%d px, %d above the top level" % (m_, m_ - top)))
    summary = {code: sum(1 for f in fails if f[0] == code) for code in ("S1", "S2", "S9", "R2", "R3") + (("W3",) if w3 is not None else ())}
    walk = {k: "%d%%" % (100 * kept[k] // area[k]) for k in sorted(area)}
    if not quiet:
        print("map %02x: %s; walkable kept flat per level: %s" % (m, ", ".join("%s %s" % (k, "ok" if v == 0 else "%d FAIL" % v) for k, v in summary.items()), walk))
        for f in fails[:40]: print("  %s c%d r%d: %s" % f)
        if len(fails) > 40: print("  ... %d more" % (len(fails) - 40))
    return fails, summary, walk


def proof(m, user=False, notes=()):
    from PIL import Image, ImageDraw
    try: fails, summary, walk = check(m, quiet=True)
    except (FileNotFoundError, AssertionError):   # a map the port doesn't build from roles yet: no dump
        fails, summary, walk = [], {"checks": "not run (no roles scene yet)"}, {}
    s = load_scene(m)
    d = dump_of(m)
    S = 4
    pic = map_picture(d, S)
    ov = overlay(m, S, fails)
    os.makedirs(PROOFS, exist_ok=True)
    made = []
    jobs = []
    for st in states(m):
        name = os.path.basename(st)[:-6]          # map_MM_X_Y
        if not name.startswith("map_"): name = "map_" + name
        sx, sy = (int(v) for v in name.split("_")[2:4])
        shots = {"game": None, "side": "15,70,2.2", "top": "89,0,1.4"}
        if user: shots = {"game": None, "side": "15,70,2.2"}
        outs = {}
        for k, view in shots.items():
            out = os.path.join(OUT, "shots", "%s_%s.png" % (name, k))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            outs[k] = out
            jobs.append(render(st, out, view=view, data=os.path.join(OUT, "data", "%s_%s" % (name, k))))
        made.append((name, sx, sy, outs))
        while len(jobs) >= int(os.environ.get("DWM_RENDER_JOBS", "6")): jobs.pop(0).wait(timeout=300)
    for j in jobs: j.wait(timeout=300)
    for name, sx, sy, outs in made:
        box = (sx * TW * 8 * S, sy * TH * 8 * S, (sx + 1) * TW * 8 * S, (sy + 1) * TH * 8 * S)
        orig = pic.crop(box)
        panels = [("Game Boy", orig)]
        if not user: panels.append(("scene: levels, roles, objects, failures", ov.crop(box)))
        panels.append(("Diorama", Image.open(outs["game"]).convert("RGB")))
        panels.append(("side view", Image.open(outs["side"]).convert("RGB")))
        if not user: panels.append(("from above", Image.open(outs["top"]).convert("RGB")))
        PW, PH = 640, 400
        cols = 3 if not user else 2
        rows = (len(panels) + cols - 1) // cols
        foot = 150
        sheet = Image.new("RGB", (cols * (PW + 8) + 8, rows * (PH + 30) + 8 + foot), (24, 24, 28))
        dr = ImageDraw.Draw(sheet)
        for k, (title, p) in enumerate(panels):
            X, Y = 8 + (k % cols) * (PW + 8), 8 + (k // cols) * (PH + 30)
            p = p.copy()
            p.thumbnail((PW, PH))
            sheet.paste(p, (X + (PW - p.size[0]) // 2, Y + 22))
            dr.text((X, Y + 4), title, fill=(230, 230, 230))
        y = rows * (PH + 30) + 12
        lines = ["map %s screen %d,%d" % (tag(m), sx, sy)]
        if not user:
            lines.append("checks: " + "  ".join("%s %s" % (k, "ok" if v == 0 else v if isinstance(v, str) else "%d FAIL" % v) for k, v in summary.items()) +
                         "   walkable kept flat: " + " ".join("%s %s" % kv for kv in walk.items()))
            here = [f for f in fails if sx * TW <= f[1] < (sx + 1) * TW and sy * TH <= f[2] < (sy + 1) * TH]
            for f in here[:5]: lines.append("  %s c%d r%d: %s" % f)
        lines += list(notes)
        for ln in lines:
            dr.text((10, y), ln, fill=(230, 230, 230))
            y += 16
        out = os.path.join(PROOFS, "%s%s.png" % (name, "_user" if user else ""))
        sheet.save(out)
        print(out)


# ---- every map: families, labelling sheets, status (M1, Fable's design 3) ----

def all_dumps():
    """{map: Dump} for every map dump (local/tiles/map_MM.bin)"""
    out = {}
    for f in sorted(glob.glob(os.path.join(ROOT, "local", "tiles", "map_*.bin"))):
        try: d = Dump(f)
        except Exception: continue
        out[d.map] = d
    return out


def families():
    """[(name, [tilesets], [maps])]: tilesets sharing 70% of their tile pictures (and 16 at least) are
    one family; a catalog's own family line wins for its tilesets."""
    import hashlib
    ds = all_dumps()
    pics, maps = collections.defaultdict(set), collections.defaultdict(list)
    for m, d in ds.items():
        maps[d.tileset].append(m)
        for tx, ty, key, k, mound in tiles.tiles_of(d):
            pics[d.tileset].add(hashlib.md5(d.tile_bytes(key & 255, key >> 8)).hexdigest())
    ts = sorted(pics)
    parent = {t: t for t in ts}
    def find(a):
        while parent[a] != a: a = parent[a]
        return a
    for i, a in enumerate(ts):
        for b in ts[i + 1:]:
            n = len(pics[a] & pics[b])
            if n >= 16 and n >= 0.7 * min(len(pics[a]), len(pics[b])): parent[find(a)] = find(b)
    groups = collections.defaultdict(list)
    for t in ts: groups[find(t)].append(t)
    cats = load_catalogs()
    out = []
    for g in groups.values():
        names = {cats[t]["name"] for t in g if t in cats}
        name = sorted(names)[0] if names else "ts-" + g[0].replace(":", "-")
        out.append((name, sorted(g), sorted(m for t in g for m in maps[t])))
    return sorted(out, key=lambda f: -len(f[2]))


def status():
    """per family: maps, keys used, keys labelled"""
    cats = load_catalogs()
    ds = all_dumps()
    print("%-22s %-28s %5s %6s %8s  maps" % ("family", "tilesets", "maps", "keys", "labelled"))
    tot = [0, 0]
    for name, tss, ms in families():
        keys, done = set(), set()
        for m in ms:
            t = classify(m)[2]
            for row in t:
                for c in row:
                    if not c: continue
                    keys.add((c["key"], c["pal"]))
                    if c["role"]: done.add((c["key"], c["pal"]))
        tot[0] += len(keys); tot[1] += len(done)
        print("%-22s %-28s %5d %6d %7d%%  %s" % (name, ",".join(tss)[:28], len(ms), len(keys), 100 * len(done) // max(1, len(keys)),
                                               " ".join("%02x" % m for m in ms)))
    print("all: %d keys, %d labelled" % tuple(tot))


def sheets(m, S=5):
    """local/scenes/sheets/MM_X_Y_map.png (the screen at S x, nothing on the art, rulers every 2 tiles
    and a line every 16 px) and MM_X_Y_keys.png (the art dimmed, each tile's key; red: palette > 0)"""
    from PIL import Image, ImageDraw
    d = dump_of(m)
    out = os.path.join(OUT, "sheets")
    os.makedirs(out, exist_ok=True)
    pic = map_picture(d, S)
    M = 28
    made = []
    for sy in range(d.h // 128):
        for sx in range(d.w // 160):
            if not d.screens[sy * 4 + sx]: continue
            x0, y0 = sx * 160 * S, sy * 128 * S
            art = pic.crop((x0, y0, x0 + 160 * S, y0 + 128 * S))
            for kind in ("map", "keys"):
                im = Image.new("RGB", (160 * S + M, 128 * S + M), (24, 24, 28))
                a = art if kind == "map" else Image.blend(art, Image.new("RGB", art.size, (0, 0, 0)), 0.75)
                im.paste(a, (M, M))
                dr = ImageDraw.Draw(im)
                for c in range(0, 20, 2):
                    dr.text((M + c * 8 * S + 2, 6), "c%d" % (sx * 20 + c), fill=(220, 220, 220))
                    dr.line((M + c * 8 * S, M, M + c * 8 * S, M + 128 * S), fill=(255, 255, 255) if kind == "keys" else (90, 90, 90), width=1)
                for r in range(0, 16, 2):
                    dr.text((2, M + r * 8 * S + 2), "r%d" % (sy * 16 + r), fill=(220, 220, 220))
                    dr.line((M, M + r * 8 * S, M + 160 * S, M + r * 8 * S), fill=(255, 255, 255) if kind == "keys" else (90, 90, 90), width=1)
                if kind == "keys":
                    for ty in range(16):
                        for tx in range(20):
                            a_ = d.at(sx * 20 + tx, sy * 16 + ty)
                            if not a_: continue
                            t, at_ = a_
                            key = ((at_ >> 3) & 1) << 8 | t
                            dr.text((M + tx * 8 * S + 4, M + ty * 8 * S + 4), "%03x" % key, fill=(255, 90, 90) if at_ & 7 else (230, 230, 230))
                            if at_ & 7: dr.text((M + tx * 8 * S + 4, M + ty * 8 * S + 18), "@%d" % (at_ & 7), fill=(255, 90, 90))
                p = os.path.join(out, "%02x_%d_%d_%s.png" % (m, sx, sy, kind))
                im.save(p)
                made.append(p)
    return made


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if len(sys.argv) > 2 and "_" in sys.argv[2]: sys.argv[2], VER = sys.argv[2].split("_", 1)   # a version: 02_2_0_v1
    if cmd == "build": build(int(sys.argv[2], 16))
    elif cmd == "at": at(int(sys.argv[2], 16), int(sys.argv[3]), int(sys.argv[4]))
    elif cmd == "overlay":
        m = int(sys.argv[2], 16)
        os.makedirs(OUT, exist_ok=True)
        p = os.path.join(OUT, tag(m) + "_overlay.png")
        overlay(m).save(p)
        print(p)
    elif cmd == "check": sys.exit(1 if check(int(sys.argv[2], 16))[0] else 0)
    elif cmd == "states": make_states(int(sys.argv[2], 16))
    elif cmd == "status": status()
    elif cmd == "families":
        for name, tss, ms in families(): print(name, ",".join(tss), " ".join("%02x" % m for m in ms))
    elif cmd == "sheets":
        for p in sheets(int(sys.argv[2], 16)): print(p)
    elif cmd == "proof":
        args = [a for a in sys.argv[2:] if not a.startswith("--")]
        notes = [a[len("--note="):] for a in sys.argv[2:] if a.startswith("--note=")]
        proof(int(args[0], 16), user="--user" in sys.argv, notes=notes)
    else: print(open(__file__).read().split("import ")[0])
