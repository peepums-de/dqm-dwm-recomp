# Writes tools/tiles/models/column_*.dwm.json and gargoyle_49.dwm.json: the great ribbed columns of maps 49
# (tileset 25:0b, 32 x 48 each) and 4d (25:0e, at its back corners, the terrace in front of half of each), and
# 49's horned heads over their torches (12-22, round 20). The columns' picture: ribs of 8 rows, light in front
# and dark at both edges (a round thing), each with a wide lip (its top row and the row above it) over a
# narrower shaft; they run up out of the picture into the dark. So: a column engaged in the wall, half an
# ellipse standing out of it, every rib a lip and a shaft, one flat side for each column of the picture so
# that its pixels stay whole, going on far over the wall and fading out (DIORAMA_PROP_FADE; cut off at the
# wall's height they ended under a black lid). Each side's keys differ in the tiles at its feet. Nobody
# stands on them: tops off, or their height would lift whoever walks by. Run this, then tiles.py header.
#   python tools/tiles/make_columns.py
import json, math, os
import propmesh

CX = 16
LIP, SHAFT = (16.0, 9.0), (15.0, 8.0)      # half its width, how far it stands out of its middle
BLACK = (0.5, 0.5)
FADE, GLOW, LOW = 11, 2, 12                      # diorama.h DIORAMA_PROP_*
# a rib's bands, from its top row down: rows from, to, radii
BANDS = [(0, 1, LIP), (1, 7, SHAFT), (7, 8, LIP)]


def arc(r, cz):
    """(x, z) at the edges of the picture's 32 columns fitted to its width, left to right over the front
    (all 32: the outer ones are the drawing's dark edges)"""
    return [(CX + (c - 16) * r[0] / 16, cz + r[1] * math.sqrt(1 - ((c - 16) / 16) ** 2)) for c in range(33)]


def column(cz, back, base, ribs, last):
    """cz: the ellipse's middle; back: where the wall beside it begins; base: its foot's height; last: the
    picture's lowest rib that shows no floor at its corners, by the row it starts at"""
    tris = []
    for rib in range(ribs):
        row, foot = last if rib == 0 else max(0, last - 8 * (rib - 1)), base + rib * 8
        for a, b, r in BANDS:
            y0, y1, e = foot + 8 - b, foot + 8 - a, arc(r, cz)
            for c, ((xa, za), (xb, zb)) in enumerate(zip(e, e[1:])):
                k = math.hypot(xb - xa, zb - za)
                propmesh.quad(tris, [(xa, y0, za), (xb, y0, zb), (xb, y1, zb), (xa, y1, za)],
                              [(c + 0.5, row + b), (c + 0.5, row + b), (c + 0.5, row + a), (c + 0.5, row + a)], ((za - zb) / k, 0, (xb - xa) / k))
            # its sides, back into the wall
            for x, n in ((e[0][0], -1), (e[-1][0], 1)):
                propmesh.quad(tris, [(x, y0, back), (x, y0, cz), (x, y1, cz), (x, y1, back)], [BLACK] * 4, (n, 0, 0))
        # (the lip's upper side, seen from the game's camera: its own row again, dark at its ends)
        a, b = arc(SHAFT, cz), arc(LIP, cz)
        for c in range(32):
            propmesh.quad(tris, [(x, foot + 1, z) for x, z in (a[c], b[c], b[c + 1], a[c + 1])], [(c + 0.5, row + 7.5)] * 4, (0, 1, 0))
    top, e = base + ribs * 8, arc(LIP, cz)
    for (xa, za), (xb, zb) in zip(e, e[1:]):
        propmesh.quad(tris, [(xa, top, back), (xa, top, za), (xb, top, zb), (xb, top, back)], [BLACK] * 4, (0, 1, 0))
    # (inside it, seen by the sun only: its shadow is of its lowest 40, closed at the top)
    for (xa, za), (xb, zb) in zip(e, e[1:]):
        propmesh.quad(tris, [(xa, 39.5, back), (xa, 39.5, za - 1), (xb, 39.5, zb - 1), (xb, 39.5, back)], [BLACK] * 4, (0, 1, 0))
    propmesh.quad(tris, [(32, base, back), (0, base, back), (0, top, back), (32, top, back)], [BLACK] * 4, (0, 0, -1))
    # nothing behind it, as behind the wall beside it
    if back > 0: propmesh.quad(tris, [(0, 0.06, 0), (0, 0.06, back), (32, 0.06, back), (32, 0.06, 0)], [BLACK] * 4, (0, 1, 0))
    for v in tris: v[8] = FADE
    return tris


def gargoyle():
    """a horned head on a block over a torch on its pedestal, 16 x 64, all of it upright at the pedestal's
    foot; the torch a little further back, its flame in no shade. (LOW: its whole height's shadow lay over
    half the room)"""
    tris, BACK, WALL_Z = [], 57, 40
    # (its stone goes on up into the dark as the columns beside it do, the plain rows over the head again: it ended in
    # a bare purple block; from 40 up it fades, its shadow the lowest 24; 12-23, round 23)
    for y in range(64, 96):
        row = 7 - (y - 64) % 8
        propmesh.quad(tris, [(0, y, 64), (16, y, 64), (16, y + 1, 64), (0, y + 1, 64)], [(0, row + 1), (16, row + 1), (16, row), (0, row)], (0, 0, 1), FADE)
        for x, u, n in ((0, 0.5, -1), (16, 15.5, 1)):
            propmesh.quad(tris, [(x, y, BACK), (x, y, 64), (x, y + 1, 64), (x, y + 1, BACK)], [(u, row + 0.5)] * 4, (n, 0, 0), FADE)
    for r0, r1, z, lit in ((0, 24, 64, FADE), (24, 32, 64, LOW), (32, 48, 62, GLOW), (48, 64, 64, LOW)):
        propmesh.quad(tris, [(0, 64 - r1, z), (16, 64 - r1, z), (16, 64 - r0, z), (0, 64 - r0, z)], [(0, r1), (16, r1), (16, r0), (0, r0)], (0, 0, 1), lit)
        for r in range(r0, r1):
            for x, u, n in ((0, 0.5, -1), (16, 15.5, 1)):
                propmesh.quad(tris, [(x, 63 - r, BACK), (x, 63 - r, z), (x, 64 - r, z), (x, 64 - r, BACK)], [(u, r + 0.5)] * 4, (n, 0, 0), FADE if r < 24 else LOW)
        if r0 in (0, 24): continue
        # (a block's top: its first row)
        propmesh.quad(tris, [(0, 64 - r0, BACK), (0, 64 - r0, z), (16, 64 - r0, z), (16, 64 - r0, BACK)], [(0, r0 + 0.5), (0, r0 + 0.5), (16, r0 + 0.5), (16, r0 + 0.5)], (0, 1, 0), LOW)
    # the dark wall it stands out of, to the column beside it (the sun shone through between them)
    for x, n in ((0, -1), (16, 1)):
        propmesh.quad(tris, [(x, 0, WALL_Z), (x, 0, BACK), (x, 39.5, BACK), (x, 39.5, WALL_Z)], [(0.5, 47.5)] * 4, (n, 0, 0), FADE)
    propmesh.quad(tris, [(0, 39.5, WALL_Z), (0, 39.5, BACK), (16, 39.5, BACK), (16, 39.5, WALL_Z)], [(0.5, 47.5)] * 4, (0, 1, 0), FADE)
    propmesh.quad(tris, [(16, 0, WALL_Z), (0, 0, WALL_Z), (0, 39.5, WALL_Z), (16, 39.5, WALL_Z)], [(0.5, 47.5)] * 4, (0, 0, -1), FADE)
    propmesh.quad(tris, [(0, 0.06, 0), (0, 0.06, WALL_Z), (16, 0.06, WALL_Z), (16, 0.06, 0)], [(0.5, 47.5)] * 4, (0, 1, 0), LOW)
    return tris


def write(name, tileset, keys, tris):
    propmesh.write(name, tileset, keys, tris, "tools/tiles/make_columns.py", tops=False)


def main():
    for side, foot in (("l", "010 011 012 013"), ("r", "030 011 012 020")):
        write("column_49" + side, "25:0b", ["000 001 002 003"] * 5 + [foot], column(44, 40, 0, 12, 32))
    write("gargoyle_49", "25:0b", ["026 027", "036 037", "028 029", "038 039", "02a 02b", "03a 03b", "02e 02f", "03e 03f"], gargoyle())
    # (4d's stand on the ground round the terraces, SUNK_H below them; diorama_scene.c sink_floor)
    col = column(6, 0, -6, 12, 0)
    write("column_4dl", "25:0e", ["000 001 002 003"] * 2 + ["000 001 --- ---", "000 007 --- ---", "000 007 --- ---", "016 017 --- ---"], col)
    write("column_4dr", "25:0e", ["000 001 002 003", "006 001 002 003", "--- --- 002 003", "--- --- 008 003", "--- --- 008 009", "--- --- 018 019"], col)


if __name__ == "__main__":
    main()
