# Writes tools/tiles/models/cave.dwm.json: map 06's gatehouse (tileset 29:0e) with the orange rock and its cave
# mouth in it (12-23, round 23; it was one flat upright picture, so from above the rock looked half as tall as it is
# drawn). The roof and its battlement on a plain brick wall, a post at each side, and before the wall the rock as a
# mound, each pixel as far out as it is far from the rock's outline, the mouth open into the dark.
# The rock's outline is read from local/tiles/map_06.bin; only picture coordinates are written.
#   python tools/tiles/make_cave.py
import math, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import propmesh, tiledump

X0 = 192                     # the gatehouse's corner on the map (row 0)
W, H = 96, 64
WALL = 50                    # the brick wall's front
TALL = 54                    # the wall's height
REACH, DEEP = 5, 3           # it comes this far out this far from its outline; and LEAN further at its foot
LEAN, BUMP = 6, 1.5            # the two ringed stones stand this much out of it
RINGS = ((32.5, 38.5), (64.5, 38.5))   # their middles
FOOT = 61                    # the rock's last row (under it the picture has the floor's light boards)
ROW = 1.42                   # a row of the rock: seen from above, a row 1 high came out short
OPEN, GROUND, ROCK = 10, 15, 16  # diorama.h DIORAMA_PROP_* (GROUND: the picture as it is on the map, also outside this piece)
CX = 47.5                    # its middle
TOP, PEAK = 24, 25           # the picture's first row under the battlement; the rock's top row
MOUTH = (38, 57, 47)         # the mouth is black between these columns, from this row on
KEYS = """030 008 009 008 009 008 009 008 009 008 009 030
030 008 009 008 009 008 009 008 009 008 009 030
039 019 018 019 018 019 018 019 018 019 018 019
046 007 031 032 033 034 035 036 037 007 006 047
056 040 041 042 043 044 045 042 043 048 049 057
056 050 051 052 053 054 055 052 053 058 059 057
056 03a 03b 03c 064 065 068 069 03d 03e 03f 057
00a 04a 04b 04c 066 067 06a 06b 04d 04e 04f 00b""".split("\n")


def picture():
    d = tiledump.Dump(os.path.join(propmesh.HERE, "..", "..", "local", "tiles", "map_06.bin"))
    px = {}
    for ty in range(H // 8):
        for tx in range(W // 8):
            t, at = d.at(X0 // 8 + tx, ty)
            pal, p = d.pal_of(X0 // 8 + tx, ty), d.tile_pixels(t, (at >> 3) & 1)
            for i in range(64):
                c = pal[p[i]]
                px[tx * 8 + i % 8, ty * 8 + i // 8] = (c & 31, c >> 5 & 31, c >> 10 & 31)
    return px


def tiled(tris, p0, along, x_len, y0, y1, u0, v0, n, lit, period=8, rows=4):
    """a brick wall from p0 along (x or z), y0 to y1, laid with the piece of bricks at (u0, v0), its rows level"""
    a = 0
    while a < x_len:
        w = min(period - a % period, x_len - a)
        y = y1
        while y > y0:
            k = (y1 - y) % rows
            h = min(rows - k, y - y0)
            c = [(a, y - h), (a + w, y - h), (a + w, y), (a, y)]
            at = [(p0[0] + s, t, p0[1]) if along == "x" else (p0[0], t, p0[1] + s) for s, t in c]
            u = a % period
            propmesh.quad(tris, at, [(u0 + u, v0 + k + h), (u0 + u + w, v0 + k + h), (u0 + u + w, v0 + k), (u0 + u, v0 + k)], n, lit)
            y -= h
        a += w


def cave():
    px, tris = picture(), []
    black = lambda p: max(p) < 6
    rust = lambda p: p[0] > p[1] * 1.5 and p[0] > 12        # (the rock's orange and brown; the wall's is olive)
    # the rock: in each row from its first orange pixel to its last
    # (inside a round outline: at its sides the bricks take on its brown a few pixels out)
    own = {}
    for r in range(PEAK, FOOT):
        xs = [x for x in range(8, W - 8) if rust(px[x, r]) and (abs(x - CX) / 37.5) ** 2.2 + (max(0, 58 - r) / 36) ** 2.2 <= 1]
        own[r] = (min(xs), max(xs)) if r < 58 else own[57]
    # (its edge a smooth line along the drawn one: against the wall every pixel's step showed as a saw's tooth;
    # rounder over its top)
    def side(y, d):
        near = [own[min(FOOT - 1, max(PEAK, r))][d > 0] + (d > 0) for r in range(math.floor(y) - 2, math.floor(y) + 2)]
        x = sum(near) / len(near)
        return CX + (x - CX) * min(1, 0.62 + 0.38 * math.sqrt(min(1, (y - PEAK) / 5)))
    rock = {(x, r) for r in range(PEAK, FOOT) for x in range(math.floor(min(side(r, -1), side(r + 1, -1))), math.ceil(max(side(r, 1), side(r + 1, 1))))}
    edge = [(side(r / 12, d), r / 12) for r in range(PEAK * 12, FOOT * 12 + 1) for d in (1, -1)]
    near_rust = lambda x, r: min((c for c in range(own[r][0], own[r][1] + 1) if rust(px[c, r])), key=lambda c: abs(c - x))
    mouth = set()
    for r in range(MOUTH[2], FOOT):
        for d in (1, -1):
            x = 47
            while MOUTH[0] <= x < MOUTH[1] and black(px[x, r]): mouth.add((x, r)); x += d
    # its surface, a face a pixel: out of the wall round its edge, leaning back a little, its two ringed stones round.
    # (as good as flat else: as a dome, or with every stone rounded, the drawing was smeared; two blind reviews, round 23)
    near = {}
    ring = lambda x, y: max(math.sqrt(max(0, 1 - ((x - a) ** 2 + (y - b) ** 2) / 100)) for a, b in RINGS)
    edge += [(side(PEAK, -1) + k / 12, PEAK) for k in range(int(12 * (side(PEAK, 1) - side(PEAK, -1))))]
    def out(x, y):
        if (x, y) not in near:
            d = min(math.hypot(x - ex, (y - er) * ROW) for ex, er in edge)
            if d < 0.1: d = 0
            near[x, y] = WALL + max(min(1, d / REACH), min(1, (y - 44) / 9)) * (DEEP + LEAN * (y - PEAK) / (FOOT - PEAK) + BUMP * ring(x, y))
        return near[x, y]
    for x, r in sorted(rock - mouth):
        c = [(min(side(b, 1), max(side(b, -1), a)), b) for a, b in ((x, r + 1), (x + 1, r + 1), (x + 1, r), (x, r))]
        q = [(a, (FOOT - b) * ROW, out(a, b)) for a, b in c]
        dx, dy = (q[1][2] + q[2][2] - q[0][2] - q[3][2]) / 2, (q[3][2] + q[2][2] - q[0][2] - q[1][2]) / 2 / ROW
        l = math.sqrt(dx * dx + dy * dy + 1)
        if own[r][0] <= x <= own[r][1] and rust(px[x, r]) + black(px[x, r]): at = [(a, r + b - r) for a, b in c]
        else: at = [(near_rust(x, r) + 0.5, r + 0.5)] * 4
        propmesh.quad(tris, q, at, (-dx / l, -dy / l, 1 / l), ROCK)
        for d in (1, -1):                                   # (its sides, upright at its foot: bevelled there it hung over the floor)
            f, g = q[1 if d > 0 else 0], q[2 if d > 0 else 3]
            if (x + d, r) not in rock and max(f[2], g[2]) > WALL:
                k = [(f[0], f[1], WALL), f, g, (g[0], g[1], WALL)]
                propmesh.quad(tris, k if d < 0 else [k[1], k[0], k[3], k[2]], [(near_rust(x, r) + 0.5, r + 0.5)] * 4, (d, 0, 0), ROCK)
            if (x + d, r) in mouth:
                a = x + (d > 0)
                f, g = q[1 if d > 0 else 0], q[2 if d > 0 else 3]
                k = [(a, f[1], WALL + 4), f, g, (a, g[1], WALL + 4)]
                propmesh.quad(tris, k if d < 0 else [k[1], k[0], k[3], k[2]], [(x + 0.5, r + 0.5)] * 4, (d, 0, 0), ROCK)
        if (x, r + 1) in mouth:
            propmesh.quad(tris, [(x, q[0][1], WALL + 4), (x + 1, q[0][1], WALL + 4), q[1], q[0]], [(x + 0.5, r + 0.5)] * 4, (0, -1, 0), ROCK)
    # the dark in the mouth, and its worn floor
    propmesh.quad(tris, [(MOUTH[0] - 1, 0, WALL + 4), (MOUTH[1] + 1, 0, WALL + 4), (MOUTH[1] + 1, (FOOT - MOUTH[2] + 1) * ROW, WALL + 4), (MOUTH[0] - 1, (FOOT - MOUTH[2] + 1) * ROW, WALL + 4)],
                  [(47.5, 55.5)] * 4, (0, 0, 1), OPEN)
    propmesh.quad(tris, [(MOUTH[0] + 1, 0.1, WALL), (MOUTH[0] + 1, 0.1, WALL + DEEP + LEAN), (MOUTH[1] - 1, 0.1, WALL + DEEP + LEAN), (MOUTH[1] - 1, 0.1, WALL)], [(47.5, 55.5)] * 4, (0, 1, 0), OPEN)
    # the wall behind it, the battlement's edge along its top
    propmesh.quad(tris, [(0, TALL - 3, WALL), (W, TALL - 3, WALL), (W, TALL, WALL), (0, TALL, WALL)], [(0, 24), (W, 24), (W, 21), (0, 21)], (0, 0, 1), OPEN)
    tiled(tris, (0, WALL), "x", W, 0, TALL - 3, 8, 28, (0, 0, 1), OPEN)
    # the roof
    propmesh.quad(tris, [(0, TALL, WALL - 21), (0, TALL, WALL), (W, TALL, WALL), (W, TALL, WALL - 21)], [(0, 0), (0, 21), (W, 21), (W, 0)], (0, 1, 0), OPEN)
    for x, n in ((0, -1), (W, 1)):
        tiled(tris, (x, WALL - 21), "z", 21, 0, TALL, 8, 28, (n, 0, 0), OPEN)
    # a post at each side: its picture in front, its edge's pixel on its sides
    for x in (0, W - 8):
        z = WALL + DEEP + LEAN
        s = TALL / (H - TOP)
        for r in range(TOP, H):
            y0, y1 = (H - 1 - r) * s, (H - r) * s
            propmesh.quad(tris, [(x, y0, z), (x + 8, y0, z), (x + 8, y1, z), (x, y1, z)], [(x, r + 1), (x + 8, r + 1), (x + 8, r), (x, r)], (0, 0, 1), OPEN)
        for xx, n in ((x, -1), (x + 8, 1)):
            tiled(tris, (xx, WALL), "z", DEEP + LEAN, 0, TALL, 8, 28, (n, 0, 0), OPEN)
        propmesh.quad(tris, [(x, TALL, WALL), (x, TALL, z), (x + 8, TALL, z), (x + 8, TALL, WALL)], [(x, 13), (x, 21), (x + 8, 21), (x + 8, 13)], (0, 1, 0), OPEN)
    # the floor before the wall: the room's boards, the 16 x 16 piece under the picture's corner
    for x in range(0, W, 16):
        propmesh.quad(tris, [(x, 0, WALL), (x, 0, H), (x + 16, 0, H), (x + 16, 0, WALL)], [(0, WALL + 16), (0, H + 16), (16, H + 16), (16, WALL + 16)], (0, 1, 0), GROUND)
    return tris


if __name__ == "__main__":
    propmesh.write("cave", "29:0e", KEYS, cave(), "tools/tiles/make_cave.py", ground="none", tops=False)
