# Writes tools/tiles/models/throne.dwm.json: the castle's throne (map 00 and those sharing its screens,
# tileset 2a:00, 64 x 32) as the owner chose it (12-22, round 19): a solid bench, a back standing upright
# across it, cut to the wings' outline, and two pillars with round shafts. Its picture read as: rows 0-14
# the back, 15-19 the seat from above, 20-31 the bench's front, and at each side a pillar (capital rows
# 16-20, shaft 21-28, plinth 29-31). Run this, then tiles.py header.
#   python tools/tiles/make_throne.py
import math
import propmesh

KEYS = ["000 001 002 003 004 005 006 007", "010 011 012 013 014 015 016 017",
        "008 009 06c 06c 06c 06c 00b 055", "018 019 06d 06d 06d 06d 01b 056"]
# the back's outline, its left half (the right one mirrors it): "." clear, also the gaps under the wings
BACK = [".....###........##.........#####",
        "....########....###......#######",
        "...#################....########",
        "...#############################",
        "...#############################",
        "...#############################",
        "...#############################",
        "....#########.........##########",
        ".###############################",
        ".###############################",
        "..##############################",
        "..##############################",
        "..##############################",
        "....############################",
        "....############################"]
SEAT = 12                    # the seat's height
Z0, Z1, FRONT = 17, 20, 32   # the back's depth, the bench's front
RED, GOLD, BLACK = (30.5, 16.5), (8.5, 17.5), (8.5, 20.5)       # one pixel of each plain colour
SEG = 20
tris = []


def front(x0, x1, y0, y1, z, u, v):
    """upright, facing the camera: the picture's columns from u on, its row v at the top"""
    propmesh.quad(tris, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)],
                  [(u, v + y1 - y0), (u + x1 - x0, v + y1 - y0), (u + x1 - x0, v), (u, v)], (0, 0, 1))


def top(x0, x1, y, z0, z1, u0, v0, u1=None, v1=None):
    """level: a piece of the picture laid over it, or the one pixel (u0, v0)"""
    u1, v1 = u0 if u1 is None else u1, v0 if v1 is None else v1
    propmesh.quad(tris, [(x0, y, z0), (x0, y, z1), (x1, y, z1), (x1, y, z0)], [(u0, v0), (u0, v1), (u1, v1), (u1, v0)], (0, 1, 0))


def side(x, y0, y1, z0, z1, n, px):
    propmesh.quad(tris, [(x, y0, z0), (x, y0, z1), (x, y1, z1), (x, y1, z0)], [px] * 4, (n, 0, 0))


def behind(x0, x1, y0, y1, z, px):
    propmesh.quad(tris, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)], [px] * 4, (0, 0, -1))


def bench():
    front(14, 50, 0, SEAT, FRONT, 14, 20)
    top(14, 50, SEAT, Z1, FRONT, 14, 15, 50, 20)
    for x, n in ((14, -1), (50, 1)): side(x, 0, SEAT, FRONT - 4, FRONT, n, RED)
    # the low ends behind the pillars, and all of it on to the back's own back
    for x0, x1, out, n in ((2, 14, 2, -1), (50, 62, 62, 1)):
        top(x0, x1, SEAT, Z1, FRONT - 4, x0, 14, x1, 16)
        propmesh.quad(tris, [(x0, 0, FRONT - 4), (x1, 0, FRONT - 4), (x1, SEAT, FRONT - 4), (x0, SEAT, FRONT - 4)], [RED] * 4, (0, 0, 1))
        side(out, 0, SEAT, Z0, FRONT - 4, n, RED)
    behind(2, 62, 0, SEAT, Z0, RED)


def back():
    vox = {}
    for r, half in enumerate(BACK):
        for x, ch in enumerate(half + half[::-1]):
            if ch == "#":
                for z in range(Z0, Z1): vox[x, SEAT + 14 - r, z] = (x, r)
    propmesh.voxels(tris, vox, bottom=True, back=(30, 16))


def pillar(a, cap, mid):
    """a: its plinth's first column, cap: its capital's, mid: the shaft's middle"""
    out, n = (0, -1) if a < 32 else (1, 1)          # its outer side
    front(a, a + 13, 0, 3, FRONT, a, 29)
    top(a, a + 13, 3, FRONT - 10, FRONT, *GOLD)
    side(a + 13 * out, 0, 3, FRONT - 10, FRONT, n, RED)
    behind(a, a + 13, 0, 3, FRONT - 10, RED)
    # the shaft: its foot ring (row 28) half a pixel wider; each point the picture's pixel as far across
    for y0, y1, r, reach in ((3, 4, 5.5, 5.49), (4, 11, 5.0, 4.99)):
        for i in range(SEG):
            q = [(math.sin(t), math.cos(t)) for t in (2 * math.pi * i / SEG, 2 * math.pi * (i + 1) / SEG)]
            (s0, c0), (s1, c1) = q
            zc = FRONT - 6
            propmesh.quad(tris, [(mid + r * s0, y0, zc + r * c0), (mid + r * s1, y0, zc + r * c1), (mid + r * s1, y1, zc + r * c1), (mid + r * s0, y1, zc + r * c0)],
                          [(mid + reach * s0, 32 - y0), (mid + reach * s1, 32 - y0), (mid + reach * s1, 32 - y1), (mid + reach * s0, 32 - y1)],
                          [(s0, 0, c0), (s1, 0, c1), (s1, 0, c1), (s0, 0, c0)])
    # the capital: its top gold inside a black line, as its front is
    z0, z1 = FRONT - 9, FRONT - 1
    front(cap, cap + 12, 11, 16, z1, cap, 16)
    top(cap + 1, cap + 11, 16, z0 + 1, z1 - 1, *GOLD)
    top(cap, cap + 12, 16, z0, z0 + 1, *BLACK)
    top(cap, cap + 12, 16, z1 - 1, z1, *BLACK)
    top(cap, cap + 1, 16, z0 + 1, z1 - 1, *BLACK)
    top(cap + 11, cap + 12, 16, z0 + 1, z1 - 1, *BLACK)
    for x, m in ((cap, -1), (cap + 12, 1)): side(x, 11, 16, z0, z1, m, GOLD)
    behind(cap, cap + 12, 11, 16, z0, GOLD)


def main():
    bench()
    back()
    pillar(1, 2, 8)
    pillar(50, 50, 56)
    top(0, 64, 0.06, 0, FRONT, *GOLD)     # the dais's gold floor round it
    # (lit as the curtain behind it, a room's upright wall: in that wall's shade its white went grey, its gold brown)
    for v in tris: v[8] = propmesh.WALL
    propmesh.write("throne", "2a:00", KEYS, tris, "tools/tiles/make_throne.py", tops=SEAT)   # (raised straight up onto it: slid up the picture, the King sat on its back; 12-23, round 23)


if __name__ == "__main__":
    main()
