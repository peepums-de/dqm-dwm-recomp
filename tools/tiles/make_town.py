# Writes tools/tiles/models/town_32.dwm.json: map 32's little town (tileset 24:15, 32 x 16; 12-22, round 3
# of the outdoor review: its tiles are floor to walk on, so it lay flat among standing trees). Shallow blocks
# of 1 px cubes, each upright at its own drawn foot: the hall with the two dark towers behind, the church and
# the low house before them, the fence. All of it stands behind the row where the feet of someone on these
# tiles are, so nobody stands inside a house. What is town and what is ground is read from the map's dump
# (local/tiles/map_32.bin, harvest.sh): the game's picture isn't written here. Run this, then tiles.py header.
#   python tools/tiles/make_town.py
import os
import propmesh
from tiledump import Dump

TX, TY, W, H = 8, 10, 32, 16
YARD = 3                     # the yard round it is raised so far (diorama_scene.c LOW_H)
TALL = 1.4                   # an upright row's height: seen from 56 degrees above, a row 1 high came out short
# the pieces, front ones first: columns (first, last + 1), rows, the foot's row, how far behind it it starts,
# how deep (0: a sheet; cubes' black tops filled in the cross and the spires), and how far the roof leans back (rows above this one, half a pixel a row)
PIECES = [((0, 6), (0, 4), 16, 0, 0, 0), ((0, 6), (4, 16), 16, 0, 1, 0), ((6, 19), (9, 16), 16, 0, 2, 0), ((19, 32), (12, 16), 16, 1, 0, 0),
          ((5, 17), (0, 11), 16, 2, 0, 0), ((15, 32), (0, 11), 14, 0, 3, 6)]
d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_32.bin"))


def colour(x, y):
    tile, attr = d.at(TX + x // 8, TY + y // 8)
    return d.pal_of(TX + x // 8, TY + y // 8)[d.tile_pixels(tile, (attr >> 3) & 1)[y % 8 * 8 + x % 8]]


def ground():
    """the paper round the houses (also through a corner: the gap between church and towers)"""
    paper = colour(0, 0)
    out, todo = set(), [(x, y) for x in range(W) for y in range(H) if x in (0, W - 1) or y in (0, H - 1)]
    while todo:
        x, y = todo.pop()
        if (x, y) in out or not (0 <= x < W and 0 <= y < H) or colour(x, y) != paper: continue
        out.add((x, y))
        todo += [(x + a, y + b) for a in (-1, 0, 1) for b in (-1, 0, 1)]
    return out


def main():
    tris, bare, used = [], ground(), set()
    for (x0, x1), (y0, y1), foot, behind, deep, roof in PIECES:
        mine = [(x, y) for y in range(y0, y1) for x in range(x0, x1) if (x, y) not in bare and (x, y) not in used]
        used |= set(mine)
        vox, out = {}, []
        for x, y in mine:
            z1 = foot - behind - (max(0, roof - y) + 1) // 2
            for z in range(z1 - max(1, deep), z1): vox[x, foot - 1 - y, z] = (x, y)
        propmesh.voxels(out, vox, lit=propmesh.FIGURE)
        tall = 1 if roof else TALL   # (the hall lower and forward: it hid half the warp's swirl behind it; 12-23, round 23)
        tris += [[v[0], round(YARD + v[1] * tall, 3), v[2] if deep else round(foot - behind - (foot - behind - v[2]) * 0.2, 3)] + v[3:] for v in out]
    # (the paper under it, level with the yard)
    propmesh.quad(tris, [(0, YARD, 0), (0, YARD, H), (W, YARD, H), (W, YARD, 0)], [(0.5, 0.5)] * 4, (0, 1, 0))
    left = {(x, y) for x in range(W) for y in range(H)} - bare - used
    print("pixels in no piece:", sorted(left))
    keys = [" ".join("%03x" % ((a >> 3 & 1) << 8 | t) for t, a in (d.at(TX + x, TY + y) for x in range(W // 8))) for y in range(H // 8)]
    propmesh.write("town_32", "24:15", keys, tris, "tools/tiles/make_town.py", tops=YARD)


if __name__ == "__main__":
    main()
