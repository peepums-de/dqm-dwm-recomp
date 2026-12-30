# Writes tools/tiles/models/egg*.dwm.json: map 3c's eggs (tileset 23:06) as pixel eggs, the owner's choice
# (12-22, round 19): discs of 1 px cubes. Seen from the game camera the egg has the outline the game draws
# it with, so it is taller than its picture (the camera looks well down on it): each disc is the widest that
# stays inside the drawn outline from there. The picture is laid on along the camera's line of sight; the
# back mirrors the front. The black outline is a shell round it that only shows past its edge (diorama.h
# DIORAMA_PROP_RIM), a pixel wide from anywhere: painted on, it was a wide black band seen from above.
# The ground is plain sand: the orange the game has under the eggs and down the pool's edge is only their
# palette's (it looked like bits of egg left on the floor; round 20).
# Run this, then tiles.py header.
#   python tools/tiles/make_eggs.py
import math
import propmesh

PITCH = math.radians(56)     # the game camera (diorama_gl.c CAM_PITCH_DEG)
SIN, COS = math.sin(PITCH), math.cos(PITCH)
# the egg inside its black outline, rows 1-13: half its width (made even about column 8)
HALF = [None, 1, 2, 3, 4, 4, 5, 5, 5, 5, 5, 4, 4, 3]
ROW = 0.98                   # a picture row on the screen (map pixels): the drawn egg's height for its width
FOOT = 2.5                   # how far below its middle the egg's lowest point shows
CX, CZ = 8, 9                # the middle cube of every disc
BLACK = (8, 0)
# the two kinds in the room: the plain one, and one at the water's edge (another left column)
# (and a hatched one, once the story has moved on: screen 0,0's versions 1 and 2; 12-23, round 23)
KEYS = {"egg": ["048 049", "058 059"], "egg_water": ["04c 04d", "05c 05d"]}


def row(y, dz):
    """the picture's row a cube shows (0 and 14: the outline)"""
    return math.floor((dz * SIN - (y + 0.5) * COS - FOOT) / ROW + 14)


def disc(y):
    """its cubes, the widest that stay inside the drawn egg"""
    best = []
    for n in range(6):
        cells = [(dx, dz) for dx in range(-n, n + 1) for dz in range(-n, n + 1) if dx * dx + dz * dz <= (n + 0.5) ** 2]
        if any(not 1 <= row(y, dz) <= 13 or abs(dx) > HALF[row(y, dz)] for dx, dz in cells): break
        best = cells
    return best


def egg():
    """the egg, {(x, y, z): (column, row)}, and its outline's shell"""
    cells, y = set(), 0
    while disc(y):
        cells |= {(CX + dx, y, CZ + dz) for dx, dz in disc(y)}
        y += 1
    def seen(x, y, z):
        """from the game camera"""
        return any(all((x, math.floor(y + fy + SIN * k / 4), math.floor(z + fz + COS * k / 4)) not in cells for k in range(100))
                   for fy, fz in ((1.01, 0.1), (1.01, 0.5), (1.01, 0.9), (0.1, 1.01), (0.5, 1.01), (0.9, 1.01)))
    vox = {(x, y, z): (x, row(y, z - CZ if seen(x, y, z) else abs(z - CZ))) for x, y, z in cells}
    rim = {(x + a, y + b, z + c): BLACK for x, y, z in cells for a, b, c in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, 0, 1), (0, 0, -1))}
    print("%d discs, top first: %s" % (y, " ".join(str(2 * max(dx for dx, dz in disc(k)) + 1) for k in reversed(range(y)))))
    return vox, rim


# the hatched shell: the egg cut along the camera's line of sight by its drawn broken edge (the row under the
# outline in columns 3-13), the picture laid on the same way: the dark opening is the drawing's. A hollow bowl
# showed a black hole in an orange ring from the game camera (two reviewers saw craters)
BROKEN = [6, 5, 6, 7, 7, 6, 4, 5, 6, 5, 6]


def shell_egg():
    """the hatched egg and its outline's shell, as egg() gives them"""
    vox, _ = egg()
    vox = {(x, y, z): at for (x, y, z), at in vox.items() if row(y, z - CZ) >= BROKEN[x - 3]}
    cells = set(vox)
    rim = {(x + a, y + b, z + c): (8, 14) for x, y, z in cells for a, b, c in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, 0, 1), (0, 0, -1))}
    return vox, rim


def main():
    tris, shell = [], []
    vox, rim = egg()
    propmesh.voxels(tris, vox, lit=propmesh.FIGURE)
    propmesh.voxels(shell, rim, bottom=True, lit=propmesh.RIM)
    for v in shell: v[1] = max(v[1], 0.1)      # (its underside just over the floor)
    tris += shell
    for name, keys in KEYS.items():
        # (the pool's bank there: the dark line at the water)
        edge = []
        if name == "egg_water": propmesh.quad(edge, [(0, 0.06, 0), (0, 0.06, 16), (1, 0.06, 16), (1, 0.06, 0)], [(8.5, 0.5)] * 4, (0, 1, 0))
        propmesh.write(name, "23:06", keys, tris + edge, "tools/tiles/make_eggs.py")
    tris, shell = [], []
    vox, rim = shell_egg()
    propmesh.voxels(tris, vox, lit=propmesh.FIGURE)
    propmesh.voxels(shell, rim, bottom=True, lit=propmesh.RIM)
    for v in shell: v[1] = max(v[1], 0.1)
    propmesh.write("egg_shell", "23:06", ["04a 04b", "05a 05b"], tris + shell, "tools/tiles/make_eggs.py")


if __name__ == "__main__":
    main()
