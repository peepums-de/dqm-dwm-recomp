# Levels files: where each part of an oblique map (the great tree) stands in Diorama.
#
#   python tools/tiles/levels.py seed MM      tools/tiles/levels/MM.txt from the game's own data
#   python tools/tiles/levels.py overlay MM   local/tiles/levels_MM.png: the map, each tile tinted
#                                             and lettered by its level (game graphics: never commit)
#   python tools/tiles/levels.py check [MM]   pieces of one object (a sign, a door, a ladder, a
#                                             banner) given two levels, and other mistakes
#
# A levels file (tools/tiles/levels/README.md) gives every tile of the map a letter: the level it
# belongs to (each letter's height in pixels on a "level" line), '.' for open sky, '?' for the
# port's own rules. Ground tiles lie flat at their level; a face (bark, a wall) stands upright as the
# back of its level's ledge below it, or the front of its level's ledge above it.
#
# seed reads the map's dump (local/tiles/map_MM.bin, tools/tiles/harvest.sh): the platforms are the
# walkable tiles (the game's collision) joined side by side, leaving out ladders and doors
# (materials.txt ladder= / face=); a ladder joins the platform at its top to the one at its foot,
# and its length (8 px a tile) is the drop between them. The lowest platform is 0. A platform no
# ladder reaches is '?' (say its height by hand). A face tile takes the platform below it in its
# column (it rises from that ledge's back), else the one above; a cloud takes what is beside it.
import collections, os, sys

sys.path.insert(0, os.path.dirname(__file__))
import tiles
from tiledump import Dump, rgb

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
LEVELS = os.path.join(HERE, "levels")
K_VOID, K_FLOOR, K_WALL, K_WATER, K_LEAVES, K_BANK, K_BUSH, K_SKY = range(8)


def dump_of(m):
    return Dump(os.path.join(ROOT, "local/tiles/map_%02x.bin" % m))


def grid_info(d):
    """per tile: (key, material or None, kind)"""
    table = tiles.load_table().get(d.tileset, {})
    tw, th = d.w // 8, d.h // 8
    info = [[None] * tw for _ in range(th)]
    for tx, ty, key, k, mound in tiles.tiles_of(d):
        info[ty][tx] = (key, table.get(key), k)
    return info, tw, th


def seed(m):
    d = dump_of(m)
    info, tw, th = grid_info(d)
    mat = lambda x, y: info[y][x][1] if info[y][x] else None
    walk = lambda x, y: info[y][x] is not None and info[y][x][2] in (K_FLOOR, K_BANK, K_BUSH, K_WATER) \
        and mat(x, y) not in ("ladder", "face", "sky", "cloud")
    # platforms: walkable tiles joined side by side
    comp = [[-1] * tw for _ in range(th)]
    n = 0
    for y in range(th):
        for x in range(tw):
            if comp[y][x] >= 0 or not walk(x, y): continue
            stack = [(x, y)]
            comp[y][x] = n
            while stack:
                a, b = stack.pop()
                for c, e in ((a - 1, b), (a + 1, b), (a, b - 1), (a, b + 1)):
                    if 0 <= c < tw and 0 <= e < th and comp[e][c] < 0 and walk(c, e):
                        comp[e][c] = n
                        stack.append((c, e))
            n += 1
    # ladders: runs of ladder tiles down a column; the platform above the top and below the foot
    edges = []
    seen = set()
    for x in range(tw):
        y = 0
        while y < th:
            if mat(x, y) != "ladder" or (x, y) in seen:
                y += 1
                continue
            y0 = y
            while y < th and mat(x, y) == "ladder": seen.add((x, y)); y += 1
            top = comp[y0 - 1][x] if y0 > 0 else -1
            foot = comp[y][x] if y < th else -1
            if top >= 0 and foot >= 0 and top != foot: edges.append((top, foot, (y - y0) * 8, x, y0))
    # heights: from the platforms joined by ladders, the lowest of each group 0
    height = {}
    adj = collections.defaultdict(list)
    for top, foot, drop, x, y0 in edges:
        adj[top].append((foot, -drop))
        adj[foot].append((top, drop))
    for start in range(n):
        if start in height or start not in adj: continue
        group = {start: 0}
        q = [start]
        while q:
            c = q.pop()
            for o, dh in adj[c]:
                if o not in group: group[o] = group[c] + dh; q.append(o)
        low = min(group.values())
        for c, h in group.items(): height[c] = h - low
    sizes = collections.Counter(comp[y][x] for y in range(th) for x in range(tw) if comp[y][x] >= 0)
    # a platform no ladder reaches: as high as the biggest platform it touches through one tile of
    # face? No: left to the rules ('?'), unless it is a sliver (a door's step) beside a known one
    levels = sorted(set(height.values()), reverse=True)
    letter = {h: chr(65 + i) for i, h in enumerate(levels)}
    grid = [["?"] * tw for _ in range(th)]
    for y in range(th):
        for x in range(tw):
            c = comp[y][x]
            if c >= 0 and c in height: grid[y][x] = letter[height[c]]
            elif info[y][x] is None or info[y][x][2] in (K_VOID, K_SKY) or mat(x, y) == "sky": grid[y][x] = "."
    def ground(x, y):
        c = comp[y][x]
        return letter[height[c]] if c >= 0 and c in height else None
    for y in range(th):
        for x in range(tw):
            if grid[y][x] != "?" or comp[y][x] >= 0 or mat(x, y) == "cloud": continue
            # within a cliff's height (16 tiles); farther (the trunk's outer edge, all the way up) it
            # steps with the platform beside it in its row (below)
            below = next((ground(x, b) for b in range(y + 1, min(th, y + 17)) if ground(x, b) or grid[b][x] == "."), None)
            above = next((ground(x, b) for b in range(y - 1, max(-1, y - 17), -1) if ground(x, b) or grid[b][x] == "."), None)
            grid[y][x] = below or above or "?"
    for y in range(th):
        for x in range(tw):
            if mat(x, y) != "cloud": continue
            for dd in range(1, tw):
                for c in (x - dd, x + dd):
                    if 0 <= c < tw and mat(c, y) != "cloud":
                        grid[y][x] = grid[y][c]
                        break
                else: continue
                break
    # what is still unknown (a branch's end, a door's step no ladder reaches): the nearest letter in
    # its row
    for y in range(th):
        for x in range(tw):
            if grid[y][x] != "?": continue
            for dd in range(1, tw):
                hit = [grid[y][c] for c in (x - dd, x + dd) if 0 <= c < tw and grid[y][c] not in "?."]
                if hit:
                    grid[y][x] = hit[0]
                    break
    os.makedirs(LEVELS, exist_ok=True)
    path = os.path.join(LEVELS, "%02x.txt" % m)
    with open(path, "w") as f:
        f.write("# map %02x, tileset %s: seeded by tools/tiles/levels.py seed (platforms from the game's collision,\n"
                "# heights from the ladders between them); edit by hand, then tiles.py header and rebuild.\n" % (m, d.tileset))
        f.write("map %02x\n" % m)
        for h in levels: f.write("level %s %d\n" % (letter[h], h))
        f.write("grid\n")
        for row in grid: f.write("".join(row) + "\n")
    print("%s: %d platforms, %d ladders, %d levels %s; %d platforms no ladder reaches (%s)" % (
        path, n, len(edges), len(levels), levels, sum(1 for c in range(n) if c not in height),
        ", ".join("%d tiles" % sizes[c] for c in range(n) if c not in height)))


def read(m):
    for mm, heights, grid, roles in tiles.load_levels():
        if mm == m: return heights, grid
    sys.exit("no tools/tiles/levels/%02x.txt" % m)


COLOURS = [(255, 80, 80), (255, 170, 40), (240, 240, 60), (80, 220, 80), (60, 200, 255), (110, 110, 255),
           (220, 90, 255), (255, 120, 190), (160, 255, 200), (200, 160, 100)]


def problems(m, heights, grid):
    """pieces of one object (ladder / face / inset tiles touching) with two letters; ladders whose
    length is not the drop between the levels at their ends"""
    d = dump_of(m)
    info, tw, th = grid_info(d)
    mat = lambda x, y: info[y][x][1] if 0 <= x < tw and 0 <= y < th and info[y][x] else None
    out, seen = [], set()
    for y in range(th):
        for x in range(tw):
            if (x, y) in seen or mat(x, y) not in ("face", "inset", "ladder"): continue
            piece, stack = [], [(x, y)]
            seen.add((x, y))
            while stack:
                a, b = stack.pop()
                piece.append((a, b))
                for c, e in ((a - 1, b), (a + 1, b), (a, b - 1), (a, b + 1)):
                    if (c, e) not in seen and mat(c, e) == mat(x, y): seen.add((c, e)); stack.append((c, e))
            letters = sorted(set(grid[b][a] for a, b in piece))
            if len(letters) > 1:
                out.append(("split", piece, "%s at tiles %s has levels %s" % (mat(x, y), min(piece), "".join(letters))))
    return out


def overlay(m):
    from PIL import Image, ImageDraw
    heights, grid = read(m)
    d = dump_of(m)
    info, tw, th = grid_info(d)
    S = 3
    im = Image.new("RGB", (tw * 8 * S, th * 8 * S))
    px = im.load()
    for tx, ty, key, k, mound in tiles.tiles_of(d):
        pal = d.pal_of(tx, ty)
        p = d.tile_pixels(key & 255, key >> 8)
        ch = grid[ty][tx]
        tint = (90, 140, 255) if ch == "." else (128, 128, 128) if ch == "?" else COLOURS[(ord(ch) - 65) % len(COLOURS)]
        walk = info[ty][tx][2] in (K_FLOOR, K_BANK, K_BUSH, K_WATER)
        a = 0.55 if walk else 0.3
        for i in range(64):
            c = rgb(pal[p[i]])
            c = tuple(int(c[j] * (1 - a) + tint[j] * a) for j in range(3))
            for yy in range(S):
                for xx in range(S): px[(tx * 8 + i % 8) * S + xx, (ty * 8 + i // 8) * S + yy] = c
    dr = ImageDraw.Draw(im)
    for ty in range(th):
        for tx in range(tw):
            ch = grid[ty][tx]
            if ch == "?" or ch == ".": continue
            walk = info[ty][tx] and info[ty][tx][2] in (K_FLOOR, K_BANK, K_BUSH, K_WATER)
            X, Y = tx * 8 * S, ty * 8 * S
            if walk or tx % 2 == 0 and ty % 2 == 0:
                dr.rectangle([X + 1, Y + 1, X + 10, Y + 11], fill=(0, 0, 0) if walk else (60, 60, 60))
                dr.text((X + 3, Y + 1), ch, fill=(255, 255, 255))
    for kind, piece, msg in problems(m, heights, grid):
        for a, b in piece: dr.rectangle([a * 8 * S, b * 8 * S, a * 8 * S + 8 * S - 1, b * 8 * S + 8 * S - 1], outline=(255, 0, 0), width=2)
    # the legend
    y = 4
    for k in sorted(heights):
        dr.rectangle([4, y, 120, y + 14], fill=(0, 0, 0))
        dr.rectangle([6, y + 2, 16, y + 12], fill=COLOURS[(ord(k) - 65) % len(COLOURS)])
        dr.text((22, y + 2), "%s  %d px" % (k, heights[k]), fill=(255, 255, 255))
        y += 16
    path = os.path.join(ROOT, "local/tiles/levels_%02x.png" % m)
    im.save(path)
    print(path)


def check(ms):
    bad = 0
    for m, heights, grid, roles in tiles.load_levels():
        if ms and m not in ms: continue
        for kind, piece, msg in problems(m, heights, grid):
            print("map %02x: %s" % (m, msg))
            bad += 1
    print("%d problems" % bad)
    return bad


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "seed": seed(int(sys.argv[2], 16))
    elif cmd == "overlay": overlay(int(sys.argv[2], 16))
    elif cmd == "check": sys.exit(1 if check([int(a, 16) for a in sys.argv[2:]]) else 0)
    else: print(__doc__ if __doc__ else open(__file__).read().split("import")[0])
