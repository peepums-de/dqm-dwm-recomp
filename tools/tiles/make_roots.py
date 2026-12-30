# Writes tools/tiles/models/root_wall.dwm.json and root_throne.dwm.json: map 08 (tileset 29:1c), one picture of
# a hollow in the roots with a throne in it (12-22, round 19; it lay flat, the carpet a slot in it).
# The roots: an upright wall that bends round the hollow, its foot behind the throne in the middle and at
# the picture's bottom edge at the sides, the ribbed roots and carpet inside it the floor. The black round
# and between the roots is cut away (cut_background), nothing behind it. The throne: a sofa before it, 1 px
# cubes (throne, below). Only picture coordinates here. Run this, then tiles.py header.
#   python tools/tiles/make_roots.py
import math
import propmesh

OPEN = 10                    # diorama.h DIORAMA_PROP_OPEN
W, H = 128, 120              # the roots' picture: from the map's column 24, row 8
CX = 64.0                    # the hollow's middle
BACK = 56.0                  # its foot behind the throne
STRETCH = 1.25               # an upright row's height: seen from 56 degrees above, a row 1 high came out short
KEYS = """000 000 000 014 02e 00b 000 011 000 00b 000 000 000 000 000 000
000 000 000 006 007 008 009 00a 00e 00c 00d 00e 041 000 000 000
000 000 000 016 017 018 019 01a 01b 01c 01d 01e 051 000 00b 000
000 041 025 026 027 028 029 02a 02b 02c 02d 02e 010 00f 010 000
000 034 035 036 037 038 039 03a 03b 03c 03d 03e 03f 012 014 000
000 044 045 046 047 048 049 04a 04b 04c 04d 04e 04f 080 081 000
00b 054 055 056 057 058 059 05a 05b 05c 05d 05e 05f 090 091 000
010 064 065 066 067 068 --- --- --- --- 06d 06e 06f 050 014 000
011 074 075 076 077 078 --- --- --- --- 07d 07e 07f 060 061 000
011 084 085 086 087 088 --- --- --- --- 08d 08e 08f 071 002 000
052 084 065 096 097 098 099 --- --- 09c 09d 09e 09f 095 013 00b
000 095 07d 01f 02f 092 093 --- --- 082 083 08a 08b 003 052 010
000 030 031 062 063 06a 06b --- --- 092 093 09a 09b 0a0 0a1 011
000 040 041 072 073 07a 07b --- --- 06a 06b 032 033 070 004 005
000 000 020 021 022 023 024 --- --- 07a 053 042 043 015 001 000""".split("\n")


def foot(x):
    """how far down the picture the wall's foot is at column x"""
    t = min(1, max(0, (abs(x - CX) - 16) / 34))
    return BACK + (H - BACK) * t * t * (3 - 2 * t)


def top(x):
    """the picture row of the first tile with roots in column x"""
    return 8 * next(j for j, r in enumerate(KEYS) if r.split()[x // 8] != "000")


def mine(x, y):
    return KEYS[y // 8].split()[x // 8] != "---"


def roots():
    tris = []
    for x in range(W):
        a, b = foot(x), foot(x + 1)
        l = math.hypot(1, b - a)
        n = ((a - b) / l, 0, 1 / l)
        if x >= CX: n = (-abs(n[0]), 0, n[2])
        else: n = (abs(n[0]), 0, n[2])
        propmesh.quad(tris, [(x, 0, a), (x + 1, 0, b), (x + 1, (b - top(x)) * STRETCH, b), (x, (a - top(x)) * STRETCH, a)],
                      [(x, a), (x + 1, b), (x + 1, top(x)), (x, top(x))], n, OPEN)
    # the floor inside it, a strip a column (its back end under the wall)
    for x in range(W):
        y0 = math.floor(foot(x + 0.5))
        while y0 < H:
            if not mine(x, y0): y0 = (y0 // 8 + 1) * 8; continue
            y1 = y0
            while y1 < H and mine(x, y1): y1 += 1
            propmesh.quad(tris, [(x, 0, y0), (x, 0, y1), (x + 1, 0, y1), (x + 1, 0, y0)], [(x, y0), (x, y1), (x + 1, y1), (x + 1, y0)], (0, 1, 0))
            y0 = y1
    return tris


# the throne, 31 columns wide (the same from either side of column 15), and its outline's column to either side:
# a wide low sofa (12-22, outdoor round 3; squeezed into 8 px at its foot it was a slab, and with a deep seat
# as bright as its back a mattress). Its back is the picture's upper third, in the shade; the seat only as
# deep as who stands on it needs; the arms two rolls from the back to their scrolls; the sagging blue line is
# the seat's front edge, over the front, the legs and the step.
TOP = [5, 3, 2, 2, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3]     # its back's outline: the first row of each column
EDGE = [10, 10, 10, 10, 10, 11, 11, 11, 11, 11, 12, 12, 13, 13, 13, 13]     # the sagging line's first row
ARM = [13, 14, 15, 15, 15, 15, 15, 14, 13]                 # the rolls' rows, column by column
ROWS = 10                                                  # the seat's height in rows
LOW, TALL = 1.0, 2.0                                       # a row's height in front, and of the back's above the seat
SEAT = 10                                                  # the seat's height (ROWS * LOW)
BACK0, BACK1, FRONT = 11, 13, 20                           # its back, from here to here; the seat's front
SHADE = 13                                                 # diorama.h DIORAMA_PROP_SHADE
BLACK = (9, 16)
CREAM, LILAC, BLUE = (15, 9), (1, 7), (0, 7)


def throne():
    tris = []
    def put(vox, y0=0, scale=1.0, lit=propmesh.WALL):
        out = []
        propmesh.voxels(out, vox, lit=lit)
        tris.extend([v[0], round(y0 + v[1] * scale, 3)] + v[2:] for v in out)
    # (its back, rows 1 to 9; the black outline along its rear edge only: that is its outline seen from above.
    # The outline's column at each side is the roots' tile, a black one here)
    back = {}
    for x in range(-1, 32):
        c = min(x, 30 - x)
        for r in range(7 if c < 0 else TOP[c], 10):
            for z in range(BACK0, BACK1):
                back[x, 9 - r, z] = BLACK if c < 0 else (x, r if z == BACK0 else max(r, 6))
    put(back, SEAT, TALL, SHADE)
    front = {}
    for x in range(31):
        c = min(x, 30 - x)
        for y in range(ROWS):                               # the seat, the step a pixel further forward
            for z in range(BACK0, FRONT + (y < 3)): front[x, y, z] = (x, 23 - y) if z >= FRONT - 1 else CREAM if c >= 9 else BLUE
        if c >= 9:                                          # its front edge, sagging between the arms
            for y in range(ROWS, 24 - EDGE[c]): front[x, y, FRONT - 1] = (x, 23 - y)
            continue
        for y in range(ARM[c]):                             # an arm: its scroll in front, light on top, its sides in the shade
            for z in range(BACK1, FRONT + 2):
                front[x, y, z] = (x, 23 - y) if z == FRONT + 1 else CREAM if 2 <= c <= 6 else BLUE if y < ROWS + 1 else LILAC
    put(front, 0, LOW)
    propmesh.quad(tris, [(0, 0, 0), (0, 0, 24), (32, 0, 24), (32, 0, 0)], [(BLACK[0] + 0.5, BLACK[1] + 0.5)] * 4, (0, 1, 0))
    return tris


def main():
    propmesh.write("root_wall", "29:1c", KEYS, roots(), "tools/tiles/make_roots.py", ground="none", cut=True, tops=False)
    propmesh.write("root_throne", "29:1c", ["069 0a4 0a5 06c", "079 0a6 0a7 07c", "089 0a2 0a3 08c"], throne(), "tools/tiles/make_roots.py", ground="none", tops=SEAT)


if __name__ == "__main__":
    main()
