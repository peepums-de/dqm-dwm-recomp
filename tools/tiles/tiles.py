# The Diorama material table: which tiles of each tileset are water, tree leaves, a bush, a dirt
# mound, furniture that stands up (stand: a column of them is one picture, drawn upright on its
# front) or a low ledge (low: a solid block with one is a few pixels high, not a wall).
# low.counter: a counter a tile row high, its bottom tile row its front standing upright
# (diorama_scene.c raise_counters).
# dais.down: a stage's steps down to the floor in front of it. inset.glow: a lit sign, in its own colours.
# inset.seat: a throne's seat the game walks on, one upright picture with its wings (47, 4d; round 21, 12-22).
# flat.hole: a warp's hole by the front wall, which stays low there so all of it shows (50, 5a; round 21).
# sky.face: the outer face of a room's wall that hangs over the open sky, drawn below its top (47; round 23, 12-23).
# flat.sunk: the lowest ground, sunk 6 px below the terraces that rise out of it (4d; round 20, 12-22).
# flat.steps: a flight of steps drawn on the floor, stood up.
# dais: the stepped sides, front and stairs of a low platform (its top, between them, needs no label):
# raised with its top flat (diorama_scene.c raise_daises). A model line
# (model TILESET ANCHOR H,H,../H,H,..) shapes one piece of furniture in 3D wherever its top-left tile
# ANCHOR is: a height per tile, rows split by /; its picture lies over it, and the background round
# its top and sides is cut away to the floor (a throne: back, armrests, legs). The game
# itself only knows solid or walkable (a tile number below byte 6 of the map's record is solid);
# everything else here is read off the pictures and checked by eye.
#
#   python tools/tiles/tiles.py guess    first guess from the dumps (what the colour rules made of
#                                        each tile) -> tools/tiles/materials_guess.txt
#   python tools/tiles/tiles.py sheets   a picture per tileset with each tile outlined in its
#                                        material's colour -> local/tiles/sheet_BB_EE.png
#   python tools/tiles/tiles.py header   tools/tiles/materials.txt and models/*.dwm.json (props from
#                                        Big Baba Asset Studio) -> src/diorama/materials.h
#   python tools/tiles/tiles.py sheetdump  every map and every other asset (assets.py) as sheets, a
#                                        folder each -> tools/tiles/sheets/ (game graphics: ignored)
#   python tools/tiles/tiles.py art TS ANCHOR W H NAME
#                                        a piece of furniture's picture to model in the studio
#                                        -> local/models/NAME.png, NAME.json
#
# The dumps: local/tiles/map_XX.bin and floor_XX*.bin (tools/tiles/harvest.sh, harvest_floors.py;
# local only, they hold the game's graphics).
#
# (shaft=N on a tileset's line: a shaft goes up out of the room, what is drawn over tile row N is its
# wall, upright, and who climbs the rope there rises with it: 18's well.)
# (head=N: the field's camera looks N pixels further up the map, room for a figure taller than the wall behind it: 48.)
# (shade=none: rock faces and what stands behind keep the drawing's own colours, no shade on them: 4c's blue on black.)
# (haze=TILES: a glow far behind, drawn in dither, is one soft glow: the dome behind 4c's statue.)
# (side=leaves: the leaves down a ledge's right side lie along its edge, 02's; round 23, 12-23.)
# (shade=warm on a tileset's line: the shade on its ground is warm, not the sky's grey: 33's sand.)
# (front=N on a tileset's line: from tile row N on down its walls are low, 8 pixels: the walls between
# the player and the picture's bottom edge hid what lies right behind them, 33's skeleton; round 20)
# (flat.glow: a warp's swirl half in the shade of the wall behind it: its own colours all over, one
# line round it; 2d, 12-22, round 20)
# (wall=TILES on a tileset's line: card tiles drawn over a wall, whose foot is under them: 26's corner
# columns; diorama_scene.c wall_under, 12-22, round 20)
# (forward=N on a room's line: its inner walls stand only N rows further forward, not their height, 16: the
# floor's last tile row comes again there, and in 54 and 55 that was half a row of conveyors; round 20)
# (glowing on a room's line: the floor the game draws round its flames, lit by them, stays there: 48's yellow, 49's orange.)
# (gate=face, drum or peak on a gate floor's line: its walls are drawn in blocks whose tile numbers say which part
# each one is: the picture's upright front on a wall as high as it, a round column or two peaks a block;
# diorama_scene.c gate_walls, round 23)
# (climb on a room's line: a wall that comes out of the back wall's middle climbs to its top: 60's strip of
# grass; brick ones, 41's, keep their step; round 20)
# (place=sea: its water goes on all round the map, out to the edges of the view: 46, the user)
# (place=round: the lava or swamp round a platform goes on all round the map: 44, 4b; round 23, 12-23.)
# (air=L,R,TILES on a room's line, with place=sky: open sky between columns. L and R: the left and right half of a
# bare column's shaft; TILES: all the tiles that show it, with clouds or without. What lies past the shaft's edges in
# them is the air: its clouds are drawn behind the whole place, as an island's are, 45's palace; 12-23, round 23)
# (empty=N,.. on a tileset's line: screens of the map, 4 a row, that nobody comes to and the game fills with one
# picture: the dark outside is there. 2f's upper two were brick from edge to edge, and its back walls went on up them; 12-23, round 23)
# (short on a room's line: its back walls are only two tiles tall and stand upright all the same, 09's; 12-23, round 23)
# (place=sky on a tileset's line: a place in the open air, no water anywhere: scene.py check W3)
# materials.txt: one line per tileset (bank:entry of the compressed tiles the map's record names),
# then MATERIAL=TILES groups; a tile is BTT in hex, B the video memory bank, TT the tile number,
# and A-B is a range. A tileset listed with nothing after it has none of them (solid tiles are
# walls, walkable ones floor). Tilesets not listed fall back to the colour rules.
import collections, glob, json, os, sys
sys.path.insert(0, os.path.dirname(__file__))
from tiledump import Dump, rgb, TW, TH

K_VOID, K_FLOOR, K_WALL, K_WATER, K_LEAVES, K_BANK, K_BUSH = range(7)
MATERIALS = ["water", "leaves", "bush", "mound", "stand", "low", "inset", "flat", "sky", "post", "face", "ladder", "cloud", "card", "dais"]
# a card's cut, written card.WAY (bits 13-15 of the table's entry; none: the port's own choice):
# colour (the colours round it), pattern (the picture beside it), ref (the reference that fits its
# edge best), edge (its edge's own colours), whole (nothing cut: a thing that fills its tiles), under
# (each tile's own ground), outline (what the darkest colour's outline encloses)
CUTS = {"colour": 1, "pattern": 2, "ref": 3, "edge": 4, "whole": 5, "under": 6, "outline": 7}
CODE = {"water": 1, "leaves": 2, "bush": 3, "mound": 4, "stand": 5, "low": 6, "inset": 7, "flat": 8, "sky": 9, "post": 10, "face": 11, "ladder": 12, "cloud": 13, "card": 14, "dais": 15}
VARIANTS = {"low.counter": "low", "dais.down": "dais", "inset.glow": "inset", "flat.steps": "flat", "flat.sunk": "flat", "flat.glow": "flat", "flat.hole": "flat", "inset.seat": "inset", "sky.face": "sky"}   # (bits 13-15: 1, or as here)
VARIANT_NO = {"flat.sunk": 2, "flat.glow": 3, "flat.hole": 4, "inset.seat": 2}
GATE = {"face": 1, "drum": 2, "peak": 3}
OUTLINE = {"water": (0, 255, 255), "leaves": (255, 255, 0), "bush": (120, 255, 0), "mound": (255, 0, 255), "stand": (255, 128, 0), "low": (0, 128, 255), "inset": (255, 0, 96), "flat": (160, 96, 255), "sky": (120, 180, 255), "post": (255, 160, 64), "face": (200, 120, 60), "ladder": (230, 200, 80), "cloud": (255, 255, 255), "card": (0, 255, 128), "dais": (255, 200, 0)}
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def dumps():
    out = collections.defaultdict(list)
    for p in sorted(glob.glob(os.path.join(ROOT, "local/tiles/map_*.bin")) + glob.glob(os.path.join(ROOT, "local/tiles/floor_*.bin"))):
        d = Dump(p)
        d.path = p
        out[d.tileset].append(d)
    return out


def tiles_of(d):
    """(tx, ty, key, kind, in_mound) for every map tile with a screen; key = bank << 8 | tile."""
    for ty in range(d.h // 8):
        for tx in range(d.w // 8):
            a = d.at(tx, ty)
            if not a: continue
            t, at = a
            yield tx, ty, ((at >> 3) & 1) << 8 | t, d.kind[ty][tx], ((tx // 2) * 16, (ty // 2) * 16) in d.mounds


def guess():
    lines = []
    for ts, ds in sorted(dumps().items()):
        votes = collections.defaultdict(collections.Counter)
        for d in ds:
            for tx, ty, key, k, mound in tiles_of(d):
                m = "mound" if mound else {K_WATER: "water", K_LEAVES: "leaves", K_BUSH: "bush"}.get(k, "-")
                votes[key][m] += 1
        groups = collections.defaultdict(list)
        for key, c in votes.items():
            m, n = c.most_common(1)[0]
            if m != "-" and n * 2 > sum(c.values()): groups[m].append(key)
        lines.append(fmt_line(ts, groups, sorted({"%02x%s" % (d.map, "f" if d.floor else "") for d in ds})))
    open(os.path.join(HERE, "materials_guess.txt"), "w").write("\n".join(lines) + "\n")
    print("%d tilesets" % len(lines))


def fmt_line(ts, groups, maps=None):
    parts = [ts]
    for m in MATERIALS:
        keys = sorted(groups.get(m, []))
        if not keys: continue
        runs, i = [], 0
        while i < len(keys):
            j = i
            while j + 1 < len(keys) and keys[j + 1] == keys[j] + 1: j += 1
            runs.append("%03x" % keys[i] if i == j else "%03x-%03x" % (keys[i], keys[j]))
            i = j + 1
        parts.append("%s=%s" % (m, ",".join(runs)))
    line = " ".join(parts)
    if maps: line += "    # maps " + " ".join(maps)
    return line


LEVELS = os.path.join(HERE, "levels")


LEVEL_VERSIONS = {}   # map: {'keys': role by tile number, 'screens': {(x, y): sig}, 'versions': [(name, x, y, sig, grid, roles)]}
LEVEL_VIEWS = {}   # map: its levels file's view (tree: one trunk with platforms on it), set by load_levels


def load_levels():
    """[(map, {letter: height}, [grid rows], [roles rows] or None)] from tools/tiles/levels/*.txt;
    each map's view in LEVEL_VIEWS."""
    out = []
    for path in sorted(glob.glob(os.path.join(LEVELS, "*.txt"))):
        m, heights, grid, roles, part = None, {}, [], [], None
        more = {"keys": "", "screens": {}, "versions": []}
        for line in open(path):
            line = line.rstrip("\n")
            if part is not None and line.strip() and not line.startswith(("grid", "roles", "version ", "screen ", "keys ")):
                part.append(line.strip())
                continue
            # (the other versions of its screens, after the map's own grids: scene.py write_levels)
            if line.startswith("version "):
                _, name, h = line.split()
                more["versions"].append((name, *(int(k) for k in name.split("_")[:2]), h, [], []))
                continue
            if line.startswith("screen "):
                _, name, h = line.split()
                more["screens"][tuple(int(k) for k in name.split("_"))] = h
                part = None
                continue
            if line.startswith("keys "): more["keys"] += line.split()[1]; part = None; continue
            if line.startswith("grid"): part = more["versions"][-1][4] if more["versions"] else grid; continue
            if line.startswith("roles"): part = more["versions"][-1][5] if more["versions"] else roles; continue
            line = line.split("#")[0].split()
            if not line: continue
            if line[0] == "map": m = int(line[1], 16)
            elif line[0] == "level": heights[line[1]] = int(line[2])
            elif line[0] == "view": LEVEL_VIEWS[m] = line[1]
        assert m is not None and grid and all(len(r) == len(grid[0]) for r in grid), path
        assert not roles or (len(roles) == len(grid) and all(len(r) == len(grid[0]) for r in roles)), path
        for r in grid + [r for v in more["versions"] for r in v[4]]:
            for ch in r: assert ch in ".?" or ch in heights, (path, ch)
        for v in more["versions"]: assert all(len(g) == 16 and all(len(r) == 20 for r in g) for g in v[4:]), (path, v[0])
        LEVEL_VERSIONS[m] = more
        # a map whose family has no catalog yet (every tile '?', no levels) stays on the rules: embedded,
        # it would send the map down the levels path flat (12-18: every room drawn flat)
        if not heights and all(set(r) <= set("?.") for r in grid): continue
        out.append((m, heights, grid, roles or None))
    return out


def load_models(path=os.path.join(HERE, "materials.txt")):
    """the model lines: (tileset, anchor tile, rows of heights, a height per tile)"""
    models = []
    for line in open(path):
        f = line.split("#")[0].split()
        if len(f) < 4 or f[0] != "model": continue
        rows = [[int(h) for h in r.split(",")] for r in f[3].split("/")]
        assert all(len(r) == len(rows[0]) for r in rows) and len(rows) * len(rows[0]) <= 64, line
        models.append((f[1], int(f[2], 16), rows))
    return models


def load_table(path=os.path.join(HERE, "materials.txt")):
    table = {}
    for line in open(path):
        line = line.split("#")[0].strip()
        if not line or line.startswith("model "): continue
        f = line.split()
        mats = {}
        for g in f[1:]:
            if g == "oblique": mats[-1] = "oblique"; continue
            if g == "room": mats[-2] = "room"; continue
            if g == "climb": mats[-7] = True; continue
            if g == "short": mats[-14] = True; continue
            if g == "glowing": mats[-11] = True; continue
            if g.startswith("gate="): mats[-15] = GATE[g[5:]]; continue
            if g.startswith("place="): mats[-5] = g[6:]; continue   # (scene.py check W3)
            if g.startswith("front="): mats[-4] = int(g[6:]); continue
            if g.startswith("shaft="): mats[-9] = int(g[6:]); continue
            if g.startswith("empty="): mats[-13] = sum(1 << int(n) for n in g[6:].split(",")); continue
            if g.startswith("air="): mats[-12] = [k for r in g[4:].split(",") for a, _, b in [r.partition("-")] for k in range(int(a, 16), int(b or a, 16) + 1)]; continue
            if g == "shade=warm": mats[-8] = "warm"; continue
            if g == "shade=none": mats[-22] = "none"; continue
            if g.startswith("head="): mats[-21] = int(g[5:]); continue
            if g == "side=leaves": mats[-20] = "side"; continue
            if g.startswith("forward="): mats[-6] = int(g[8:]); continue
            if g.startswith("ground="): mats[-3] = int(g[7:], 16); continue
            if g.startswith("haze="):
                ends = [r.partition("-") for r in g[5:].split(",")]
                mats[-23] = [k for a, _, b in ends for k in range(int(a, 16), int(b or a, 16) + 1)]
                continue
            if g.startswith("wall="):
                ends = [r.partition("-") for r in g[5:].split(",")]
                mats[-10] = [k for a, _, b in ends for k in range(int(a, 16), int(b or a, 16) + 1)]
                continue
            m, tiles = g.split("=")
            assert m in CODE or m in VARIANTS or (m.startswith("card.") and m[5:] in CUTS), line
            for r in tiles.split(","):
                a, _, b = r.partition("-")
                for k in range(int(a, 16), int(b or a, 16) + 1): mats[k] = m
        table[f[0]] = mats
    return table


def sheets():
    from PIL import Image, ImageDraw
    path = os.path.join(HERE, "materials.txt")
    table = load_table(path if os.path.exists(path) else os.path.join(HERE, "materials_guess.txt"))
    for ts, ds in sorted(dumps().items()):
        mats = table.get(ts, {})
        pics = []
        for d in ds[:2]:
            im = Image.new("RGB", (d.w, d.h))
            px = im.load()
            for tx, ty, key, k, mound in tiles_of(d):
                pal = d.pal_of(tx, ty)
                p = d.tile_pixels(key & 255, key >> 8)
                for i in range(64): px[tx * 8 + i % 8, ty * 8 + i // 8] = rgb(pal[p[i]])
            # each tile of a material checkered with its colour
            for tx, ty, key, k, mound in tiles_of(d):
                m = mats.get(key)
                if not m: continue
                c = OUTLINE[m.split('.')[0]]
                for i in range(64):
                    x, y = tx * 8 + i % 8, ty * 8 + i // 8
                    o = px[x, y]
                    if (i % 8 + i // 8) % 2 == 0: px[x, y] = c
            im = im.resize((d.w * 2, d.h * 2), Image.NEAREST)
            pics.append(im)
        W = sum(p.width for p in pics) + 8 * (len(pics) - 1)
        out = Image.new("RGB", (W, max(p.height for p in pics)), (40, 0, 40))
        x = 0
        for p in pics: out.paste(p, (x, 0)); x += p.width + 8
        out.save(os.path.join(ROOT, "local/tiles/sheet_%s.png" % ts.replace(":", "_")))
    print("sheets in local/tiles")


def header():
    table = load_table()
    rows, data = [], []
    for ts in sorted(table):
        bank, entry = (int(x, 16) for x in ts.split(":"))
        start = len(data)
        for k, m in sorted(table[ts].items()):
            if k >= 0: data.append((CODE[m] if m in CODE else CODE[VARIANTS[m]] | VARIANT_NO.get(m, 1) << 4 if m in VARIANTS else CODE["card"] | CUTS[m[5:]] << 4) << 9 | k)
        rows.append("  {0x%02x, 0x%02x, %d, %d}," % (bank, entry, start, len(data) - start))
    out = ["// Generated by tools/tiles/tiles.py header from tools/tiles/materials.txt: do not edit.",
           "// Each tileset's tiles that are water, tree leaves, a bush, a dirt mound, standing furniture or",
           "// a low ledge or a picture set into a wall, a window or a door, or a floor sprites lie on, a warp's swirl, open sky, or a post (standing furniture whose top is its picture's top third), or a card (a small thing stood up facing the camera: a brazier, a jar, a statue), or a dais (the stepped sides, front and stairs of a low platform: raised, diorama_scene.c raise_daises) (material << 9 | video memory bank << 8 | tile number); every other tile of a",
           "// listed tileset is a wall when solid and floor when walkable. A tileset not listed falls back",
           "// to the colour rules. Models: furniture shaped in 3D (a throne), wherever its top-left tile",
           "// (anchor: video memory bank << 8 | tile number) is, a height per tile (w x h tiles).",
           "#ifndef DWM_DIORAMA_MATERIALS_H", "#define DWM_DIORAMA_MATERIALS_H", "#include <stddef.h>", "#include <stdint.h>", "",
           "enum { DIORAMA_TM_NONE, DIORAMA_TM_WATER, DIORAMA_TM_LEAVES, DIORAMA_TM_BUSH, DIORAMA_TM_MOUND, DIORAMA_TM_STAND, DIORAMA_TM_LOW, DIORAMA_TM_INSET, DIORAMA_TM_FLAT, DIORAMA_TM_SKY, DIORAMA_TM_POST, DIORAMA_TM_FACE, DIORAMA_TM_LADDER, DIORAMA_TM_CLOUD, DIORAMA_TM_CARD, DIORAMA_TM_DAIS };",
           "typedef struct { uint8_t bank, entry; uint16_t start, count; } DioramaTileset;",
           "typedef struct { uint8_t bank, entry; uint16_t anchor; uint8_t w, h; int8_t height[64]; } DioramaModel;", "",
           "static const uint16_t diorama_tile_materials[] = {"]
    for i in range(0, len(data), 12): out.append("  " + ", ".join("0x%04x" % v for v in data[i:i + 12]) + ",")
    if not data: out.append("  0,")
    obl = [ts for ts in sorted(table) if table[ts].get(-1) == "oblique"]
    out += ["};", "", "static const DioramaTileset diorama_tilesets[] = {"] + rows + ["};", ""]
    out += ["// Oblique tilesets whose every solid tile not listed is a face (a cliff: the great tree's trunk).",
            "static const uint8_t diorama_oblique_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in obl] + (["  {0, 0},"] if not obl else []) + ["};", ""]
    room = [ts for ts in sorted(table) if table[ts].get(-2) == "room"]
    out += ["// Room tilesets (indoors): a plain wall's front stands the right way up at its foot and its lid",
            "// shows the picture its height back (diorama_scene.c upright_walls).",
            "static const uint8_t diorama_room_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in room] + (["  {0, 0},"] if not room else []) + ["};", ""]
    front = [(ts, table[ts][-4]) for ts in sorted(table) if -4 in table[ts]]
    out += ["// Tilesets whose walls are low from a tile row on down (front=N), so what lies behind them shows.",
            "static const uint8_t diorama_front_tilesets[][3] = {"] + ["  {0x%s, 0x%s, %d}," % (*ts.split(":"), n) for ts, n in front] + (["  {0, 0, 0},"] if not front else []) + ["};", ""]
    head = [(ts, table[ts][-21]) for ts in sorted(table) if -21 in table[ts]]
    out += ["// Tilesets seen a little further up the map (head=N, pixels).",
            "static const uint8_t diorama_head_tilesets[][3] = {"] + ["  {0x%s, 0x%s, %d}," % (*ts.split(":"), n) for ts, n in head] + (["  {0, 0, 0},"] if not head else []) + ["};", ""]
    plain = [ts for ts in sorted(table) if -22 in table[ts]]
    out += ["// Tilesets whose faces keep the drawing's own colours (shade=none).",
            "static const uint8_t diorama_plain_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in plain] + (["  {0, 0},"] if not plain else []) + ["};", ""]
    side = [ts for ts in sorted(table) if -20 in table[ts]]
    out += ["// Tilesets whose leaves down a ledge's right side lie along it (side=leaves).",
            "static const uint8_t diorama_side_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in side] + (["  {0, 0},"] if not side else []) + ["};", ""]
    warm = [ts for ts in sorted(table) if -8 in table[ts]]
    out += ["// Tilesets whose shade on the ground is warm (shade=warm).",
            "static const uint8_t diorama_warm_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in warm] + (["  {0, 0},"] if not warm else []) + ["};", ""]
    sea = [ts for ts in sorted(table) if table[ts].get(-5) == "sea"]
    out += ["// Tilesets whose water goes on all round the map (place=sea).",
            "static const uint8_t diorama_sea_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in sea] + (["  {0, 0},"] if not sea else []) + ["};", ""]
    round_ = [ts for ts in sorted(table) if table[ts].get(-5) == "round"]
    out += ["// Tilesets whose sheet of low ground (DioramaScene.moat) goes on all round the map (place=round).",
            "static const uint8_t diorama_round_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in round_] + (["  {0, 0},"] if not round_ else []) + ["};", ""]
    shaft = [(ts, table[ts][-9]) for ts in sorted(table) if -9 in table[ts]]
    out += ["// Tilesets with a shaft going up out of the room (shaft=N): the map's rows over tile row N are its wall.",
            "static const uint8_t diorama_shaft_tilesets[][3] = {"] + ["  {0x%s, 0x%s, %d}," % (*ts.split(":"), n) for ts, n in shaft] + (["  {0, 0, 0},"] if not shaft else []) + ["};", ""]
    empty = [(ts, table[ts][-13]) for ts in sorted(table) if -13 in table[ts]]
    out += ["// Tilesets whose map has screens nobody comes to (empty=N,..): a bit each.",
            "static const struct { uint8_t bank, entry; uint16_t screens; } diorama_empty_screens[] = {"] + ["  {0x%s, 0x%s, 0x%04x}," % (*ts.split(":"), n) for ts, n in empty] + (["  {0, 0, 0},"] if not empty else []) + ["};", ""]
    air = [(ts, k) for ts in sorted(table) for k in table[ts].get(-12, [])]
    out += ["// Rooms open to the sky between their columns (air=L,R,TILES): the bare shaft's left and right half first, then every",
            "// tile that shows it (diorama_scene.c air_at).",
            "static const struct { uint8_t bank, entry; uint16_t tile; } diorama_air_tiles[] = {"] + ["  {0x%s, 0x%s, 0x%03x}," % (*ts.split(":"), k) for ts, k in air] + (["  {0, 0, 0},"] if not air else []) + ["};", ""]
    fwd = [(ts, table[ts][-6]) for ts in sorted(table) if -6 in table[ts]]
    out += ["// Room tilesets whose inner walls stand this many rows further forward (forward=N), not their height",
            "// (diorama_scene.c upright_walls).",
            "static const uint8_t diorama_forward_tilesets[][3] = {"] + ["  {0x%s, 0x%s, %d}," % (*ts.split(":"), n) for ts, n in fwd] + (["  {0, 0, 0},"] if not fwd else []) + ["};", ""]
    gate = [ts for ts in sorted(table) if -15 in table[ts]]
    out += ["// Gate floors' tilesets and what their walls are (gate=; diorama_scene.c gate_walls): 1 face, 2 drum, 3 peak.",
            "static const uint8_t diorama_gate_tilesets[][3] = {"] + ["  {0x%s, 0x%s, %d}," % (*ts.split(":"), table[ts][-15]) for ts in gate] + (["  {0, 0, 0},"] if not gate else []) + ["};", ""]
    glowing = [ts for ts in sorted(table) if -11 in table[ts]]
    out += ["// Room tilesets whose flames light the floor behind them as drawn (glowing; build_colours).",
            "static const uint8_t diorama_glowing_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in glowing] + (["  {0, 0},"] if not glowing else []) + ["};", ""]
    short = [ts for ts in sorted(table) if -14 in table[ts]]
    out += ["// Room tilesets whose back walls are two tiles tall (short; upright_walls).",
            "static const uint8_t diorama_short_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in short] + (["  {0, 0},"] if not short else []) + ["};", ""]
    climb = [ts for ts in sorted(table) if -7 in table[ts]]
    out += ["// Room tilesets where a wall out of the back wall's middle climbs to its top (climb; upright_walls).",
            "static const uint8_t diorama_climb_tilesets[][2] = {"] + ["  {0x%s, 0x%s}," % tuple(ts.split(":")) for ts in climb] + (["  {0, 0},"] if not climb else []) + ["};", ""]
    under = [(ts, table[ts][-3]) for ts in sorted(table) if -3 in table[ts]]
    out += ["// The floor tile laid under every card of a room's tileset (materials.txt ground=TILE), where the",
            "// picture round them doesn't say (diorama_scene.c card_ground_label).",
            "static const struct { uint8_t bank, entry; uint16_t tile; } diorama_card_grounds[] = {"] + ["  {0x%s, 0x%s, 0x%03x}," % (*ts.split(":"), k) for ts, k in under] + (["  {0, 0, 0},"] if not under else []) + ["};", ""]
    over = [(ts, k) for ts in sorted(table) for k in table[ts].get(-10, [])]
    out += ["// Card tiles drawn over a wall, whose foot is under them (materials.txt wall=TILES, diorama_scene.c wall_under).",
            "static const struct { uint8_t bank, entry; uint16_t tile; } diorama_wall_tiles[] = {"] + ["  {0x%s, 0x%s, 0x%03x}," % (*ts.split(":"), k) for ts, k in over] + (["  {0, 0, 0},"] if not over else []) + ["};", ""]
    haze = [(ts, k) for ts in sorted(table) for k in table[ts].get(-23, [])]
    out += ["// A far glow's tiles, their dither one soft glow (materials.txt haze=TILES, diorama_scene.c soften_haze).",
            "static const struct { uint8_t bank, entry; uint16_t tile; } diorama_haze_tiles[] = {"] + ["  {0x%s, 0x%s, 0x%03x}," % (*ts.split(":"), k) for ts, k in haze] + (["  {0, 0, 0},"] if not haze else []) + ["};", ""]
    lv = load_levels()
    out += ["// Levels files (tools/tiles/levels/MM.txt, written by tools/tiles/scene.py build): per tile of a fixed",
            "// map, the level (A-Z) it belongs to or '.' (sky) or '?' (the rules); level[]: each letter's height in",
            "// pixels; roles (or NULL): each tile's role from the catalog (scene.py ROLE_CHARS); tree: the",
            "// catalog's view is tree (one trunk, platforms built onto it: apply_levels).",
            "typedef struct { uint8_t map, w, h, tree; int16_t level[26]; const char *grid, *roles; } DioramaLevels;",
            "static const DioramaLevels diorama_levels[] = {"]
    for m, heights, grid, roles in lv:
        out.append("  {0x%02x, %d, %d, %d, {%s}," % (m, len(grid[0]), len(grid), LEVEL_VIEWS.get(m) == "tree",
                                                ", ".join(str(heights.get(chr(65 + k), 0)) for k in range(26))))
        out += ['   "%s"' % row for row in grid]
        out[-1] += ","
        if roles: out += ['   "%s"' % row for row in roles]
        else: out.append("   NULL")
        out[-1] += "},"
    if not lv: out.append("  {0, 0, 0, 0, {0}, NULL, NULL},")
    out += ["};", "",
            "// The screens of those maps by what is on them (sig: a hash a 16 x 16 block, diorama_scene.c block_sig): the map's",
            "// first picture (grid NULL) and each other version, with its own 20 x 16 grid and roles. keys: a role per",
            "// tile number, for a block that is in none of these.",
            "typedef struct { uint8_t map, x, y; uint16_t sig[80]; const char *grid, *roles; } DioramaLevelsScreen;",
            "static const DioramaLevelsScreen diorama_levels_screens[] = {"]
    sig = lambda h: "{%s}" % ", ".join("0x" + h[i:i + 4] for i in range(0, 320, 4))
    for m, *_ in lv:
        for (x, y), h in sorted(LEVEL_VERSIONS[m]["screens"].items()): out.append("  {0x%02x, %d, %d, %s, NULL, NULL}," % (m, x, y, sig(h)))
        for name, x, y, h, g, r in LEVEL_VERSIONS[m]["versions"]:
            out.append("  {0x%02x, %d, %d, %s,   // %s" % (m, x, y, sig(h), name))
            out += ['   "%s"' % row for row in g]
            out[-1] += ","
            out += ['   "%s"' % row for row in r]
            out[-1] += "},"
    out += ["  {0, 0, 0, {0}, NULL, NULL},", "};", "",
            "static const struct { uint8_t map; const char *role; } diorama_levels_keys[] = {"]
    for m, *_ in lv:
        k = LEVEL_VERSIONS[m]["keys"]
        if k: assert len(k) == 512; out += ["  {0x%02x," % m] + ['   "%s"' % k[i:i + 64].replace("?", ".") for i in range(0, 512, 64)]; out[-1] += "},"
    out += ["  {0, NULL},", "};", ""]
    fars, ftiles = load_far(), []
    out += ["// Far scenery (tools/tiles/far.txt): a strip of w x h tiles (palette << 9 | bank 1 << 8 | tile number, from",
            "// first in diorama_far_tiles) upright behind a high place; top: the map's tile row its first stands at.",
            "static const struct { uint8_t bank, entry, w, h, loop; int8_t top; float tone; uint16_t first; } diorama_far[] = {"]
    for f in fars:
        out.append("  {0x%s, 0x%s, %d, %d, %d, %d, %.3ff, %d}," % (*f["ts"].split(":"), len(f["rows"][0]), len(f["rows"]), f["loop"], f["top"], f["tone"], len(ftiles)))
        for r in f["rows"]: ftiles += r
    out += ["};", "static const uint16_t diorama_far_tiles[] = {"] + ["  " + ", ".join("0x%03x" % v for v in ftiles[i:i + 16]) + "," for i in range(0, len(ftiles), 16)] + ["};", ""]
    import cuts
    out += ["// Card masks (tools/tiles/cutmasks/*.txt, tools/tiles/cuts.py mask): a card tile's cut by hand, a",
            "// row a byte, the leftmost pixel in the top bit (1 the thing, 0 the room behind it); glow: the",
            "// thing's pixels that glow (a flame). A card whose every tile has one is cut by them. top: the tile is",
            "// in its prop's top row (a stack of cards starts again there: rows of an audience, one behind the other).",
            "// prop: 1 and up for a mask marked \"alone\", each its own (its card ends where another thing begins), 0 the rest.",
            "typedef struct { uint8_t bank, entry; uint16_t key; uint8_t rows[8], glow[8], top, prop; } DioramaCardMask;",
            "static const DioramaCardMask diorama_card_masks[] = {"]
    nmask = 0
    for ts, props in sorted(cuts.load_masks().items()):
        bank, entry = (int(x, 16) for x in ts.split(":"))
        seen = set()
        for pi, pr in enumerate(props):
            for ty in range(pr["h"]):
                for tx in range(pr["w"]):
                    key = pr["keys"][ty][tx]
                    if key in seen: continue
                    seen.add(key)
                    bits = [sum(0x80 >> x for x in range(8) if pr["rows"][ty * 8 + y][tx * 8 + x] in "#*") for y in range(8)]
                    glow = [sum(0x80 >> x for x in range(8) if pr["rows"][ty * 8 + y][tx * 8 + x] == "*") for y in range(8)]
                    out.append("  {0x%02x, 0x%02x, 0x%03x, {%s}, {%s}, %d, %d},   // %s" % (bank, entry, key, ", ".join("0x%02x" % r for r in bits),
                                                                         ", ".join("0x%02x" % r for r in glow), ty == 0, pi + 1 if pr["alone"] else 0, pr["name"]))
                    nmask += 1
    if not nmask: out.append("  {0, 0, 0, {0}, {0}, 0, 0},")
    out += ["};", ""]
    models = load_models()
    out.append("static const DioramaModel diorama_models[] = {")
    for ts, anchor, mrows in models:
        bank, entry = (int(x, 16) for x in ts.split(":"))
        out.append("  {0x%02x, 0x%02x, 0x%03x, %d, %d, {%s}}," % (bank, entry, anchor, len(mrows[0]), len(mrows),
                                                            ", ".join(str(h) for r in mrows for h in r)))
    if not models: out.append("  {0, 0, 0, 0, 0, {0}},")
    out.append("};")
    props = load_props()
    out += ["", "// Props: furniture modelled in Big Baba Asset Studio over its picture (tools/tiles/models/*.dwm.json),",
            "// wherever its top-left tile (anchor) is, w x h tiles; pave: the floor in front laid over its",
            "// picture's place (2, \"ground\": \"plain\": the plainest floor near it instead; 3, \"none\": nothing but its mesh); cut: its picture's background (tiles.py cut_background) is holes in the mesh.",
            "// Its triangles: diorama_prop_verts[first .. first + count) (DioramaPropVert, diorama.h).",
            "// mask: the background as trimmed in the studio, a bit per pixel (1 cut), (w * 8 + 7) / 8 bytes a row,",
            "// the leftmost pixel in the top bit; NULL: the port's own rule (cut_background).",
            "// keys: all its tiles, w x h, top row first (0xffff: any), picked from a sheet in the studio; it",
            "// stands only where every one matches. NULL: wherever its anchor is. 0xfffe: any, a seat of an arena's stands.",
            "// wall: it hangs on a room's wall (\"ground\": \"wall\"): the wall keeps its shape and picture.",
            "// tops: a figure walking there stands on its top (a throne's seat); not a house (\"tops\": false);",
            "// 2 or more: nothing higher than that (a throne's back).",
            "typedef struct { uint8_t bank, entry; uint16_t anchor; uint8_t w, h, pave, cut, wall, tops; uint32_t first, count; const uint8_t *mask; const uint16_t *keys; } DioramaProp;",
            "static const DioramaPropVert diorama_prop_verts[] = {"]
    def f(x):
        s = ("%.3f" % x).rstrip("0").rstrip(".")
        return "0" if s in ("-0", "") else s + ("f" if "." in s else "")
    first, prows, masks, seen, ids = 0, [], [], {}, []
    for i, (name, p) in enumerate(props):
        if p.get("cut", True) and p.get("mask"):
            W, H = p["w"] * 8, p["h"] * 8
            mask = p["mask"]
            assert len(mask) == H and all(len(r) == W for r in mask), name
            bits = []
            for r in mask:
                for b in range(0, W, 8):
                    bits.append(sum(0x80 >> k for k in range(8) if b + k < W and r[b + k] == "#"))
            masks.append("static const uint8_t diorama_prop_mask_%d[] = {   // %s" % (i, name))
            for j in range(0, len(bits), 16): masks.append("  " + ", ".join("0x%02x" % v for v in bits[j:j + 16]) + ",")
            masks.append("};")
            p["_mask"] = "diorama_prop_mask_%d" % i
        if p.get("keys"):
            ks = [k for r in p["keys"] for k in r.split()]
            assert len(p["keys"]) == p["h"] and len(ks) == p["w"] * p["h"], name
            assert ks[0] == p["anchor"] or int(ks[0], 16) == int(p["anchor"], 16), name
            masks.append("static const uint16_t diorama_prop_keys_%d[] = {   // %s" % (i, name))
            vals = [ANYKEY.get(k) or int(k, 16) for k in ks]
            for j in range(0, len(vals), 12): masks.append("  " + ", ".join("0x%04x" % v for v in vals[j:j + 12]) + ",")
            masks.append("};")
            p["_keys"] = "diorama_prop_keys_%d" % i
        if p.get("id"): ids.append("DIORAMA_%s = %d" % (name.upper(), i))
        # (a mesh another prop has already: the chests, one a tileset)
        same = json.dumps(p["verts"])
        new = same not in seen
        at = seen.setdefault(same, first)
        if new: out.append("  // %s" % name)
        for v in p["verts"] if new else []:
            out.append("  {%s, 0x%06x}," % (", ".join(f(x) for x in v[:8]), v[8]))
        bank, entry = (int(x, 16) for x in p["tileset"].split(":"))
        prows.append("  {0x%02x, 0x%02x, 0x%03x, %d, %d, %d, %d, %d, %d, %d, %d, %s, %s},   // %s" % (
            bank, entry, ANYKEY.get(p["anchor"]) or int(p["anchor"], 16), p["w"], p["h"], {"pave": 1, "plain": 2, "none": 3, "beside": 4}.get(p.get("ground", "pave"), 0), bool(p.get("cut", True)), p.get("ground") == "wall", int(p.get("tops", True)),
            at, len(p["verts"]), p.get("_mask", "NULL"), p.get("_keys", "NULL"), name))
        if new: first += len(p["verts"])
    if not props: out.append("  {0, 0, 0, 0, 0, 0, 0, 0, 0},")
    out += ["};"] + masks + ["static const DioramaProp diorama_props[] = {"] + (prows or ["  {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, NULL, NULL},"])
    out += ["};"] + (["enum { %s };   // props the scene places itself" % ", ".join(ids)] if ids else []) + ["", "#endif", ""]
    open(os.path.join(ROOT, "src/diorama/materials.h"), "w").write("\n".join(out))
    print("%d tilesets, %d tiles, %d models, %d props (%d triangles)" % (len(rows), len(data), len(models), len(props), first // 3))


# a prop's keys: any tile, not the prop's; any tile, a seat of an arena's stands (diorama_scene.c KEY_CROWD)
ANYKEY = {"---": 0xffff, "***": 0xfffe}
def load_far(path=os.path.join(HERE, "far.txt")):
    """[{ts, top, loop, tone, rows: [[palette << 9 | key]]}] from far.txt"""
    out, pal = [], 0
    for line in open(path):
        w = line.split("#")[0].split()
        if not w: continue
        if w[0] == "far":
            p = dict(x.split("=") for x in w[2:])
            out.append(dict(ts=w[1], top=int(p["top"]), loop=int(p.get("loop", 2)), tone=float(p.get("tone", 1)), rows=[]))
            continue
        row = []
        for x in w:
            k, _, q = x.partition("@")
            pal = int(q) if q else pal
            row.append(pal << 9 | int(k, 16))
        out[-1]["rows"].append(row)
    for f in out: assert f["rows"] and all(len(r) == len(f["rows"][0]) for r in f["rows"]) and len(f["rows"][0]) * len(f["rows"]) <= 32 * 16, f["ts"]
    return out


def load_props():
    """tools/tiles/models/*.dwm.json (Big Baba Asset Studio's export for the port): (name, prop)"""
    import json
    props = []
    for path in sorted(glob.glob(os.path.join(HERE, "models", "*.dwm.json"))):
        p = json.load(open(path))
        assert p.get("format") == "dwm-prop" and len(p["verts"]) % 3 == 0, path
        assert p["w"] * 8 <= 160 and p["h"] * 8 <= 160, path   # (diorama_scene.c CUT_MAX)
        props.append((os.path.basename(path)[:-len(".dwm.json")], p))
    return props




def labels(ts, which=0, x0=0, y0=0, w=160, h=128):
    """local/tiles/label.png: map pixels (x0, y0, w, h) of the tileset's dump, 4x, untinted, each tile's key printed."""
    from PIL import Image, ImageDraw
    d = dumps()[ts][which]
    im = Image.new("RGB", (w * 4, h * 4))
    px = im.load()
    dr = ImageDraw.Draw(im)
    for tx, ty, key, k, mound in tiles_of(d):
        if not (x0 <= tx * 8 < x0 + w and y0 <= ty * 8 < y0 + h): continue
        pal = d.pal_of(tx, ty)
        p = d.tile_pixels(key & 255, key >> 8)
        for i in range(64):
            c = rgb(pal[p[i]])
            for yy in range(4):
                for xx in range(4): px[(tx * 8 - x0 + i % 8) * 4 + xx, (ty * 8 - y0 + i // 8) * 4 + yy] = c
    for tx, ty, key, k, mound in tiles_of(d):
        if not (x0 <= tx * 8 < x0 + w and y0 <= ty * 8 < y0 + h): continue
        X, Y = (tx * 8 - x0) * 4, (ty * 8 - y0) * 4
        dr.rectangle([X, Y, X + 19, Y + 10], fill=(0, 0, 0))
        dr.text((X + 1, Y), "%03x" % key, fill=(255, 255, 255) if key < 256 else (255, 128, 128))
    im.save(os.path.join(ROOT, "local/tiles/label.png"))


def cut_background(c, w, h):
    """The cut a model's picture gets (diorama_scene.c cut_background, the same rule): the commonest
    colour of the top row and the sides, cut away where it reaches in from them. c: w * h colours."""
    edge = [c[x] for x in range(w)] + [c[y * w + (w - 1 if k else 0)] for y in range(h) for k in (0, 1)]
    best, bg = 0, None
    for e in edge:  # (in the C's order: the first commonest wins)
        n = sum(1 for x in range(w) if c[x] == e) + sum((c[y * w] == e) + (c[y * w + w - 1] == e) for y in range(h))
        if n > best: best, bg = n, e
    cut = [False] * (w * h)
    stack = []
    def seed(x, y):
        p = y * w + x
        if not cut[p] and c[p] == bg: cut[p] = True; stack.append(p)
    for x in range(w): seed(x, 0)
    for y in range(h): seed(0, y); seed(w - 1, y)
    while stack:
        p = stack.pop()
        x, y = p % w, p // w
        if x > 0: seed(x - 1, y)
        if x + 1 < w: seed(x + 1, y)
        if y > 0: seed(x, y - 1)
        if y + 1 < h: seed(x, y + 1)
    return cut


def art(ts, anchor, w, h, name=None):
    """One piece of furniture's picture for modelling it in Big Baba Asset Studio (Game Boy art
    mode): the w x h tiles from the first place tile ANCHOR (BTT) is in tileset TS's dumps, as
    local/models/NAME.png (all of it, solid) and NAME.json (where it comes from, and "cut": the
    background the port's own rule cuts away, a row of # cut / . kept per picture row: the
    studio's Auto trim). local/: it is the game's graphics."""
    from PIL import Image
    import json
    anchor = int(anchor, 16) if isinstance(anchor, str) else anchor
    for d in dumps()[ts]:
        at = next(((tx, ty) for tx, ty, key, k, mound in tiles_of(d) if key == anchor), None)
        if at: break
    else:
        sys.exit("tile %03x isn't in tileset %s's dumps" % (anchor, ts))
    tx0, ty0 = at
    W, H = w * 8, h * 8
    c = []
    for y in range(H):
        for x in range(W):
            tx, ty = tx0 + x // 8, ty0 + y // 8
            a = d.at(tx, ty)
            if not a: c.append(0x8000); continue
            t, at_ = a
            c.append(d.pal_of(tx, ty)[d.tile_pixels(t, (at_ >> 3) & 1)[(y % 8) * 8 + x % 8]])
    cut = cut_background(c, W, H)
    # (solid: a clear pixel's colour would be lost in the studio, and the trim can give it back)
    im = Image.new("RGB", (W, H))
    im.putdata([rgb(v) for v in c])
    name = name or "%s_%03x" % (ts.replace(":", ""), anchor)
    out = os.path.join(ROOT, "local/models")
    os.makedirs(out, exist_ok=True)
    im.save(os.path.join(out, name + ".png"))
    meta = {"format": "dwm-art", "name": name, "tileset": ts, "anchor": "%03x" % anchor, "w": w, "h": h,
            "map": "%02x%s" % (d.map, "f" if d.floor else ""), "at": [tx0, ty0],
            "cut": ["".join("#" if cut[y * W + x] else "." for x in range(W)) for y in range(H)]}
    open(os.path.join(out, name + ".json"), "w").write(json.dumps(meta, indent=2) + "\n")
    print("local/models/%s.png: %dx%d tiles from map %s at tile %d,%d" % (name, w, h, meta["map"], tx0, ty0))


def sheetdump():
    """Every map the dumps hold as a sheet to pick furniture from in Big Baba Asset Studio (File >
    Open Sprite Sheet): tools/tiles/sheets/maps/MAP.png (the whole map, as the game draws it) and
    MAP.json (its tileset and every tile's key, BTT, '---' where the map has no screen); then every
    other asset, a folder each (assets.py). The game's graphics: tools/tiles/sheets/ is in
    .gitignore, never commit or upload it."""
    from PIL import Image
    import json, subprocess
    out = os.path.join(HERE, "sheets", "maps")
    os.makedirs(out, exist_ok=True)
    done = set()
    for ts, ds in sorted(dumps().items()):
        for d in ds:
            name = "map%02x%s" % (d.map, "_floor" if d.floor else "")
            tw, th = d.w // 8, d.h // 8
            im = Image.new("RGB", (d.w, d.h))
            px = im.load()
            keys = [["---"] * tw for _ in range(th)]
            for tx, ty, key, k, mound in tiles_of(d):
                keys[ty][tx] = "%03x" % key
                pal = d.pal_of(tx, ty)
                p = d.tile_pixels(key & 255, key >> 8)
                for i in range(64): px[tx * 8 + i % 8, ty * 8 + i // 8] = rgb(pal[p[i]])
            sig = (name, im.tobytes())
            if sig in done: continue   # (a floor dumped twice)
            n, base = 1, name
            while name in {s[0] for s in done}: n += 1; name = "%s_%d" % (base, n)
            done.add((name, im.tobytes()))
            im.save(os.path.join(out, name + ".png"))
            meta = {"format": "dwm-sheet", "kind": "map", "name": name, "tileset": ts, "map": "%02x" % d.map,
                    "floor": bool(d.floor), "w": tw, "h": th, "keys": [" ".join(r) for r in keys]}
            open(os.path.join(out, name + ".json"), "w").write(json.dumps(meta, indent=1) + "\n")
    print("%d map sheets in tools/tiles/sheets/maps" % len(done))
    # every other asset, from the ROM: tilesets, monsters, people, font, menus, battle, borders
    import assets
    assets.main()


def set_mat(ts, m, tiles):
    """materials.txt: tileset ts's material m becomes tiles (BTT[-BTT],...), or none with '-'."""
    path = os.path.join(HERE, "materials.txt")
    lines = open(path).read().splitlines()
    for i, line in enumerate(lines):
        body, _, comment = line.partition("#")
        f = body.split()
        if not f or f[0] != ts: continue
        groups = [g for g in f[1:] if not g.startswith(m + "=")]
        if tiles != "-": groups.append("%s=%s" % (m, tiles))
        groups.sort(key=lambda g: MATERIALS.index(g.split("=")[0]))
        lines[i] = " ".join([ts] + groups) + ("    #" + comment if comment else "")
        break
    else:
        lines.append("%s %s=%s" % (ts, m, tiles))
    open(path, "w", newline="\n").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    if sys.argv[1] == "labels": labels(sys.argv[2], *(int(a, 0) for a in sys.argv[3:]))
    elif sys.argv[1] == "set": set_mat(*sys.argv[2:5])
    elif sys.argv[1] == "art": art(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), *sys.argv[6:7])
    else: {"guess": guess, "sheets": sheets, "header": header, "sheetdump": sheetdump}[sys.argv[1]]()
