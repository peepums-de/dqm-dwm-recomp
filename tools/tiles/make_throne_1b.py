# Writes tools/tiles/models/throne_1b.dwm.json: map 1b's throne (tileset 30:17, 64 x 48, 12-22). Its picture
# read as: a plain red wall, level with the curtains beside it (rows 0-1 and between the horns); before it
# the throne's back, upright: the horned crest (rows 2-13), two framed panels and the round red cushion
# (rows 14-30); at each side a pedestal (ledge rows 30-31, balusters 32-41, base 42-46), and between them
# the seat (its top rows 32-34, its front with the gold trim and the feet 35-46). The wall stands where
# the curtains' fronts do less 8, and is thin, so its top is level with theirs on the screen; the seat
# comes 5 px out into the 16 px walkway (a figure there stands at the walkway's front). The crest's
# outline is read from the map's dump (local/tiles/map_1b.bin, tools/tiles/harvest.sh): it is the game's
# picture, so it isn't written here. Run this, then tiles.py header.
#   python tools/tiles/make_throne_1b.py
import os
import propmesh
from tiledump import Dump

KEYS = ["010 011 012 013 014 015 016 017", "020 021 022 023 024 025 026 027", "00c 00d 051 052 053 054 00e 00f",
        "01c 01d 061 062 063 064 01e 01f", "02c 02d 055 056 057 058 02e 02f", "03c 03d 065 066 067 068 03e 03f"]
WALL_H = 40                  # the curtains' height (diorama_scene.c upright_walls)
WALL_Z, BACK_Z = 40, 40      # the wall's front, the back's
SEAT, SEAT_FRONT = 6, 53     # the seat's height, its front (12 until round 23: whoever sat on it hid the crest)
LEDGE = 17                   # the pedestals' height
TOP = 52                     # the crest's top: over the wall, or the big slime on the seat hid it (39 until 12-23, round 23)
RED, BLACK = (3.5, 0.5), (0.5, 0.5)
tris = []


def crest():
    """the back's pixels in rows 2-9: not the plain wall that reaches down from the picture's top"""
    d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_1b.bin"))

    def colour(x, y):
        tx, ty = 6 + x // 8, y // 8                # (the throne's first tile is column 6)
        tile, attr = d.at(tx, ty)
        return d.pal_of(tx, ty)[d.tile_pixels(tile, (attr >> 3) & 1)[y % 8 * 8 + x % 8]]

    red, wall, todo = colour(3, 0), set(), [(3, 0)]
    while todo:
        x, y = todo.pop()
        if (x, y) in wall or not (0 <= x < 64 and 0 <= y < 10) or colour(x, y) != red: continue
        wall.add((x, y))
        todo += [(x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)]
    # (columns 0 and 63: the wall's own black edges)
    return {(x, y) for y in range(2, 10) for x in range(64) if (x, y) not in wall and (0 < x < 63 or y == 9)}


def front(x0, x1, y0, y1, z, u, v):
    """upright: the picture's columns from u on, its row v at the top"""
    propmesh.quad(tris, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)],
                  [(u, v + y1 - y0), (u + x1 - x0, v + y1 - y0), (u + x1 - x0, v), (u, v)], (0, 0, 1))


def plain(x0, x1, y0, y1, z, n, px):
    propmesh.quad(tris, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)], [px] * 4, (0, 0, n))


def top(x0, x1, y, z0, z1, u0, u1, v0, v1):
    propmesh.quad(tris, [(x0, y, z0), (x0, y, z1), (x1, y, z1), (x1, y, z0)], [(u0, v0), (u0, v1), (u1, v1), (u1, v0)], (0, 1, 0))


def side(x, y0, y1, z0, z1, n, px):
    propmesh.quad(tris, [(x, y0, z0), (x, y0, z1), (x, y1, z1), (x, y1, z0)], [px] * 4, (n, 0, 0))


def wall():
    plain(0, 64, 0, WALL_H, WALL_Z, 1, RED)
    plain(0, 64, 0, WALL_H, WALL_Z - 2, -1, RED)
    top(0, 64, WALL_H, WALL_Z - 2, WALL_Z, RED[0], RED[0], RED[1], RED[1])
    top(0, 64, 0.06, 0, WALL_Z - 2, BLACK[0], BLACK[0], BLACK[1], BLACK[1])     # (nothing behind it, as behind the curtains)
    # (the black line the picture has where the curtains end)
    for x in (0, 63): plain(x, x + 1, 0, WALL_H, WALL_Z + 0.05, 1, BLACK)


def back():
    """rows 2-30, 2 px deep, the cushion swelling out of it and the skull and the panels a pixel forward"""
    vox = {}
    outline = crest()
    for r in range(2, 31):
        for x in range(64):
            if r < 10 and (x, r) not in outline: continue
            n = 2
            round_ = ((x - 31.5) / 15.5) ** 2 + ((r - 22) / 8.8) ** 2
            if 14 <= r: n += sum(round_ < e for e in (0.95, 0.7, 0.4))
            if 7 <= r <= 13 and 21 <= x <= 42: n += 2 if 26 <= x <= 37 else 1
            if 13 <= r <= 28 and (2 <= x <= 13 or 50 <= x <= 61): n += 1
            # (the horns one pixel thick: from above, their outline's top hid them)
            for z in range(1 if r < 7 else 0, n): vox[x, 30 - r, BACK_Z + z] = (x, r)
    out = []
    propmesh.voxels(out, vox, bottom=True, back=(3, 0))
    # (29 rows from the seat to just under the wall's top)
    tris.extend([v[0], round(SEAT + v[1] * (TOP - SEAT) / 29, 3)] + v[2:] for v in out)
    plain(0, 64, 0, SEAT, BACK_Z + 2, 1, BLACK)


def seat():
    # (its front edge rounded: the top two rows a pixel back)
    z = SEAT_FRONT - 1
    top(15, 49, SEAT, BACK_Z + 2, z, 15, 49, 32, 35)
    front(15, 49, SEAT - 2, SEAT, z, 15, 35)
    top(15, 49, SEAT - 2, z, SEAT_FRONT, 15, 49, 36.5, 36.5)
    front(15, 49, 0, SEAT - 2, SEAT_FRONT, 15, 37)
    for x, n in ((15, -1), (49, 1)):
        side(x, 0, SEAT - 2, BACK_Z, SEAT_FRONT, n, RED)
        side(x, SEAT - 2, SEAT, BACK_Z, z, n, RED)


def pedestal(a):
    """a: its first column (16 wide)"""
    z = SEAT_FRONT - 4
    for x0, x1, y0, y1, zf, row in ((a + 1, a + 15, 0, 5, z, 42), (a + 1, a + 15, 5, 15, z - 1, 32), (a, a + 16, 15, LEDGE, z, 30)):
        front(x0, x1, y0, y1, zf, x0, row)
        for x, n in ((x0, -1), (x1, 1)): side(x, y0, y1, BACK_Z, zf, n, (a + 7.5, 42.5) if y0 != 5 else RED)
    top(a + 1, a + 15, 5, z - 1, z, a + 1, a + 15, 42.5, 42.5)
    top(a, a + 16, LEDGE, BACK_Z + 2, z, a, a + 16, 30.5, 30.5)


def main():
    wall()
    back()
    seat()
    pedestal(0)
    pedestal(48)
    # (lit as the curtains beside it, a room's upright wall)
    for v in tris: v[8] = propmesh.WALL
    propmesh.write("throne_1b", "30:17", KEYS, tris, "tools/tiles/make_throne_1b.py")


if __name__ == "__main__":
    main()
