# Writes the props of map 09, the hall (tileset 29:1f; 12-23, round 23), to tools/tiles/models:
#   arch_09    the arched gold door in the wall behind the carpet, two pixels out of the wall
#   stool_09   a round white stool on four legs
#   stairs_09  the red steps at the corridor's end, on their cream landing
#   vine_09    the vine up the wall and past its top
# Read from the map's dump (local/tiles/map_09.bin, harvest.sh); only picture coordinates and tile numbers are
# written. Run this, then tiles.py header.
#   python tools/tiles/make_halls.py
import math, os
import propmesh
from tiledump import Dump

WALL, GLOW = propmesh.WALL, 2        # diorama.h DIORAMA_PROP_*
d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_09.bin"))


def rgb(x, y):
    t, a = d.at(x // 8, y // 8)
    c = d.pal_of(x // 8, y // 8)[d.tile_pixels(t, a >> 3 & 1)[y % 8 * 8 + x % 8]]
    return c & 31, c >> 5 & 31, c >> 10 & 31


def keys(tx, ty, w, h, open_=()):
    return [" ".join("---" if (x, y) in open_ else "%03x" % ((d.at(tx + x, ty + y)[1] >> 3 & 1) << 8 | d.at(tx + x, ty + y)[0]) for x in range(w)) for y in range(h)]


def write(name, ks, tris, **k):
    propmesh.write(name, "29:1f", ks, tris, "tools/tiles/make_halls.py", tops=False, **k)


def wall(t, x0, z, u0, v0):
    """the plain wall 16 px wide over the thing's own picture on it: the front of the wall beside it"""
    propmesh.quad(t, [(x0, 0, z), (x0 + 16, 0, z), (x0 + 16, 16, z), (x0, 16, z)], [(u0, v0 + 16), (u0 + 16, v0 + 16), (u0 + 16, v0), (u0, v0)], (0, 0, 1), WALL)


def arch():
    t, vox = [], {}
    wall(t, 0, 16.06, 16, 0)
    for r in range(16):
        warm = [x for x in range(16) if rgb(240 + x, r)[0] > rgb(240 + x, r)[2] + 8]
        for x in range(min(warm), max(warm) + 1) if warm else ():
            for z in (16, 17): vox[x, 15 - r, z] = (x, r)
    propmesh.voxels(t, vox, lit=GLOW)     # (in its own colours: the wall's shade made it as dark as the carpet)
    return t


def stool():
    """its seat rows 5 to 10 of the picture, the black line round it, a leg at each corner"""
    vox, CX, CZ, R, BLACK, UNDER = {}, 8.0, 8.5, 5.9, (5, 4), (4, 9)
    BLACK = next((x, y) for y in range(16) for x in range(16) if sum(rgb(224 + x, 48 + y)) < 3)
    for x in range(16):
        for z in range(16):
            q = math.hypot(x + 0.5 - CX, z + 0.5 - CZ) / R
            if q > 1: continue
            edge = any(math.hypot(x + i + 0.5 - CX, z + j + 0.5 - CZ) / R > 1 for i, j in ((1, 0), (-1, 0), (0, 1), (0, -1)))
            vox[x, 6, z] = BLACK if edge else (min(max(x, 4), 11), 5 + int((z - 3) * 5 / 11))
            vox[x, 5, z] = BLACK if edge else (7, 6)
            if edge: vox[x, 4, z] = (7, 6)
    for x in (4, 5, 10, 11):
        for z in (5, 6, 11, 12):
            for y in range(5): vox[x, y, z] = BLACK
    t = []
    propmesh.voxels(t, vox, lit=WALL)
    return t


def stairs():
    """a flight down to the right, as drawn: the light treads, one red side under them all with a black line along its
    steps (deep, each step in a black box of its own, they were books on a shelf; 12-23, round 23)"""
    ORANGE, RED, BLACK, Z0, Z1 = (3, 4), (3, 11), (1, 5), 5, 12
    vox, t = {}, []
    STEP = ((1, 6, 10), (6, 11, 7), (11, 15, 4))
    height = {x: h for a, b, h in STEP for x in range(a, b)}
    for x, h in height.items():
        for y in range(h):
            for z in range(Z0, Z1):
                step = height.get(x + 1, 0)
                edge = z == Z1 - 1 and (y == h - 1 or x in (1, 14) or (step < h and y >= step - 1)) or y == h - 1 and step < h
                vox[x, y, z] = BLACK if edge or y == 0 else ORANGE if y == h - 1 else RED
    propmesh.voxels(t, vox, lit=WALL)
    propmesh.quad(t, [(0, 0.06, 0), (0, 0.06, 16), (16, 0.06, 16), (16, 0.06, 0)], [(12.5, 1.5)] * 4, (0, 1, 0), WALL)
    return t


def vine():
    t, vox = [], {}
    wall(t, 16, 32.06, 0, 16)
    leaf = {(x, r) for x in range(16) for r in range(32) if rgb(288 + x, 128 + r)[1] > 16 and (r < 16 or rgb(288 + x, 128 + r)[1] > rgb(288 + x, 128 + r)[2] + 6 or 4 < x < 13)}
    for x, r in leaf:
        thick = sum((x + i, r + j) in leaf for i, j in ((1, 0), (-1, 0), (0, 1), (0, -1)))
        for z in range(32, 34 + (thick > 2)): vox[16 + x, 31 - r, z] = (16 + x, r)
    propmesh.voxels(t, vox, lit=WALL)
    return t


def main():
    write("arch_09", keys(30, 0, 4, 2, ((2, 0), (3, 0), (2, 1), (3, 1))), arch(), ground="wall")
    write("stool_09", keys(28, 6, 2, 2), stool(), ground="plain")
    write("stairs_09", keys(8, 28, 2, 2), stairs(), ground="plain")
    write("vine_09", keys(34, 16, 4, 4, ((0, 2), (1, 2), (0, 3), (1, 3))), vine(), ground="wall")


if __name__ == "__main__":
    main()
