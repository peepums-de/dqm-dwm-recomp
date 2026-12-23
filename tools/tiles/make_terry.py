# Writes the props of map 2f, Terry's house (tileset 2d:1a; 12-23, round 23), to tools/tiles/models:
#   bed_2f       a bed with a round head and a footboard, seen from above
#   basket_2f    a round basket heaped full
#   table_2f     the round table on its foot, stool_2f a stool on four legs
#   front_2f_*   the house's outside under its front wall: the wall with its windows goes down past the floor to the
#                flower beds at its foot, as it is drawn (it lay flat before the house, its windows in the floor). A
#                point at height y on ground row z is drawn at row z - y: the wall's top is rows 224 to 235, its outside
#                the 20 rows under them. The passage between the two rooms has the same a tile block further back.
# Read from the map's dump (local/tiles/map_2f.bin, harvest.sh); only picture coordinates and tile numbers are
# written. Run this, then tiles.py header.
#   python tools/tiles/make_terry.py
import math, os
import propmesh
from tiledump import Dump

WALL = propmesh.WALL
d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_2f.bin"))
TS = "2d:1a"


def colour(x, y):
    t, a = d.at(x // 8, y // 8)
    return d.pal_of(x // 8, y // 8)[d.tile_pixels(t, a >> 3 & 1)[y % 8 * 8 + x % 8]]


def green(x, y):
    c = colour(x, y)
    return (c >> 5 & 31) > (c & 31) + 8 and (c >> 5 & 31) > (c >> 10 & 31) + 8


def keys(tx, ty, w, h, open_=()):
    out = []
    for y in range(h):
        row = []
        for x in range(w):
            t, a = d.at(tx + x, ty + y)
            row.append("---" if (x, y) in open_ else "%03x" % ((a >> 3 & 1) << 8 | t))
        out.append(" ".join(row))
    return out


def write(name, ks, tris, **k):
    propmesh.write(name, TS, ks, tris, "tools/tiles/make_terry.py", **k)


def bed():
    """rows 1 to 21 lie on top (its round head's end at the back), rows 22 to 28 are the footboard's front"""
    t, H, FRONT, FOOT, BACK = [], 7, 21, 29, 2
    X0, X1 = 0, 16
    top = [next(r for r in range(FRONT) if colour(48 + x, 192 + r) == 0) for x in range(16)]
    z = lambda r: r - 1 + BACK
    for x in range(X0, X1):
        r = top[x]
        propmesh.quad(t, [(x, H, z(r)), (x, H, z(FRONT)), (x + 1, H, z(FRONT)), (x + 1, H, z(r))], [(x + 0.5, r), (x + 0.5, FRONT), (x + 0.5, FRONT), (x + 0.5, r)], (0, 1, 0), WALL)
        propmesh.quad(t, [(x, 0, z(FRONT)), (x + 1, 0, z(FRONT)), (x + 1, H, z(FRONT)), (x, H, z(FRONT))], [(x + 0.5, FOOT), (x + 0.5, FOOT), (x + 0.5, FRONT), (x + 0.5, FRONT)], (0, 0, 1), WALL)
        propmesh.quad(t, [(x + 1, 0, z(r)), (x, 0, z(r)), (x, H, z(r)), (x + 1, H, z(r))], [(x + 0.5, r + 0.5)] * 4, (0, 0, -1), WALL)
        for side, other in ((-1, x - 1), (1, x + 1)):
            r1 = top[other] if X0 <= other < X1 else FRONT
            if r1 <= r: continue
            p = x if side < 0 else x + 1
            # (its long sides wood under the black line, not a black slab)
            wood = (5.5, 19.5) if not X0 <= other < X1 else (x + 0.5, r + 0.5)
            propmesh.quad(t, [(p, 0, z(r)), (p, 0, z(r1)), (p, H - 1, z(r1)), (p, H - 1, z(r))], [wood] * 4, (side, 0, 0), WALL)
            propmesh.quad(t, [(p, H - 1, z(r)), (p, H - 1, z(r1)), (p, H, z(r1)), (p, H, z(r))], [(x + 0.5, r + 0.5)] * 4, (side, 0, 0), WALL)
    return t


def basket():
    """its heap the picture's rows 1 to 10 from above, the black rim, the bowl's rows 12 to 15 round it"""
    vox, CX, CZ, R = {}, 7.0, 8.0, 6.6
    for x in range(14):
        for z in range(1, 15):
            q = math.hypot(x + 0.5 - CX, z + 0.5 - CZ) / R
            if q > 1: continue
            top = 5 + int(round(3.2 * math.sqrt(max(0, 1 - q * q))))
            for y in range(top):
                low = y < 2 and q > 0.86      # (narrower at its foot)
                if low: continue
                r = 1 + int((z - 1) * 10 / 14)
                vox[x, y, z] = (min(x + 1, 14), r) if y == top - 1 or y > 5 else (x, 11) if y == 4 else (min(max(x, 2), 12), 15 - y)
    t = []
    propmesh.voxels(t, vox, lit=WALL)
    return t


def teddy():
    """the toy bear on the rug, by its hand mask (cutmasks/2d-1a.txt teddy_rug)"""
    f = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "cutmasks/2d-1a.txt")).read().split("prop teddy_rug", 1)[1].split("\n")[1:17]
    own = {(x, r) for r, row in enumerate(f) for x in range(16) if row[x] == "#"}
    t, vox = [], {}
    for x, r in own:
        thick = all((x + i, r + j) in own for i, j in ((1, 0), (-1, 0), (0, 1), (0, -1)))
        # (it leans back on the rug, a row at a time, so the whole of it shows from above; upright, its outline's
        # thickness was a black lump over it. 12-23)
        z = 13 - (15 - r) * 5 // 8
        for k in range(3 if thick else 1): vox[x, 15 - r, z - k] = (x, r)
    propmesh.voxels(t, vox, lit=4)      # (as a figure: the bear of the other room is a card)
    return t


def hearth():
    """the hearth against the back wall, whose front is at row 24: the mantel (rows 8 to 11) a shelf with a pot on
    it, its two sides, the fire set back between them, in its own light"""
    t, B, F, Y = [], 23, 32, 24
    GLOW, DARK, SHELF = 2, (12.5, 15.5), (12.5, 10.5)
    def face(x0, x1, r0, r1, z, lit=WALL): propmesh.quad(t, [(x0, Y + 8 - r1, z), (x1, Y + 8 - r1, z), (x1, Y + 8 - r0, z), (x0, Y + 8 - r0, z)], [(x0, r1), (x1, r1), (x1, r0), (x0, r0)], (0, 0, 1), lit)
    def side(x, y0, y1, z0, z1, n, at): propmesh.quad(t, [(x, y0, z0), (x, y0, z1), (x, y1, z1), (x, y1, z0)], [at] * 4, (n, 0, 0), WALL)
    def top(x0, x1, y, z0, z1, at): propmesh.quad(t, [(x0, y, z0), (x0, y, z1), (x1, y, z1), (x1, y, z0)], [at] * 4, (0, 1, 0), WALL)
    face(0, 32, 8, 12, F + 1.5)
    top(0, 32, Y, B, F + 1.5, SHELF)
    for x, n in ((0, -1), (32, 1)):
        side(x, Y - 4, Y, B, F + 1.5, n, (1.5 if n < 0 else 30.5, 11.5))
        side(x, 0, Y - 4, B, F, n, (1.5 if n < 0 else 30.5, 14.5))
    for a, b, r0 in ((0, 7, 12), (25, 32, 12)): face(a, b, r0, 32, F)
    face(7, 25, 12, 15, F)
    face(7, 25, 15, 32, F - 2, GLOW)
    for x, n in ((7, 1), (25, -1)): side(x, 0, Y - 7, F - 2, F, n, DARK)
    top(7, 25, 0.05, F - 2, F, DARK)
    # the pot
    # (round, its own columns round it, dark inside its rim)
    pot = {}
    for x in range(7):
        for z in range(7):
            q = math.hypot(x - 3, z - 3)
            for y in range(7):
                if q < 3.6 and (y < 6 or q > 2.3): pot[9 + x, Y + y, B + 2 + z] = ((12, 5) if y == 6 else (9 + min(max(x, 1), 5), 7 - y)) if q > 2.3 else (12, 3)
    propmesh.voxels(t, pot, lit=WALL)
    # (the wall behind it, whose top is the tile row over it: too short for a wall of its own there)
    t = [[v[0], v[1], v[2] + 8, v[3], v[4] + 8] + v[5:] for v in t]
    propmesh.quad(t, [(0, Y, 24), (0, Y, 32), (32, Y, 32), (32, Y, 24)], [(0, 0), (0, 8), (32, 8), (32, 0)], (0, 1, 0), WALL)
    propmesh.quad(t, [(32, 0, 24), (0, 0, 24), (0, Y, 24), (32, Y, 24)], [(32, 8), (0, 8), (0, 0), (32, 0)], (0, 0, -1), WALL)
    return t


def round_top(vox, cx, cz, rx, rz, y, rows, x0, columns):
    """a slab one cube thick, the picture's rows and columns of its top fitted to it"""
    for z in range(int(cz - rz), int(cz + rz) + 1):
        for x in range(int(cx - rx), int(cx + rx) + 1):
            if ((x + 0.5 - cx) / rx) ** 2 + ((z + 0.5 - cz) / rz) ** 2 > 1: continue
            r = rows[0] + int((z + 0.5 - cz + rz) / (2 * rz) * (rows[1] - rows[0]))
            vox[x, y, z] = (x0 + min(max(int(x - cx + rx), 0), columns - 1), min(r, rows[1] - 1))


def table():
    vox, BLACK, DARK, WOOD = {}, (16, 8), (10, 7), (12, 5)
    # (its foot: narrow, spreading a little)
    for x in range(16):
        for y in range(8):
            for z in range(16):
                r = 4.2 if y > 1 else 5.6
                if math.hypot(x + 0.5 - 8, (z + 0.5 - 8) * 1.2) < r: vox[x + 8, y, z] = BLACK if y == 0 or x % 3 == 0 else DARK
    round_top(vox, 16, 8, 15, 7.0, 8, (0, 8), 1, 30)
    round_top(vox, 16, 8, 16, 7.9, 9, (0, 8), 0, 32)
    rim = {}
    for (x, y, z), p in list(vox.items()):
        if y == 8: vox[x, y, z] = DARK
        if y == 9:
            edge = any((x + a, 9, z + b) not in vox for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1)))
            vox[x, y, z] = BLACK if edge else p if colour(224 + p[0], 192 + p[1]) else WOOD
    t = []
    propmesh.voxels(t, vox, lit=WALL)
    return t


def stool():
    # (rows 4 to 8 its seat, the black line round it, a foot at each corner)
    vox, BLACK, WOOD, SEAT = {}, (5, 4), (4, 9), None
    round_top(vox, 8, 9, 5.8, 4.6, 5, (5, 8), 2, 12)
    for (x, y, z), p in list(vox.items()):
        edge = any((x + a, 5, z + b) not in vox for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1)))
        vox[x, 5, z] = BLACK if edge else p if colour(208 + p[0], 192 + p[1]) else (6, 5)
        vox[x, 4, z] = BLACK if edge else WOOD
        vox[x, 3, z] = WOOD
    for x in (3, 4, 11, 12):
        for z in (6, 7, 11, 12):
            for y in range(4): vox[x, y, z] = BLACK if y == 0 or x in (3, 12) else WOOD
    t = []
    propmesh.voxels(t, vox, lit=WALL)
    return t


TOP, UP = 12, 8.0            # the wall's top: its rows, its height over the floor
K, ROWS = 1.5, 20            # the outside's rows, how high one is
EPS = 0.04                   # (a piece's picture kept inside its tile: at the seams dots of the next one, a leaf or a line, came through)


def flowers():
    """the flower beds' pixels in the map's picture, each with its distance from the bush's edge"""
    leaf = {(x, y) for x in range(320) for y in range(240, 256) if d.at(x // 8, y // 8)[0] in FLOWERS and green(x, y)}
    # (the picture whole from its top leaf in each column to its lowest: the blossoms are white and the wall's purple)
    out = set()
    for x in range(320):
        ys = [y for i in (-1, 0, 1) for y in range(240, 256) if (x + i, y) in leaf]
        out |= {(x, y) for y in range(min(ys), max(ys) + 1) if d.at(x // 8, y // 8)[0] in FLOWERS} if ys else set()
    dist = {}
    for x, y in out:
        q = 1
        while q < 5 and all((x + i, y + j) in out or y + j > 255 for i in range(-q, q + 1) for j in range(-q, q + 1) if abs(i) + abs(j) <= q): q += 1
        dist[x, y] = q
    return dist


def bush(t, tx, w, z, row):
    """the flowers of w tile columns from tx, before a wall whose front is at z: a bush by its outline, thicker in its
    middle. row: the picture row the prop begins at"""
    vox = {}
    for (x, y), q in BEDS.items():
        if not tx * 8 <= x < (tx + w) * 8: continue
        # (the wall seen between the leaves is shade in it; the blossoms' own purple touches their white)
        px = x, y
        if colour(x, y) == colour(20, 238) and sum(colour(x + i, y + j) == CREAM for i in (-1, 0, 1) for j in (-1, 0, 1) if 0 <= x + i < 320 and y + j < 256) < 2:
            px = next(((x + i, y + j) for k in range(1, 8) for i in range(-k, k + 1) for j in range(-k, k + 1) if (x + i, y + j) in BEDS and tx * 8 <= x + i < (tx + w) * 8 and green(x + i, y + j)), px)
        for i in range(1 + q): vox[x - tx * 8, 255 - y, z + i] = (px[0] - tx * 8, px[1] - row)
    b = []
    propmesh.voxels(b, vox, lit=WALL)
    # (a row of it as high as one of the wall's)
    t += [[v[0], round(v[1] * K + UP - ROWS * K, 3)] + v[2:] for v in b]
    return t


def front(w, tx, ty, ends, pier=None):
    """w tiles from (tx, ty): the wall's top (rows 0 to 11), its outside (12 to 31), the flowers before it. ends: its
    left and right end free, a side of its own there. pier: the tile column at the house's corner, as high as the
    side wall that ends at it"""
    t, z0, z1, x0, x1 = [], 0, TOP, 0, w * 8
    down = UP - ROWS * K
    y_of = lambda r: UP - (r - TOP) * K
    propmesh.quad(t, [(x0, UP, z0), (x0, UP, z1), (x1, UP, z1), (x1, UP, z0)], [(x0, 0), (x0, TOP), (x1, TOP), (x1, 0)], (0, 1, 0), WALL)
    propmesh.quad(t, [(x1, 0, z0), (x0, 0, z0), (x0, UP, z0), (x1, UP, z0)], [(x1, TOP), (x0, TOP), (x0, 4), (x1, 4)], (0, 0, -1), WALL)
    # its outside: the picture, a plain piece of the same wall where flowers stand before it
    plain = next(x for x in range(w) if d.at(tx + x, ty + 2)[0] == 8)
    for x in range(x0, x1, 8):
        u = plain * 8 if d.at(tx + x // 8, ty + 3)[0] in FLOWERS else x
        for a, b, uu in ((TOP, 16, x), (16, 32, u)):
            propmesh.quad(t, [(x, y_of(b), z1), (x + 8, y_of(b), z1), (x + 8, y_of(a), z1), (x, y_of(a), z1)], [(uu + EPS, b - EPS), (uu + 8 - EPS, b - EPS), (uu + 8 - EPS, a + EPS), (uu + EPS, a + EPS)], (0, 0, 1), WALL)
    for x, n, on in ((x0, -1, ends[0]), (x1, 1, ends[1])):
        if not on: continue
        u = plain * 8 + 4.5
        zb = z0 if pier is not None else z0 - 4     # (beside the passage back to its front: a black slit stood there)
        propmesh.quad(t, [(x, down, zb), (x, down, z1), (x, 0, z1), (x, 0, zb)], [(u, 20)] * 4, (n, 0, 0), WALL)
        e = x if pier is not None else x + n * 0.06     # (over the side of the wall's corner behind it)
        propmesh.quad(t, [(e, 0, zb), (e, 0, z1), (e, UP, z1), (e, UP, zb)], [(u, 20)] * 4, (n, 0, 0), WALL)
    if pier is not None:
        a, b, h = pier * 8, pier * 8 + 8, 16
        propmesh.quad(t, [(a, h, z0), (a, h, z1), (b, h, z1), (b, h, z0)], [(a, 0), (a, TOP), (b, TOP), (b, 0)], (0, 1, 0), WALL)
        propmesh.quad(t, [(a, UP, z1), (b, UP, z1), (b, h, z1), (a, h, z1)], [(a, TOP), (b, TOP), (b, TOP - 8), (a, TOP - 8)], (0, 0, 1), WALL)
        for x, n in ((a, -1), (b, 1)):     # (its bricks a pixel each: twelve rows deep squeezed into one tile they were a jumble)
            for q0, q1 in ((z0, 8), (8, z1)):
                propmesh.quad(t, [(x, UP, q0), (x, UP, q1), (x, h, q1), (x, h, q0)], [(a + EPS, 8), (a + q1 - q0 - EPS, 8), (a + q1 - q0 - EPS, 0), (a + EPS, 0)], (n, 0, 0), WALL)
    return bush(t, tx, w, z1, ty * 8)


FLOWERS = {0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f}
BEDS = flowers()
CREAM = max((colour(x, y) for x, y in BEDS), key=lambda c: (c & 31) + (c >> 5 & 31) + (c >> 10 & 31))


def passage():
    """its front, in line with the rooms' (it is drawn a block further back: seen in depth that was a slab hanging in a
    dark notch between them), the same wall of its own pixels"""
    t, z1 = [], 16 + TOP
    y_of = lambda r: UP - (r - TOP) * K
    for a, b, r0, r1 in ((0, TOP, 0, TOP), (TOP, 16, 4, 8), (16, z1, 0, TOP)):
        propmesh.quad(t, [(0, UP, a), (0, UP, b), (16, UP, b), (16, UP, a)], [(1, r0), (1, r1), (15, r1), (15, r0)], (0, 1, 0), WALL)
    propmesh.quad(t, [(16, 0, 0), (0, 0, 0), (0, UP, 0), (16, UP, 0)], [(16, TOP), (0, TOP), (0, 4), (16, 4)], (0, 0, -1), WALL)
    # (its picture has 20 rows of outside as theirs: the line under its bricks, plain wall, the moulding; the black at its corners left out)
    propmesh.quad(t, [(0, y_of(32), z1), (16, y_of(32), z1), (16, y_of(TOP), z1), (0, y_of(TOP), z1)], [(2, 32), (14, 32), (14, TOP), (2, TOP)], (0, 0, 1), WALL)
    return t


def main():
    write("bed_2f", keys(6, 24, 2, 4), bed(), ground="beside", tops=64 + 8)   # (64: who is exactly on it lies in it)
    write("basket_2f", keys(2, 24, 2, 2), basket(), tops=False)
    write("table_2f", keys(28, 24, 4, 2), table(), ground="beside", tops=False)
    write("stool_2f", keys(26, 24, 2, 2), stool(), ground="beside", tops=False)
    write("teddy_2f", keys(10, 24, 2, 2), teddy(), ground="beside", tops=False)
    write("hearth_2f", keys(8, 16, 4, 5), hearth(), ground="none", tops=False)
    for name, x, ends, pier in (("l1", 1, (True, False), 0), ("l2", 10, (False, True), None), ("r1", 21, (True, False), None), ("r2", 30, (False, True), 8)):
        write("front_2f_" + name, keys(x, 28, 9, 4), front(9, x, 28, ends, pier), ground="none", tops=False)
    # (the flowers go on a tile past the house's corners)
    for name, x in (("le", 0), ("re", 39)):
        write("front_2f_" + name, keys(x, 30, 1, 2), bush([], x, 1, TOP - 16, 240), ground="none", tops=False)
    write("front_2f_m", keys(19, 26, 2, 6, ((1, 4), (1, 5))), passage(), ground="none", tops=False)


if __name__ == "__main__":
    main()
