# Writes tools/tiles/models/arena_5d.dwm.json and arena_52.dwm.json (12-23, round 23): the tournament's arena
# (map 5d, tileset 23:13) and the coliseum (map 52, tileset 26:04), each one prop as big as its screen. What
# the player walks on stays the map's own floor, at height 0 (keys "---"); all round it is the mesh.
#
# 5d: the stage is a platform; its teal bands at the sides are steps down, its back a drop. Behind it three
# tiers of seats, each higher and further back, beside it one row; before it a row of round logs on end, level
# with the stage, and between them its yellow and cream steps down to the front.
# 52: a pit of sand. Its back wall with the arched gate stands upright, the side walls have the same bricks
# down to the sand, the front wall (drawn from above, its face cut off by the screen) stands where the
# picture has its top: a point at height y on row z shows at row z - y. Behind each side wall two tiers.
# The spectators: every 16 x 16 block of theirs (keys "***": whoever sits there, or nobody) is one upright
# sheet on its tier. diorama_scene.c crowd_colours cuts them to their outlines, frame by frame, and gives the
# tiers their pattern (DIORAMA_PROP_CLOTH). Only picture coordinates here. Run this, then tiles.py header.
# TIERED (or --tiers / --flat): 5d's stands as steps one can see: each row higher, a light edge along its step
# with room before the feet, a calmer pattern and a soft shade behind the heads. Rows 16-47 of a crowd's
# picture are that pattern (crowd_colours); everything else reads the seats' own in its other rows.
#   python tools/tiles/make_arena.py
import math, sys
import propmesh
from propmesh import quad, FIGURE, WALL

CLOTH, NO_SHADOW, LOW, OPEN, GROUND = 14, 9, 12, 10, 15      # diorama.h DIORAMA_PROP_*
TALL = 1.5                    # an upright row's height: seen from 56 degrees above, a row 1 high came out short
W, H = 160, 128
TIERED = True
if "--tiers" in sys.argv: TIERED = True
if "--flat" in sys.argv: TIERED = False
TREAD, RISER = 16, 32         # the rows (of the picture) where crowd_colours puts a step's top, from its edge back, and its front, from its edge down


def cuts(a, b, step=16):
    """a..b in pieces that end on multiples of step (the ground's chunks: it breaks up when a battle starts)"""
    p = [a] + [k * step for k in range(math.floor(a / step) + 1, math.ceil(b / step))] + [b]
    return list(zip(p, p[1:]))


def flat(tris, x0, x1, z0, z1, y, uv, lit=0):
    """a level face; uv(x, z): the picture's pixel there"""
    for a, b in cuts(x0, x1):
        for c, d in cuts(z0, z1):
            quad(tris, [(a, y, c), (a, y, d), (b, y, d), (b, y, c)], [uv(a, c), uv(a, d), uv(b, d), uv(b, c)], (0, 1, 0), lit)


def front(tris, x0, x1, y0, y1, z, uv, lit=0):
    """an upright face looking to the camera; uv(x, up from y0)"""
    for a, b in cuts(x0, x1):
        h = y1 - y0
        quad(tris, [(a, y0, z), (b, y0, z), (b, y1, z), (a, y1, z)], [uv(a, 0), uv(b, 0), uv(b, h), uv(a, h)], (0, 0, 1), lit)


def side(tris, x, y0, y1, z0, z1, n, uv, lit=0):
    """an upright face looking right (n 1) or left (-1); uv(z, up from y0)"""
    for a, b in cuts(z0, z1):
        h = y1 - y0
        quad(tris, [(x, y0, a), (x, y0, b), (x, y1, b), (x, y1, a)], [uv(a, 0), uv(b, 0), uv(b, h), uv(a, h)], (n, 0, 0), lit)


def person(tris, col, row, y, z, lit=FIGURE, tall=TALL):
    """the block at (col, row) of the picture (in blocks), its foot at z on the tier at height y"""
    u, v = col * 16, row * 16
    quad(tris, [(u, y, z), (u + 16, y, z), (u + 16, y + 16 * tall, z), (u, y + 16 * tall, z)],
         [(u, v + 16), (u + 16, v + 16), (u + 16, v), (u, v)], (0, 0, 1), lit)


def shade(tris, x, y, z):
    """the dark at someone's feet, falling away from the light: without it they were lost in their seats' pattern"""
    ring = [(x + 1 + 6.5 * math.cos(math.pi * k / 6), z + 0.5 + 1.8 * math.sin(math.pi * k / 6)) for k in range(12)]
    for k in range(1, 11, 2):
        p = [ring[0], ring[k + 2], ring[k + 1], ring[k]]
        quad(tris, [(min(max(a, x - 8), x + 8), y, b) for a, b in p], [(-1, -1)] * 4, (0, 1, 0), 0x7a282e)


def pixel(u, v):
    return lambda a, b: (u + 0.5, v + 0.5)


# ---- 5d ----
DEEP = 10                     # the stage's height: its lower back corners are drawn 10 rows under its edge
EDGE = 27                     # its left edge (the dark line; the right one is as far from the other side)
TIERS = [(-4, 47, 35), (6, 35, 23), (16, 23, 0)] if TIERED else [(-4, 47, 35), (4, 35, 23), (12, 23, 0)]     # each tier's height, its front edge and its back
FEET = 4 if TIERED else 2     # how far behind the edge its people stand
SHORT = 1.4 if TIERED else TALL
SIDE = [-4, -5.5, -7, -8.5]   # (tiered: the rows beside the stage go on down from there)
BENCH = 15                    # how wide the seats beside the stage are
LOGS = [8, 24, 40, 56, 104, 120, 136, 152]


def step(tris, x0, x1, z0, z1, y, low):
    """one of the stands' steps: its top and its front, in the picture made for them"""
    for back in range(0, math.ceil(z1 - z0), 16):      # (a deep one's far part: the pattern alone, again)
        a, b = max(z0, z1 - back - 16), z1 - back
        flat(tris, x0, x1, a, b, y, lambda x, z: (x, TREAD + b - z), CLOTH)
    front(tris, x0, x1, low, y, z1, lambda x, up: (x, RISER + (y - low - up)), CLOTH)


def stage():
    tris = []
    for right in (False, True):
        m = (lambda x: W - x) if right else (lambda x: x)
        n = 1 if right else -1
        # its edge, level with the floor, and the steps down (their fronts look away from the camera)
        for x0, x1, y in ((EDGE, 32, 0), (24, EDGE, -3), (20, 24, -6), (16, 20, -DEEP)):
            a, b = sorted((m(x0), m(x1)))
            flat(tris, a, b, 48, 112, y, lambda x, z: (x, 64 + (z - 48) * 0.75))
        for x, y0, y1 in ((EDGE, -3, 0), (24, -6, -3), (20, -DEEP, -6)):
            side(tris, m(x), y0, y1, 48, 112, n, pixel(m(x) - right, 80), WALL)
        # the row of seats beside it
        a, b = sorted((m(0), m(BENCH)))
        if TIERED:
            for j, y in enumerate(SIDE):
                z0, z1 = 47 + 16 * j + (j > 0), 64 + 16 * j if j < 3 else 120
                step(tris, a, b, z0, z1, y, SIDE[j + 1] if j < 3 else -DEEP)
                side(tris, m(BENCH), -DEEP, y, z0, z1, -n, lambda z, h: (z - 47, RISER + y + DEEP - h), CLOTH)
        else:
            flat(tris, a, b, 47, 113, TIERS[0][0], lambda x, z: (x, z - 1), CLOTH)
            side(tris, m(BENCH), -DEEP, TIERS[0][0], 47, 113, -n, lambda z, y: (z, 16 - y), CLOTH)
        # (the last one's shadow would lie on the logs)
        for j in range(3, 7): person(tris, 9 if right else 0, j, SIDE[j - 3] if TIERED else TIERS[0][0], j * 16 + (13 if TIERED else 15), NO_SHADOW if j == 6 or TIERED else FIGURE, SHORT)
        # its back: a match is seen from lower down, and they stood jagged against the dark
        if TIERED: side(tris, m(0), -DEEP, TIERS[0][0] + 20, 47, 104, -n, lambda z, y: (z, RISER + 15.9 - y * 15.9 / 26), CLOTH)
        else:
          for h0, h1, r in ((0, 8, 8), (8, 20, 16)):
              side(tris, m(0), TIERS[0][0] + h0, TIERS[0][0] + h1, 47, 104, -n, lambda z, y: (z, r - y), CLOTH)
        # both go on to the logs' backs
        if not TIERED:
            flat(tris, a, b, 113, 120, TIERS[0][0], lambda x, z: (x, z - 17), CLOTH)
            side(tris, m(BENCH), -DEEP, TIERS[0][0], 113, 120, -n, lambda z, y: (z - 16, 16 - y), CLOTH)
        for x0, x1, y in ((EDGE, 32, 0), (24, EDGE, -3), (20, 24, -6), (16, 20, -DEEP)):
            c, d = sorted((m(x0), m(x1)))
            flat(tris, c, d, 112, 120, y, lambda x, z: (x, 111.5))
    # the tiers behind it, up and away
    for t, (y, z1, z0) in enumerate(TIERS):
        low = TIERS[t - 1][0] if t else -DEEP
        if TIERED:
            step(tris, 0, W, z0, z1, y, low)
        else:
            for a, b in cuts(z0, z1): flat(tris, 0, W, a, b, y, lambda x, z: (x, z - a + a % 16), CLOTH)
            front(tris, 0, W, low, y, z1, lambda x, up: (x, y - low - up), CLOTH)
        for i in range(10): person(tris, i, 2 - t, y, z1 - FEET, NO_SHADOW if TIERED and t else FIGURE, SHORT)      # (stripes of light lay across the steps between their shadows)
    # the logs: round, on end; the cut face and its bark
    R, TOP, SEG = 8.0, 1.0, 20
    for cx in LOGS:
        for i in range(SEG):
            (s0, c0), (s1, c1) = [(math.sin(a), math.cos(a)) for a in (2 * math.pi * i / SEG, 2 * math.pi * (i + 1) / SEG)]
            at = lambda s: cx + min(7.49, max(-7.49, 8 * s))
            if c0 + c1 > 0:      # (its back stands against the stage)
                quad(tris, [(cx + R * s0, -DEEP, 120 + R * c0), (cx + R * s1, -DEEP, 120 + R * c1), (cx + R * s1, TOP, 120 + R * c1), (cx + R * s0, TOP, 120 + R * c0)],
                     [(at(s0), 127.49), (at(s1), 127.49), (at(s1), 120.01), (at(s0), 120.01)], [(s0, 0, c0), (s1, 0, c1), (s1, 0, c1), (s0, 0, c0)], WALL)
            face = lambda s, c: (at(s), 116 + 3.8 * c)
            quad(tris, [(cx, TOP, 120), (cx + R * s0, TOP, 120 + R * c0), (cx + R * s1, TOP, 120 + R * c1), (cx, TOP, 120)],
                 [face(0, 0), face(s0, c0), face(s1, c1), face(0, 0)], (0, 1, 0))
    # dark between them, down to the ground
    for x0, x1 in ((0, 64), (96, W)):
        flat(tris, max(x0, 32), min(x1, W - 32), 112, 120, 0, pixel(0, 112))       # (the stage's cream comes up between their backs, as drawn)
        front(tris, x0, x1, -DEEP, 0, 120, pixel(6, 112), WALL)
        flat(tris, x0, x1, 120, 131, -DEEP, pixel(6, 112))
    # the steps down between them, a yellow and a cream row each
    STEPS, run, drop = 4, 4, DEEP / 4
    for k in range(STEPS):
        z, y = 120 + k * run, -k * drop
        flat(tris, 64, 96, z, z + run, y, pixel(64, 121 + 2 * k))
        front(tris, 64, 96, y - drop, y, z + run, pixel(64, 122 + 2 * k if k < 3 else 120), WALL)
    for k in range(12): flat(tris, 64, 96, 136 + 4 * k, 140 + 4 * k, -DEEP, pixel(64, 121 + k % 2))      # (and on along the ground, seen in a match)
    for x, n in ((64, -1), (96, 1)):      # (the stage's sides before them, seen between the logs)
        side(tris, x, -DEEP, 0, 112, 120, n, pixel(6, 112), WALL)
    return tris


KEYS_5D = ["*** " * 20] * 6 + ["*** *** 006 007 " + "--- " * 12 + "004 005 *** ***", "*** *** 012 017 " + "--- " * 12 + "014 015 *** ***"] + \
          ["*** *** 013 017 " + "--- " * 12 + "014 016 *** ***"] * 6 + \
          ["002 003 000 003 002 003 002 003 " + "--- " * 4 + "002 003 002 003 002 001 002 003", "010 011 " * 4 + "065 " * 4 + "010 011 " * 4]

# ---- 52 ----
HIGH = 30                     # its walls: 24 rows
FOOT = 6                      # how high the walls' shadow is cast from
BACK = 20                     # the stands' backs
SIT = 1.2                     # its people's height (TALL: seen from lower down in a match they hid each other)
END = 148                     # the plane of the front wall's face
SEATS = [(16, 24, 14), (0, 34, 20)]      # each tier's left edge (its mirror on the right), height, and how far its people are down from their rows


def pit():
    tris = []
    front(tris, 48, 112, 0, HIGH, 32, lambda x, y: (x, 32 - y * 24 / HIGH), OPEN)
    # (the walls' own shadows lay grey over a third of the sand and cut whoever stood there in two: a low one at their feet)
    front(tris, 32, 128, 0, FOOT, 31.5, pixel(48, 20), LOW)
    flat(tris, 48, 112, 24, 32, HIGH, lambda x, z: (x, z - 24), LOW)
    # the sand goes on to the front wall's foot, under its top (GROUND: the ground's picture; its tiles are not the prop's)
    flat(tris, 48, 112, 112, END - 8, 0, lambda x, z: (x, z - 32), GROUND)
    # the front wall: its top, its face going on down in the wall's dark bricks
    flat(tris, 48, 112, END - 8, END, HIGH, lambda x, z: (x, 112 + z - (END - 8)), LOW)
    for x0, x1 in cuts(32, 128):
        for y0, y1, r1, r0 in ((0, 6, 22, 16), (6, 22, 32, 16)):
            quad(tris, [(x0, y0, END), (x1, y0, END), (x1, y1, END), (x0, y1, END)], [(48, r1), (64, r1), (64, r0), (48, r0)], (0, 0, 1), LOW)
        quad(tris, [(x0, 22, END), (x1, 22, END), (x1, HIGH, END), (x0, HIGH, END)], [(x0, 128), (x1, 128), (x1, 120), (x0, 120)], (0, 0, 1), LOW)
    for right in (False, True):
        m = (lambda x: W - x) if right else (lambda x: x)
        n = -1 if right else 1
        a, b = sorted((m(32), m(48)))
        for z0, z1 in [(z, min(z + 8, END - 8)) for z in range(24, END - 8, 8)] + [(END - 8, END)]:
            r = 0 if z0 == 24 else 112 if z0 >= END - 8 else 16
            quad(tris, [(a, HIGH, z0), (a, HIGH, z1), (b, HIGH, z1), (b, HIGH, z0)], [(a, r), (a, r + z1 - z0), (b, r + z1 - z0), (b, r)], (0, 1, 0), LOW)
        # its face over the sand: the back wall's bricks (its top rows the back wall's own, dark under the coping), twice as
        # big, as those on its top: seen from the side at their own size they were a feathery pattern
        for z0, z1 in cuts(32, END - 8):
            u0 = 48 + z0 % 32 / 2; u1 = u0 + (z1 - z0) / 2
            for y0, y1, r1, r0 in ((0, 22, 32, 21), (22, HIGH, 16, 8)):
                quad(tris, [(m(48), y0, z0), (m(48), y0, z1), (m(48), y1, z1), (m(48), y1, z0)],
                     [(u0, r1), (u1, r1), (u1, r0), (u0, r0)], (n, 0, 0), OPEN)
        side(tris, m(47.5), 0, FOOT, 16, END - 8, n, pixel(48, 20), LOW)
        # the tiers and their people (high up beside the sand: their shadows would lie half across it)
        for t, (x, y, down) in enumerate(SEATS):
            a, b = sorted((m(x), m(x + 16)))
            for z0, z1 in cuts(down, END): flat(tris, a, b, z0, z1, y, lambda x, z: (x, z - z0 + z0 % 16), CLOTH)
            if t: side(tris, m(x + 16), SEATS[0][1], y, SEATS[0][2], END, n, lambda z, h: (a + h % 16, z % 16), CLOTH)
            front(tris, a, b, 0, y, END, lambda x, h: (x, 64 + y - h), CLOTH)
            for j in range(8):
                person(tris, min(a, b) // 16, j, y, 16 * j + 15 + down, NO_SHADOW, SIT)
                shade(tris, a + 8, y + 0.2, 16 * j + 15 + down)
            # the stands' backs, behind the first of them: heads stood jagged against the dark
            front(tris, a, b, y, y + BACK, down, lambda x, h: (x, 64 + BACK - h), CLOTH)
    return tris


KEYS_52 = ["*** *** *** *** 003 " + "004 " * 10 + "005 *** *** *** ***",
           "*** *** *** *** 016 018 014 014 000 001 009 00a 014 014 016 018 *** *** *** ***",
           "*** *** *** *** 016 018 006 006 019 02b 02b 01a 006 006 016 018 *** *** *** ***",
           "*** *** *** *** 016 018 006 006 012 02b 02b 002 006 006 016 018 *** *** *** ***"] + \
          ["*** *** *** *** 016 018 " + "--- " * 8 + "016 018 *** *** *** ***"] * 10 + \
          ["*** *** *** *** 016 017 " + "004 " * 8 + "017 018 *** *** *** ***", "*** *** *** *** 013 " + "014 " * 10 + "015 *** *** *** ***"]


def main():
    propmesh.write("arena_5d", "23:13", [k.strip() for k in KEYS_5D], stage(), "tools/tiles/make_arena.py", ground="none")
    propmesh.write("arena_52", "26:04", [k.strip() for k in KEYS_52], pit(), "tools/tiles/make_arena.py", ground="none", tops=False)


if __name__ == "__main__":
    main()
