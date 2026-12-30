# Writes tools/tiles/models/village_*.dwm.json: map 3f's house and church (tileset 24:00) with pitched
# roofs as their tiles are drawn: the ridge from left to right, the slope 45 degrees, so every row of
# the picture stays where the game shows it (a point at height h on ground row z shows row z - h).
# The church's gable is a thin brick front standing up through its roof with the cross on its peak,
# and the church is cut at the map's edge as the picture is (a dark face there). The fires on them
# are glowing cards standing on what is under their bottom row (12-22, round 19: the owner's
# choice B). No studio model: run this, then tiles.py header.
#   python tools/tiles/make_roofs.py
# Coordinates here are the map's pixels and tiles; every face but the cut one shows the picture's
# pixels. The fires' and the cross's outlines are hand masks in tools/tiles/cutmasks/24-00.txt.
import json, math, os

HERE = os.path.dirname(os.path.abspath(__file__))
FLAME, FACE, FIGURE, LOW = 1, 3, 4, 12         # diorama.h DIORAMA_PROP_*
S = math.sqrt(0.5)
CUT = 0x2c0c06             # the church's cut face
# a fire on a roof leans back to face the camera (56 degrees down) as the fires on the ground do, upright it
# looked half as tall as they; before a wall it can't lean: taller instead
LEAN, TALL = {"up": 0.83, "back": 0.56}, {"up": 1.45}


class Prop:
    def __init__(self, name, x, y, keys):
        self.name, self.x, self.y, self.keys, self.verts = name, x, y, keys, []

    def tri(self, p, uv, n, kind):
        for (x, y, z), t in zip(p, uv):
            # (the shader takes a face half a pixel in along its normal; given back here)
            u, v = (t[0] - self.x + n[0] * 0.5, t[1] - self.y + n[2] * 0.5) if t else (-1, -1)
            self.verts.append([round(a, 3) for a in (x - self.x, y, z - self.y, u, v) + tuple(n)] + [kind])

    def face(self, poly, to3d, n, kind, src=None):
        """a flat face: poly in the plane's own pixels (convex), to3d(a, b) its place, src(col, row) the
        map tile its 8 x 8 cell shows (its own by default)"""
        xs, ys = [p[0] for p in poly], [p[1] for p in poly]
        for r in range(math.floor(min(ys) / 8), math.ceil(max(ys) / 8)):
            for c in range(math.floor(min(xs) / 8), math.ceil(max(xs) / 8)):
                q = poly
                for axis, lim, sign in ((0, c * 8, 1), (0, c * 8 + 8, -1), (1, r * 8, 1), (1, r * 8 + 8, -1)):
                    q = clip(q, axis, lim, sign)
                if len(q) < 3: continue
                tx, ty = src(c, r) if src else (c, r)
                # (short of the next tile, not always the one beside it here: a hairline of it showed)
                e = (lambda a: a) if kind == FLAME else lambda a: min(7.85, max(0.15, a))
                uv = [(tx * 8 + e(a - c * 8), ty * 8 + e(b - r * 8)) for a, b in q]
                p = [to3d(a, b) for a, b in q]
                for k in range(1, len(q) - 1): self.tri([p[0], p[k], p[k + 1]], [uv[0], uv[k], uv[k + 1]], n, kind)

    def rect(self, x0, y0, x1, y1, *a, **k):
        self.face([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], *a, **k)

    def pixel(self, poly3, uv, n, kind):
        """a face all of one pixel"""
        for k in range(1, len(poly3) - 1): self.tri([poly3[0], poly3[k], poly3[k + 1]], [(uv[0] + 0.5, uv[1] + 0.5)] * 3, n, kind)

    def card(self, x, y, z, foot, kind, up=1.0, back=0.0):
        """the 16 x 16 picture at (x, y) upright at row z, its foot at a height; up, back: how far a row
        of it goes up and back"""
        self.rect(x, y, x + 16, y + 16, lambda a, b: (a, foot + (y + 16 - b) * up, z - (y + 16 - b) * back), (0, 0, 1), kind)

    def write(self, tops):
        w, h = len(self.keys[0].split()), len(self.keys)
        p = {"format": "dwm-prop", "version": 1, "name": self.name, "source": "tools/tiles/make_roofs.py", "tileset": "24:00",
             "anchor": self.keys[0].split()[0], "w": w, "h": h, "ground": "pave", "cut": False, "tops": tops,
             "keys": self.keys, "triangles": len(self.verts) // 3, "verts": self.verts}
        with open(os.path.join(HERE, "models", self.name + ".dwm.json"), "w") as f: json.dump(p, f)
        print("%s: %d triangles" % (self.name, len(self.verts) // 3))


def clip(q, axis, lim, sign):
    out = []
    for a, b in zip(q, q[1:] + q[:1]):
        da, db = (a[axis] - lim) * sign, (b[axis] - lim) * sign
        if da >= 0: out.append(a)
        if da * db < 0:
            t = da / (da - db)
            out.append(tuple(a[k] + (b[k] - a[k]) * t for k in (0, 1)))
    # (a sliver of no width: none)
    ded = [p for i, p in enumerate(out) if max(abs(p[0] - out[i - 1][0]), abs(p[1] - out[i - 1][1])) > 1e-6]
    return ded if len(ded) > 2 else []


def building(p, x0, x1, front, back, wall, top, brick, body, joint, roof, facade=None):
    """walls and roof: columns x0..x1, ground rows back..front, the walls' height, the picture row of the
    ridge; brick: a tile of plain wall; body, joint: its orange and a dark red pixel; roof(c, r), facade(c, r): the map tile a cell shows"""
    eave = front - wall
    deep = (eave - top) / 2                # the slope's depth and rise
    ridge = front - deep
    p.rect(x0, eave, x1, front, lambda a, b: (a, front - b, front), (0, 0, 1), FACE, facade)
    p.rect(x0, top, x1, eave, lambda a, b: (a, wall + (eave - b) / 2, front - (eave - b) / 2), (0, S, S), FACE, roof)
    p.rect(x0, top, x1, eave, lambda a, b: (a, wall + (eave - b) / 2, back + (eave - b) / 2), (0, S, -S), 0, roof)
    p.rect(x0, 0, x1, wall, lambda a, b: (a, wall - b, back), (0, 0, -1), 0, lambda c, r: brick)
    end = [(back, 0), (front, 0), (front, wall), (ridge, wall + deep), (back, wall)]
    courses(p, end, x0, -1, body, joint)
    return end


def courses(p, end, x, side, body, joint):
    """an end wall, seen edge-on: the bricks' courses, a line of dark every four rows (their cream
    dashes ran together in stripes there)"""
    top = max(b for a, b in end)
    h = 0
    while h < top:
        for y0, y1, px in ((h, h + 1, joint), (h + 1, h + 4, body)):
            q = clip(clip(end, 1, y0, 1), 1, y1, -1)
            if len(q) > 2: p.pixel([(x, b, a) for a, b in q], px, (side, 0, 0), 0)
        h += 4


def house():
    p = Prop("village_house", 0, 0, [
        "050 --- --- 032 033 --- --- --- --- ---", "--- 038 039 034 035 032 033 038 039 ---", "000 03a 03b 001 001 001 001 03a 03b 002",
        "003 004 004 004 004 004 004 004 004 005", "003 004 004 004 004 038 039 004 004 005",
        "003 004 004 004 004 03a 03b 004 004 005", "006 007 007 007 007 007 007 007 007 008",
        "009 00a 00a 00a 00a 020 021 020 021 00b", "009 00a 024 025 00a 022 023 022 038 039",
        "00c 00d 026 027 00d 00d 00d 00d 03a 03b"])
    # (what a fire covers: the ridge, the shingles, the shutter, the wall's end)
    under = {(1, 2): (3, 2), (2, 2): (3, 2), (7, 2): (3, 2), (8, 2): (3, 2), (5, 4): (4, 4), (6, 4): (4, 4), (5, 5): (4, 5), (6, 5): (4, 5),
             (8, 8): (6, 8), (9, 8): (9, 7), (8, 9): (7, 9), (9, 9): (7, 9)}
    src = lambda c, r: under.get((c, r), (c, r))
    end = building(p, 0, 80, 80, 40, 24, 16, (1, 7), (8, 57), (2, 57), src, src)
    courses(p, end, 80, 1, (8, 57), (2, 57))
    # (the corner post goes on down behind the fire at its foot)
    p.rect(72, 72, 80, 80, lambda a, b: (a, 80 - b, 80.08), (0, 0, 1), FACE, lambda c, r: (9, 7))
    for x, y in ((8, 8), (56, 8), (40, 32)):
        d = (56 - (y + 16)) / 2
        p.card(x, y, 80 - d + 0.3, 24 + d, FLAME, **LEAN)
    p.card(64, 64, 81.5, 0, FLAME, **TALL)
    # the two trees behind it, whole (the roof covers their feet in the picture): the one to its right
    for x, y in ((24, 0), (40, 8)):
        # (leaning back to face the camera and lit as the trees on the ground are, cards: upright they were
        # half as tall as those and read as prints on the ground, 12-22, round 20)
        p.rect(80, 56, 96, 80, lambda a, b: (a - 80 + x, (80 - b) * 0.83, y + 24 - (80 - b) * 0.56), (0, 0, 1), FIGURE)
    # (its own shadow only as long as its walls': the whole roof's lay over the two trees beside it, one
    # dark smear, 12-22, round 20)
    for v in p.verts:
        if v[8] in (0, FACE): v[8] = LOW
    p.write(False)


def church():
    X0, X1, FRONT, WALL = 112, 160, 128, 44
    p = Prop("village_church", X0, 40, [
        "038 039 --- --- 010 011", "03a 03b 001 012 013 014", "003 004 004 016 017 018", "003 004 016 01a 01b 01c",
        "003 004 01a 01b 040 041", "006 007 02e 00a 042 043", "009 00a 028 029 00a 00a", "009 00a 038 039 00a 00a",
        "009 00a 03a 03b 00a 00a", "009 00a 00a 00a 024 025", "00c 00d 00d 00d 026 027"])
    # the roof behind the gable and the cross: the ridge, shingles and eave going on
    roof = lambda c, r: (16, 6) if r == 6 else (15, 10) if r == 10 and c > 14 else (15, 7) if c > 14 else (c, r)
    wall = lambda c, r: (15, r) if (c, r) in ((16, 12), (17, 12), (16, 13), (17, 13)) else (c, r)
    end = building(p, X0, X1, FRONT, 92, WALL, 48, (15, 11), (122, 87), (114, 86), roof, wall)
    # cut at the map's edge
    for k in range(1, len(end) - 1):
        for a, b in (end[0], end[k], end[k + 1]): p.verts.append([X1 - p.x, b, a - p.y, -1, -1, 1, 0, 0, CUT])
    # the gable: the front going on up inside its bargeboards, 3 deep, brick behind
    T = FRONT - 3
    gable = [(129, 84), (160, 84), (160, 65), (152, 57), (129, 80)]
    p.face(gable, lambda a, b: (a, FRONT - b, FRONT), (0, 0, 1), FACE)
    p.face(gable, lambda a, b: (a, FRONT - b, T), (0, 0, -1), 0, lambda c, r: (15, 11))
    H = lambda x, y, z: (x, FRONT - y, z)
    dark = (113, 80)                       # the eave's black
    p.pixel([H(129, 80, FRONT), H(152, 57, FRONT), H(152, 57, T), H(129, 80, T)], dark, (-S, S, 0), 0)
    p.pixel([H(152, 57, FRONT), H(160, 65, FRONT), H(160, 65, T), H(152, 57, T)], dark, (S, S, 0), 0)
    p.pixel([H(129, 84, FRONT), H(129, 80, FRONT), H(129, 80, T), H(129, 84, T)], dark, (-1, 0, 0), 0)
    for k in range(1, 4):                  # (its end at the map's edge)
        q = [(T, 84), (FRONT, 84), (FRONT, 65), (T, 65)]
        if k < 3:
            for z, y in (q[0], q[k], q[k + 1]): p.verts.append([X1 - p.x, FRONT - y, z - p.y, -1, -1, 1, 0, 0, CUT])
    # the cross on its peak, its stem down to the bricks
    # (taller than drawn: seen from above, upright, half its rows were lost and it lay on the slope behind it;
    # its arms stand over the ridge now, 12-22, round 21)
    p.card(144, 40, FRONT - 1.5, 71, FACE, up=1.7)
    p.pixel([(150, 68, FRONT - 1.5), (154, 68, FRONT - 1.5), (154, 72.5, FRONT - 1.5), (150, 72.5, FRONT - 1.5)], dark, (0, 0, 1), FACE)
    # the window's two lights going on down behind the fire to a sill
    for r in range(95, 108): p.face([(129, 95.2), (136, 95.2), (136, 95.8), (129, 95.8)], lambda a, b, r=r: (a, FRONT - (r + (b > 95.5)), FRONT + 0.08), (0, 0, 1), FACE)
    for r in range(95, 108): p.face([(136, 95.2), (142, 95.2), (142, 95.8), (136, 95.8)], lambda a, b, r=r: (a, FRONT - (r + (b > 95.5)), FRONT + 0.08), (0, 0, 1), FACE)
    p.pixel([H(129, 109, FRONT + 0.08), H(142, 109, FRONT + 0.08), H(142, 108, FRONT + 0.08), H(129, 108, FRONT + 0.08)], dark, (0, 0, 1), FACE)
    p.card(128, 96, FRONT + 1.5, 16, FLAME, **TALL)
    d = (84 - 56) / 2
    p.card(112, 40, FRONT - d + 0.3, WALL + d, FLAME, **LEAN)
    p.write(False)


if __name__ == "__main__":
    house()
    church()
