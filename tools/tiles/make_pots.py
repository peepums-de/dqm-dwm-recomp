# Writes tools/tiles/models/stall_pots.dwm.json (map 02's market stall, tileset 2a:14: five round pots on a
# mat) and jar.dwm.json (map 04's jar, 29:01): the same pot as discs of 1 px cubes (12-22, round 19; the
# stall was painted on the ground, the jar a flat card). The picture is laid on along the camera's line of
# sight; the back mirrors the front. Only picture coordinates here. Run this, then tiles.py header.
#   python tools/tiles/make_pots.py
import math
import propmesh

PITCH = math.radians(56)     # the game camera (diorama_gl.c CAM_PITCH_DEG)
SIN, COS = math.sin(PITCH), math.cos(PITCH)
# the drawn pot: the first column of each picture row (the same from the right); row 0 is ground
FIRST = [0, 5, 4, 3, 3, 2, 1, 1, 0, 0, 0, 1, 1, 2, 3, 5]
BODY, HALF = 7.6, 5.5        # the body's radius, half its height
RIM, HOLE = 4.7, 2.9
MIDDLE = 9.0                 # the picture row of the body's middle
BLACK = (7, 5)


def radius(y, tall, half):
    if y < tall: return BODY * math.sqrt(1 - ((y + 0.5 - tall / 2) / (half * tall / 10)) ** 2)
    return 4.0 if y == tall else RIM


def pot(tall=10, half=HALF, middle=MIDDLE, scale=1.0):
    """tall: its body's height (its neck, 1, and its rim, 2, over it); half: how full it is; middle, scale:
    the picture row of its middle and how fast the rows go down it, so that every row from its rim on shows"""
    cells = set()
    for y in range(tall + 3):
        r = radius(y, tall, half)
        for x in range(16):
            for z in range(16):
                d = math.hypot(x - 7.5, z - 7.5)
                if d <= r and not (y > tall and d < HOLE): cells.add((x, y, z))
    def seen(x, y, z):
        return any(all((x, math.floor(y + fy + SIN * k / 4), math.floor(z + fz + COS * k / 4)) not in cells for k in range(80))
                   for fy, fz in ((1.01, 0.1), (1.01, 0.5), (1.01, 0.9), (0.1, 1.01), (0.5, 1.01), (0.9, 1.01)))
    def pixel(x, y, z):
        if y == tall and math.hypot(x - 7.5, z - 7.5) < HOLE: return BLACK
        dz = z - 7.5
        if not seen(x, y, z): dz = abs(dz)
        r = min(15, max(1, math.floor(middle + dz * SIN - (y + 0.5 - tall / 2) * COS * scale)))
        # (behind its shoulder and rim: the outline's black, or specks of its colours showed past them)
        if y > tall // 2 and not seen(x, y, z): return FIRST[r], r
        return min(15 - FIRST[r], max(FIRST[r], x)), r
    return {c: pixel(*c) for c in cells}


def main():
    one = pot()
    tris = []
    propmesh.voxels(tris, one, lit=propmesh.FIGURE)
    propmesh.write("jar", "29:01", ["024 025", "026 027"], tris, "tools/tiles/make_pots.py", ground="plain")
    # (a fifth lower: one behind the other, the back row stood up too tall on the screen)
    one = pot(7, 5.8, 8.7, 1.2)
    # the stall: a pot in each of its blocks but the lower middle one, where the keeper stands; the mat there
    # goes on under the pots
    tris = []
    for bx, bz in ((0, 0), (16, 0), (32, 0), (0, 16), (32, 16)):
        for x in (0, 8):
            for z in (0, 8):
                propmesh.quad(tris, [(bx + x, 0.06, bz + z), (bx + x, 0.06, bz + z + 8), (bx + x + 8, 0.06, bz + z + 8), (bx + x + 8, 0.06, bz + z)],
                              [(16, 16), (16, 24), (24, 24), (24, 16)], (0, 1, 0))
        # (each its own picture: the light falls on all of them alike)
        propmesh.voxels(tris, {(x + bx, y, z + bz): (c + bx, r + bz) for (x, y, z), (c, r) in one.items()}, lit=propmesh.FIGURE)
    top, low = "008 009 008 009 008 009", "018 019 018 019 018 019"
    propmesh.write("stall_pots", "2a:14", [top, low, "008 009 057 057 008 009", "018 019 057 057 018 019"], tris, "tools/tiles/make_pots.py", ground="flat", tops=False)


if __name__ == "__main__":
    main()
