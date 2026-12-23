# Writes tools/tiles/models/beds_05.dwm.json: map 05's two beds (tileset 29:09), side by side against the
# hedge, as one low box (12-22, round 20; the "low" shape raised their tiles whole, so a slab of floor stood
# in front of them and to their side). Its top is the drawn bed down to the footboard, the footboard's rows
# stand upright in front. Read from the map's dump (local/tiles/map_05.bin, harvest.sh), whose picture isn't
# written here. Run this, then tiles.py header.
#   python tools/tiles/make_beds_05.py
import os
import propmesh
from tiledump import Dump

TX, TY, W, H = 42, 2, 4, 4   # its tiles
FRONT, FOOT = 38, 45         # the footboard's first row under the bed's top, and the row after its last (from tile row 0)
BACK = 3                     # how far in front of the hedge the bed's first row lies
d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_05.bin"))


def light(x, y):
    tile, attr = d.at(TX + x // 8, TY + y // 8)
    c = d.pal_of(TX + x // 8, TY + y // 8)[d.tile_pixels(tile, (attr >> 3) & 1)[y % 8 * 8 + x % 8]]
    return (c & 31) * 3 + (c >> 5 & 31) * 6 + (c >> 10 & 31)


def main():
    tris, h = [], FOOT - FRONT
    front, foot = FRONT - TY * 8, FOOT - TY * 8
    z = lambda r: r - first + BACK        # where a row of its top lies
    # (the headboard's black outline: what is above it in a column is floor)
    top = [next(r for r in range(front) if light(x, r) == 0) for x in range(W * 8)]
    first = min(top)
    for x, r in enumerate(top):
        propmesh.quad(tris, [(x, h, z(r)), (x, h, z(front)), (x + 1, h, z(front)), (x + 1, h, z(r))], [(x + 0.5, r), (x + 0.5, front), (x + 0.5, front), (x + 0.5, r)], (0, 1, 0))
        propmesh.quad(tris, [(x, 0, z(front)), (x + 1, 0, z(front)), (x + 1, h, z(front)), (x, h, z(front))], [(x + 0.5, foot), (x + 0.5, foot), (x + 0.5, front), (x + 0.5, front)], (0, 0, 1))
        propmesh.quad(tris, [(x + 1, 0, z(r)), (x, 0, z(r)), (x, h, z(r)), (x + 1, h, z(r))], [(x + 0.5, r + 0.5)] * 4, (0, 0, -1))
        # (its sides, and the steps of the headboard's round ends: the outline's black)
        for side, other in ((-1, x - 1), (1, x + 1)):
            r1 = top[other] if 0 <= other < W * 8 else front
            if r1 <= r: continue
            p = x if side < 0 else x + 1
            propmesh.quad(tris, [(p, 0, z(r)), (p, 0, z(r1)), (p, h, z(r1)), (p, h, z(r))], [(x + 0.5, r + 0.5)] * 4, (side, 0, 0))
    keys = [" ".join("%03x" % ((a >> 3 & 1) << 8 | t) for t, a in (d.at(TX + x, TY + y) for x in range(W))) for y in range(H)]
    propmesh.write("beds_05", "29:09", keys, tris, "tools/tiles/make_beds_05.py")


if __name__ == "__main__":
    main()
