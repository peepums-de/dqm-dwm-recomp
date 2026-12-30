# Writes tools/tiles/models/palace_45l.dwm.json and palace_45r.dwm.json: map 45 (tileset 24:09), a palace in the
# sky, all of it but its paved floor and the sky (12-23, round 23). The game draws it from the front and above, a
# point at height y on ground row z at row z - y, so what stands up is read from its foot row upwards:
#   behind the floor (foot row 48) a parapet, on it a row of columns; beside it, a pair of columns further
#   forward (foot row 64); at the sides (foot row 80) two storeys, columns that carry a beam with columns on it.
#   The floor's front edge is a lip and five narrow steps down, turning the corners with it; past the last step the
#   edge's moulding, and columns under it down into the clouds.
# Every column is round, turned from its own picture: a row's width is the ring's, a facet two columns of pixels.
# Each half of the map is a prop, the floor's tiles left open in its keys. Only picture coordinates and tile numbers
# here. Read from the map's dump (local/tiles/map_45.bin, harvest.sh). Run this, then tiles.py header.
#   python tools/tiles/make_palace.py
import math, os
import propmesh
from tiledump import Dump

WALL, FADE, LOW, GROUND, DEEP = 3, 11, 12, 15, 17        # diorama.h DIORAMA_PROP_*
FLOOR = 0x50
K = 1.2                      # an upright row's height: seen from 56 degrees above, a row 1 high came out short
OUT = 48                     # the floor and its steps go on past the picture's bottom edge
# a column's outline, half its width at each picture row: the shaft, the base's eight
# its capital is the picture's own six rows, pixel for pixel, two curls leaning out over the shaft: a block as deep as
# the shaft (turned round like the rest, all one saw from above was a plain disc), a row CK high,
# its front leaning back a little to the top (upright, one saw more of its lid than of its curls)
CK, CAPITAL_DEPTH, LEAN, BEND, FLARE = 2.1, 5.8, 0.3, 3.8, 0.28
SHAFT = 5
BASE = [6.5, 7.4, 8, 8, 8, 8, 7.4, 6.5]
LIP, STEPS, DEPTH, DROP = 4, 5, 16, 1.5      # the lip, the steps two rows each, the edge's depth in rows, a step's drop
FOOT = -STEPS * DROP                         # the last step's height
GREEN = 80                                   # the picture's row of the lip's plain green

d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_45.bin"))


class Half:
    """one half: its picture 80 x 128; m(x) mirrors the plan (not the picture) for the right one"""
    def __init__(self, right):
        self.right, self.tris = right, []
        # (a pair of tiles with a clean capital, one with a clean base, the bare shaft under the capital, in its picture)
        self.cap, self.base = (48, 64) if right else (0, 0)
        self.green = (79.5 if right else 0.5, GREEN + 0.5)

    def quad(self, p, uv, n, lit):
        if self.right:       # the plan is the left half's: mirrored, and the corners turned round again
            p = [(80 - x, y, z) for x, y, z in p][::-1]
            uv, n = uv[::-1], (-n[0], n[1], n[2])
        propmesh.quad(self.tris, p, uv, n, lit)

    def put(self, p, uv, n, lit):     # (in the picture's own direction)
        propmesh.quad(self.tris, p, uv, n, lit)

    def dot(self, u, r):
        """picture pixel (u, r)'s colour index in its palette: 0 the dark green, 1 cream, 2 the sky's teal, 3 black"""
        x = u + (80 if self.right else 0)
        t, a = d.at(x // 8, r // 8)
        return d.tile_pixels(t, a >> 3 & 1)[r % 8 * 8 + x % 8]

    def ring(self, cx, cz, r0, r1, y0, y1, u, v0, v1, lit, stone=False):
        """a band of a column: the picture's rows v0..v1 (from u, 16 wide) round it, its front half. stone: a facet a
        column of pixels, the sky the game shows between the flutes the stone's own green (it stands free)"""
        hw = min(r0, r1)
        n = max(4, int(round((r0 + r1) / 2)))
        cut = [math.pi * k / n for k in range(n + 1)]
        if stone: cut = [math.acos(-max(-1, min(1, q / hw))) for q in range(-int(hw), int(hw) + 1)]
        for a, b in zip(cut, cut[1:]):
            # (the picture's columns by how far across they are)
            ua, ub = (min(max(u + 8 - hw * math.cos(q), u + 0.6), u + 15.4) for q in (a, b))
            at = lambda r, q: (cx - r * math.cos(q), cz + r * math.sin(q))
            (xa, za), (xb, zb), (xc, zc), (xd, zd) = at(r0, a), at(r0, b), at(r1, b), at(r1, a)
            m = (a + b) / 2
            uv = [(ua, v1), (ub, v1), (ub, v0), (ua, v0)]
            if stone:
                c = int(u + 8 - hw * (math.cos(a) + math.cos(b)) / 2)
                uv = [self.green if self.dot(c, v0) == 2 else (c + 0.5, v0 + 0.5)] * 4
            self.put([(xa, y0, za), (xb, y0, zb), (xc, y1, zc), (xd, y1, zd)], uv, (-math.cos(m), 0, math.sin(m)), lit)

    def disc(self, cx, cz, r, y, at, lit):
        n = 8
        for k in range(n):
            a, b = math.pi * 2 * k / n, math.pi * 2 * (k + 1) / n
            m = (a + b) / 2
            self.put([(cx, y, cz), (cx + r * math.cos(b), y, cz + r * math.sin(b)), (cx + r * math.cos(m), y, cz + r * math.sin(m)), (cx + r * math.cos(a), y, cz + r * math.sin(a))][::1],
                     [at] * 4, (0, 1, 0), lit)

    def column(self, cx, cz, y0, y1, base=True, capital=True, lit=LOW):
        """from y0 to y1; cx in the plan (the left half's)"""
        if self.right: cx = 80 - cx
        c, b = self.cap, self.base
        y = y0
        if base:
            for r in range(7, -1, -1):
                lo = BASE[r]
                hi = BASE[max(r - 1, 0)]
                self.ring(cx, cz, lo, (lo + hi) / 2 if r else lo, y, y + K, b, 32 + r, 33 + r, lit)
                y += K
            self.disc(cx, cz, BASE[0], y, (b + 8.5, 33.5), lit)
        top = y1 - (6 * CK if capital else 0)
        self.ring(cx, cz, SHAFT, SHAFT, y, top, c, 8, 15, lit, True)
        if capital:
            self.capital(cx, cz, top, lit)

    def capital(self, cx, cz, y0, lit):
        u, top = self.cap, y0 + 6 * CK
        # its front bends round to the sides, the shaft's roundness (flat, it was a box)
        def front(x, y): return cz + CAPITAL_DEPTH - (y - y0) / CK * LEAN - BEND * (abs(x - 8) / 7) ** 2
        def tone(x, r, ends):
            c = self.dot(u + x, r)
            # (the sky between its leaves the stone's green; its outline the dark green: black it had blocks at its corners)
            if c == 2: return self.green
            if c == 3 and x in ends: return next((u + q + 0.5, 3.5) for q in range(16) if self.dot(u + q, 3) == 0)
            return u + x + 0.5, r + 0.5
        rows = []
        for r in range(6):
            own = [x for x in range(16) if self.dot(u + x, r) != 2]
            rows.append((own[0], own[-1] + 1))
        # its top row's sky between the leaves is open from front to back; it widens upwards (a drum with a lid, it was)
        full = lambda x, r: 0 <= r < 6 and rows[r][0] <= x < rows[r][1] and (r > 0 or self.dot(u + x, 0) != 2)
        def back(x): return cz - CAPITAL_DEPTH + 1.5 + BEND * (abs(x - 8) / 7) ** 2
        def wide(x, y): return cx + (x - 8) * (1 + FLARE * (y - y0) / (6 * CK))
        for r in range(6):
            lo, hi, ends = y0 + (5 - r) * CK, y0 + (6 - r) * CK, (rows[r][0], rows[r][1] - 1)
            for x in range(16):
                if not full(x, r): continue
                at = tone(x, r, ends)
                n = 2 * BEND * (x + 0.5 - 8) / 49
                k = math.sqrt(n * n + 1.15)
                self.put([(wide(q, y), y, front(q, y)) for q, y in ((x, lo), (x + 1, lo), (x + 1, hi), (x, hi))], [at] * 4, (n / k, 0.38 / k, 1 / k), lit)
                if not full(x, r - 1):
                    # what shows of its top: the plain stone inside a dark line
                    p = lambda q, z: (wide(q, hi), hi, z)
                    rim = 0.9
                    self.put([p(x, back(x)), p(x, front(x, hi) - rim), p(x + 1, front(x + 1, hi) - rim), p(x + 1, back(x + 1))], [at if x in ends else self.green] * 4, (0, 1, 0), lit)
                    self.put([p(x, front(x, hi) - rim), p(x, front(x, hi)), p(x + 1, front(x + 1, hi)), p(x + 1, front(x + 1, hi) - rim)], [at] * 4, (0, 1, 0), lit)
                for q, beside, n in ((x, x - 1, -1), (x + 1, x + 1, 1)):
                    if full(beside, r): continue
                    p = [(wide(q, y), y, z) for y, z in ((lo, back(q)), (lo, front(q, lo)), (hi, front(q, hi)), (hi, back(q)))]
                    self.put(p if n < 0 else p[::-1], [tone(x, r, ends)] * 4, (n, 0, 0), lit)

    def moulding(self, x0, x1, z0, z1, y, lit=LOW):
        """a beam 8 rows high from y up, its front at z1 the picture's moulding (its tiles 16 wide, the same everywhere), its top plain"""
        h, base, row = 8 * K, self.base, 40
        for x in range(x0, x1, 16):
            self.quad([(x, y, z1), (x + 16, y, z1), (x + 16, y + h, z1), (x, y + h, z1)],
                      [(base, row + 8), (base + 16, row + 8), (base + 16, row), (base, row)], (0, 0, 1), lit)
        z = z0
        while z < z1:        # its ends: the moulding going round
            e = min(z + 16, z1)
            self.quad([(x1, y, e), (x1, y, z), (x1, y + h, z), (x1, y + h, e)], [(base, row + 8), (base + e - z, row + 8), (base + e - z, row), (base, row)], (1, 0, 0), lit)
            z = e
        self.quad([(x0, y + h, z0), (x0, y + h, z1), (x1, y + h, z1), (x1, y + h, z0)], [self.green] * 4, (0, 1, 0), lit)
        self.quad([(x1, y, z0), (x0, y, z0), (x0, y + h, z0), (x1, y + h, z0)], [self.green] * 4, (0, 0, -1), lit)

    def edge(self):
        """the floor's front edge: from its side (row 80) round two corners to the picture's bottom"""
        # the edge itself in the plan, and how it moves out a row: down along the rows, to the side along the columns
        path = [(0, 80, 0, 1), (48, 80, -1, 1), (48, 96, -1, 1), (64, 96, -1, 1), (64, 128 + OUT, -1, 0)]
        at = lambda k, q: (path[k][0] + path[k][2] * q, path[k][1] + path[k][3] * q)
        # what the picture shows q rows out: along a row, and along a column
        row = lambda q: (0.5 if not self.right else 79.5, GREEN + q + 0.5)
        col = lambda q: ((63.5 - q) if not self.right else (16.5 + q), 120.5)
        def strip(q0, q1, y, q, sides=range(4)):
            for k in sides:
                (xa, za), (xb, zb), (xc, zc), (xd, zd) = at(k, q0), at(k, q1), at(k + 1, q1), at(k + 1, q0)
                self.quad([(xa, y, za), (xb, y, zb), (xc, y, zc), (xd, y, zd)], [(row if k % 2 == 0 else col)(q)] * 4, (0, 1, 0), 0)
        def riser(q0, y0, y1, q):
            for k in range(4):
                (xa, za), (xd, zd) = at(k, q0), at(k + 1, q0)
                self.quad([(xa, y0, za), (xd, y0, zd), (xd, y1, zd), (xa, y1, za)], [(row if k % 2 == 0 else col)(q)] * 4, (0, 0, 1) if k % 2 == 0 else (-1, 0, 0), WALL)
        for q in range(LIP): strip(q, q + 1, 0, q)
        # the floor between them goes on past the picture's bottom as they do (seen while a message is up: diorama.h talk)
        u = 0 if self.right else 64
        for z in range(128, 128 + OUT, 16):
            n = min(16, 128 + OUT - z)
            self.put([(u, 0, z), (u, 0, z + n), (u + 16, 0, z + n), (u + 16, 0, z)], [(u, 112), (u, 112 + n), (u + 16, 112 + n), (u + 16, 112)], (0, 1, 0), GROUND)
        for s in range(STEPS):
            q, y = LIP + 2 * s, -s * DROP
            riser(q, y - DROP, y, q)
            strip(q, q + 2, y - DROP, q + 1)
            # (to the side the risers face away from the middle: the picture's dark line lies on the step)
            strip(q, q + 0.8, y - DROP + 0.02, q, (1, 3))
        q = LIP + 2 * STEPS
        for r in (q, q + 1): strip(r, r + 1, FOOT, r)
        # past it the moulding's front, and columns under it
        h = 8 * K
        for x0, x1, z in ((0, 32, 96), (32, 48, 112)):
            self.moulding(x0, x1, z - 14, z, FOOT - h - 0.05, DEEP)
            for x in range(x0, x1, 16): self.column(x + 8, z - 8, -110, FOOT - h, False, False, DEEP)

    def build(self):
        h = 8 * K
        # behind the floor
        self.moulding(48, 80, 32, 48, 0)
        for x, rows in ((56, 40), (72, 32)): self.column(x, 39, h, h + rows * K)
        self.moulding(32, 48, 46, 64, 0)
        self.column(40, 55, h, h + 40 * K)
        # the sides, two storeys
        self.moulding(0, 32, 62, 80, 0)
        for x in (8, 24): self.column(x, 71, h, h + 24 * K, True, False)
        self.moulding(0, 32, 62, 80, h + 24 * K)
        for x in (8, 24): self.column(x, 71, 2 * h + 24 * K, 2 * h + 64 * K)
        # the row behind, up out of the clouds: seen over the nearer ones' capitals
        for x in (40, 72): self.column(x, 25, -80, 52, False, True, DEEP)
        self.edge()
        return self.tris


def main():
    for name, x0 in (("palace_45l", 0), ("palace_45r", 10)):
        keys = []
        for y in range(16):
            ks = []
            for x in range(10):
                t, a = d.at(x0 + x, y)
                k = (a >> 3 & 1) << 8 | t
                ks.append("---" if k >= FLOOR else "%03x" % k)
            keys.append(" ".join(ks))
        propmesh.write(name, "24:09", keys, Half(x0 > 0).build(), "tools/tiles/make_palace.py", ground="none", tops=False)


if __name__ == "__main__":
    main()
