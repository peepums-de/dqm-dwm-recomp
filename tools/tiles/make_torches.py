# Writes tools/tiles/models/torch.dwm.json: map 23's wall torches (tileset 2d:02, tiles 013-018, five
# of them) as a half-round bowl on the wall with a flame standing in it; the wall behind it
# in the fire's light (12-22, round 19: the owner's choice B). No studio model: run this, then
# tiles.py header.
#   python tools/tiles/make_torches.py
# The picture is 16 x 24, the front of the back wall: its row r is the wall at height 24 - r. Every face
# shows a pixel of the picture (no colours here). The flame's outline is the hand mask "torch" in
# tools/tiles/cutmasks/2d-02.txt ('*'), so its faces are whole rectangles.
import json, math, os

HERE = os.path.dirname(os.path.abspath(__file__))
WALL = 24.0        # the wall's front (z from the picture's top)
CX = 8.0           # the torch's middle
SEG = 14
FLAME, GLOW, FACE = 1, 2, 3        # diorama.h DIORAMA_PROP_*
WARM = (FACE, 6, 7, 8)             # a wall in a fire's light, by how much
# pixels of the picture: its black, red and orange (the embers')
BLACK, RED, ORANGE = (6, 21 - 8), (5, 22 - 8), (1, 21 - 8)
# the bowl: radius at each picture row from its rim (row 20, height 12) down
BOWL = [(20, 5.0), (21, 5.2), (22, 5.2), (23, 4.9), (24, 4.2), (25, 3.2), (26, 2.0), (27, 0.6)]


def quad(p, uv, n, kind):
    """two triangles: corners in order round it, each (x, y, z) and its pixel (u, v)"""
    out = []
    for k in (0, 1, 2, 0, 2, 3):
        # (the shader takes a face half a pixel in along its normal; given back here)
        out.append([round(a, 3) for a in p[k]] + [round(uv[k][0] + n[0] * 0.5, 3), round(uv[k][1] + n[2] * 0.5, 3)] +
                   [round(a, 3) for a in n] + [kind])
    return out


def glow_at(x, r):
    """how much of the fire's light column x, row r of the wall takes: 3 behind and just over the flame, 0
    the plain grey brick. Roughly round, its edge a pixel or so in and out"""
    dx, dy = x + 0.5 - CX, r + 0.5 - 15.5
    d = math.hypot(dx / 9.0, dy / (7.5 if dy < 0 else 6.5))
    d += 0.09 * math.sin(math.atan2(dy, dx) * 5 + 1.0) + 0.06 * math.sin(x * 2.3 + r * 1.7)
    return 3 if d < 0.52 else 2 if d < 0.76 else 1 if d < 1.0 else 0


def wall():
    """the wall behind it: plain bricks (the tile to the right's: the picture has the fire and the bowl's
    shadow there), in the fire's light round the flame. The game's own square of orange bricks (the
    first build) read as a second fire behind each bowl (12-22, round 19, the blind review)"""
    out, z = [], WALL + 0.12
    # (one whole face under the light's pieces: the game's picture showed through between them in specks)
    for x, x0, x1 in ((0, -0.3, 8), (8, 8, 16.3)):
        p = [(x0, 0, z - 0.06), (x1, 0, z - 0.06), (x1, 24, z - 0.06), (x0, 24, z - 0.06)]
        out += quad(p, [(16.1, 24), (23.9, 24), (23.9, 0), (16.1, 0)], (0, 0, 1), FACE)
    for r in range(8, 32):
        x = -4
        while x < 20:
            g, x1 = glow_at(x, r), x + 1
            while x1 < 20 and glow_at(x1, r) == g and x1 % 8: x1 += 1
            if g:
                # (a hair short of the next row and column: another tile's)
                u, v = 16 + x % 8, r - 8
                p = [(x, 31 - r, z), (x1, 31 - r, z), (x1, 32 - r, z), (x, 32 - r, z)]
                out += quad(p, [(u + 0.1, v + 0.9), (u + x1 - x - 0.1, v + 0.9), (u + x1 - x - 0.1, v + 0.1), (u + 0.1, v + 0.1)],
                            (0, 0, 1), WARM[g])
            x = x1
    return out


def bowl():
    out = []
    ang = [-math.pi / 2 + math.pi * i / SEG for i in range(SEG + 1)]
    at = lambda a, rad, r: (CX + rad * math.sin(a), 32.0 - r, WALL + rad * math.cos(a))
    for (r0, ra), (r1, rb) in zip(BOWL, BOWL[1:]):
        for a, b in zip(ang, ang[1:]):
            m = (a + b) / 2
            n = (math.sin(m) * 0.9, -0.43 if r0 > 21 else 0.0, math.cos(m) * 0.9)
            # each strip its column's pixel, seen from the front (row 24's grey is the wall between
            # the bracket's lines: the row under it)
            u = min(12.5, max(3.5, math.floor(CX + (ra + rb) / 2 * math.sin(m)) + 0.5))
            v = (25 if r0 == 24 else r0) - 8 + 0.5
            if r0 > 24: u = min(9.5, max(6.5, u))
            elif r0 == 24: u = min(10.5, max(5.5, u))
            elif r0 == 23: u = min(9.5, max(5.5, u))
            p = [at(a, rb, r1), at(b, rb, r1), at(b, ra, r0), at(a, ra, r0)]
            out += quad(p, [(u, v)] * 4, n, FACE)
    # its mouth: a dark rim, the embers glowing inside it
    for a, b in zip(ang, ang[1:]):
        for ra, rb, px, kind in ((0.0, 2.4, ORANGE, GLOW), (2.4, 4.3, RED, GLOW), (4.3, 5.0, BLACK, 0)):
            p = [at(a, rb, 20), at(b, rb, 20), at(b, ra, 20), at(a, ra, 20)]
            out += quad(p, [(px[0] + 0.5, px[1] + 0.5)] * 4, (0, 1, 0), kind)
    return out


def flame():
    """rows 8-19 (the mask has 12 on) standing in the bowl, half as tall again: the camera looks 56 degrees down
    and an upright flame came out half its drawn height. (A second one turned across it drew a line down
    each flame that is not straight ahead of the camera, which never turns.)"""
    z, top = WALL + 2.6, 12 + 12 * 1.5
    return quad([(0, 12, z), (16, 12, z), (16, top, z), (0, top, z)], [(0, 12), (16, 12), (16, 0), (0, 0)], (0, 0, 1), FLAME)


def main():
    verts = wall() + bowl() + flame()
    p = {"format": "dwm-prop", "version": 1, "name": "torch", "source": "tools/tiles/make_torches.py",
         "tileset": "2d:02", "anchor": "013", "w": 2, "h": 3, "ground": "wall", "cut": False,
         "keys": ["013 014", "015 016", "017 018"], "triangles": len(verts) // 3, "verts": verts}
    with open(os.path.join(HERE, "models", "torch.dwm.json"), "w") as f: json.dump(p, f)
    print("torch: %d triangles" % (len(verts) // 3))


if __name__ == "__main__":
    main()
