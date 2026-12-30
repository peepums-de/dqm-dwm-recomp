# Writes tools/tiles/models/bed_31.dwm.json and bed_1f.dwm.json: the canopy beds of maps 31 (tileset 26:0f)
# and 1f (2d:00), 32 x 32 pictures (12-22, round 20: stood up whole they were a slab with a bed painted on
# it). Read as: rows 0-7 the canopy's front, over the bed's head; the curtain under it; the bed itself lying
# out into the room, seen from above, and its last rows the bed's foot. Every face shows pixels of the
# picture (no colours here). Run this, then tiles.py header.
#   python tools/tiles/make_beds.py
import json, os

HERE = os.path.dirname(os.path.abspath(__file__))
BEDS = [("bed_31", "26:0f", ["030 031 032 033", "034 035 036 037", "038 039 03a 03b", "03c 03d 03e 03f"], (16.5, 4.5)),
        ("bed_1f", "2d:00", ["002 003 004 005", "012 013 014 015", "006 007 008 009", "016 017 018 019"], (16.5, 4.5))]
# 1f's stands 6 further out and as tall as the wall, which goes on behind it level with the curtains beside it
FORWARD = {"bed_1f": (18, 16, 22, 13, 21)}
WALL = 3                       # diorama.h DIORAMA_PROP_WALL: lit as a room's upright walls
BED, FOOT = 5, 31              # the bed's height, its foot's z
HEAD, CAN0, CAN1 = 12, 10, 16   # where its head is, the canopy's depth
UNDER, TOP = 11, 19            # the canopy's lower and upper edge
POST = 3                       # a post's width, the picture's outer columns


def quad(tris, p, uv, n):
    for k in (0, 1, 2, 0, 2, 3):   # (the shader takes a face half a pixel in along its normal; given back here)
        tris.append([p[k][0], p[k][1], p[k][2], round(uv[k][0] + n[0] * 0.5, 3), round(uv[k][1] + n[2] * 0.5, 3), n[0], n[1], n[2], WALL])


def front(t, x0, x1, y0, y1, z, r0, r1, n=1):
    """upright, columns x0..x1, picture rows r0 (at the top) to r1"""
    quad(t, [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)], [(x0, r1), (x1, r1), (x1, r0), (x0, r0)], (0, 0, n))


def top(t, x0, x1, y, z0, z1, r0, r1, at=None):
    """level, picture rows r0 (at the back) to r1, or one pixel"""
    quad(t, [(x0, y, z0), (x0, y, z1), (x1, y, z1), (x1, y, z0)], [at] * 4 if at else [(x0, r0), (x0, r1), (x1, r1), (x1, r0)], (0, 1, 0))


def side(t, x, y0, y1, z0, z1, n, r0, r1, u):
    """facing left or right: column u drawn back along it"""
    quad(t, [(x, y0, z0), (x, y0, z1), (x, y1, z1), (x, y1, z0)], [(u, r1), (u, r1), (u, r0), (u, r0)], (n, 0, 0))


def bed(cloth):
    t = []
    # the bed: its top the picture's rows from the pillow on, its foot the last ones
    top(t, 0, 32, BED, HEAD, FOOT, 13, 27)
    front(t, 0, 32, 0, BED, FOOT, 27, 31.5)
    for x, n, u in ((0, -1, 0.5), (32, 1, 31.5)): side(t, x, 0, BED, HEAD, FOOT, n, 27, 31.5, u)
    # the curtain behind its head
    front(t, 0, 32, 0, UNDER, HEAD, 7, 7 + UNDER)
    front(t, 0, 32, 0, TOP, CAN0, 3, 5, -1)
    for x, n, u in ((0, -1, 0.5), (32, 1, 31.5)): side(t, x, 0, UNDER, CAN0, HEAD, n, 8, 20, u)
    # its two posts and the canopy over its head
    for a, b in ((0, POST), (32 - POST, 32)):
        front(t, a, b, BED, UNDER, CAN1, 8, 8 + UNDER - BED)
        for x, n, u in ((a, -1, a + 0.5), (b, 1, b - 0.5)): side(t, x, BED, UNDER, CAN1 - POST, CAN1, n, 8, 8 + UNDER - BED, u)
    front(t, 0, 32, UNDER, TOP, CAN1, 0, TOP - UNDER)
    for x, n, u in ((0, -1, 0.5), (32, 1, 31.5)): side(t, x, UNDER, TOP, CAN0, CAN1, n, 0, TOP - UNDER, u)
    top(t, 1, 31, TOP, CAN0 + 1, CAN1 - 1, 0, 0, cloth)
    for x0, x1, z0, z1 in ((0, 32, CAN0, CAN0 + 1), (0, 32, CAN1 - 1, CAN1), (0, 1, CAN0 + 1, CAN1 - 1), (31, 32, CAN0 + 1, CAN1 - 1)):
        top(t, x0, x1, TOP, z0, z1, 0, 0, (16.5, 1.5))
    return t


for name, ts, keys, cloth in BEDS:
    HEAD, CAN0, CAN1, UNDER, TOP = FORWARD.get(name, (12, 10, 16, 11, 19))
    t = bed(cloth)
    p = {"format": "dwm-prop", "version": 1, "name": name, "source": "tools/tiles/make_beds.py", "tileset": ts, "anchor": keys[0].split()[0],
         "w": 4, "h": 4, "ground": "pave", "cut": False, "triangles": len(t) // 3, "keys": keys, "verts": t}
    with open(os.path.join(HERE, "models", name + ".dwm.json"), "w") as f: json.dump(p, f)
    print("%s: %d triangles" % (name, len(t) // 3))
