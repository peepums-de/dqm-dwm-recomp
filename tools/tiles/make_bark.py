# Writes tools/tiles/models/bark_07a.dwm.json to bark_07d: map 07's hollow tree (tileset 29:12), its bark wall along the
# top of the whole map (448 x 80, in four props: one is 128 wide at most) as one mass (12-22, round 20; it stood as square crates of two heights
# with dark slits between them). Its foot is the drawn one: 32 rows down along the back, further where a
# lobe swells into the room, the outer corners rounded as a trunk's (always inside the drawn bark, so no
# walkable floor is lost). All of it is one height, the back wall's 32 drawn rows. The bark runs round the
# curve at its own scale, measured along it from each lobe's middle, and starts at the drawn foot's last
# dark pixel (the floor in the corners of the foot's tiles isn't bark). The two doorways are niches.
# The foot and the doors' arches are read from the map's dump (local/tiles/map_07.bin, harvest.sh): the
# game's picture isn't written here. Run this, then tiles.py header.
#   python tools/tiles/make_bark.py
import math, os
import propmesh
from tiledump import Dump

X0, X1, ROWS = 16, 464, 10   # the wall, in map pixels; its tile rows
PARTS = [16, 112, 240, 352, 464]     # where the four props meet (in the back wall)
BACK = 32                    # the back wall's foot
HEIGHT = 32
REAR, NICHE = 20, 22         # where the mass ends behind, and the doorways
R = 7.0                      # the corners' radius (the narrowest lobe is 16 wide)
INSET = 2                    # a lobe's sides stand this far in (its top's edge covered the door beside it)
BLACK = None                 # a black pixel of the prop's own picture
d = Dump(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../local/tiles/map_07.bin"))
tris, left = [], 0            # the prop being made, and its left edge


def key(tx, ty):
    tile, attr = d.at(tx, ty)
    return ((attr >> 3) & 1) << 8 | tile


def pixel(x, y):
    k = key(x // 8, y // 8)
    return d.pal_of(x // 8, y // 8)[d.tile_pixels(k & 255, k >> 8)[y % 8 * 8 + x % 8]]


def light(c): return (c & 31) * 3 + (c >> 5 & 31) * 6 + (c >> 10 & 31)


def bark(k): return k <= 0x1d            # (its tiles; the doors' are DOOR)
DOOR = (0x7e, 0x7f, 0x7c, 0x7d)


def quad(corners, uvs, n, lit=propmesh.WALL):
    propmesh.quad(tris, [(x - left, y, z) for x, y, z in corners], [(u - left, v) for u, v in uvs], n, lit)


def feet():
    """each column's foot row: the back wall's, or the drawn edge of its lobe"""
    dark = sorted({pixel(x, y) for x in range(X0, 48) for y in range(24)}, key=light)[:2]
    out = {}
    for x in range(X0, X1):
        ty = 0
        while ty < ROWS and bark(key(x // 8, ty)): ty += 1
        y = ty * 8
        if y <= BACK: out[x] = BACK; continue
        while pixel(x, y - 1) not in dark: y -= 1
        out[x] = y
    return out


def pieces(foot):
    """[first column, last + 1]: the lobes and the stretches of back wall between them"""
    cuts, out = [X0], []
    for x in range(X0 + 1, X1):
        # (a lobe ends where its foot turns up again: 4 rows at least in the first columns)
        if x in PARTS or x % 16 == 0 and (abs(foot[x] - foot[x - 1]) > 2 or foot[x] == foot[x - 1] != BACK and foot[x] < foot[x - 8]): cuts.append(x)
    cuts.append(X1)
    return list(zip(cuts, cuts[1:]))


def narrowed(ps, foot):
    """the pieces with where each stands (a, b) and the picture columns it shows (c, e), and the foot of that"""
    deep = [foot[(a + b) // 2] for a, b in ps]
    at = [a for a, _ in ps] + [X1]
    for i in range(1, len(ps)):
        if deep[i] > deep[i - 1] + 4: at[i] += INSET
        elif deep[i] < deep[i - 1] - 4: at[i] -= INSET
    out, line = [], {}
    for i, (c, e) in enumerate(ps):
        out.append((at[i], at[i + 1], c, e))
        for x in range(at[i], at[i + 1]): line[x] = foot[min(e - 1, max(c, x))]
    return out, line


def rounded(foot):
    """the foot with its outer corners rounded: as far as a disc of radius R kept inside the wall reaches.
    At x from the left (side -1) or the right (1): the foot jumps between two lobes"""
    STEP = 0.25
    f = lambda x: foot[min(X1 - 1, max(X0, math.floor(x)))]
    ds = [i * STEP for i in range(-int(R / STEP), int(R / STEP) + 1)]
    centre = {}
    def c(i):
        if i not in centre: centre[i] = min(f(i * STEP + q + (-1e-6 if q > 0 else 1e-6)) - math.sqrt(R * R - q * q) for q in ds)
        return centre[i]
    def at(x, side):
        x += side * 1e-6
        i0 = round(x / STEP)
        g = max(c(i) + math.sqrt(max(0, R * R - (x - i * STEP) ** 2)) for i in range(i0 - int(R / STEP), i0 + int(R / STEP) + 1) if abs(x - i * STEP) <= R)
        return max(BACK, min(g, f(x)))
    return at


def arch(x):
    """a doorway column's opening: its first row, None where the wall goes down to the floor"""
    y = BACK - 6
    if light(pixel(x, y)): return None
    while y > 16 and not light(pixel(x, y - 1)): y -= 1
    return y


def wall(ps, drawn, at):
    for a, b, first, last in ps:
        lobe = drawn[(first + last) // 2] > BACK
        # its line round the front: the side it shares with a shallower neighbour is its own
        line = [(x / 2, at(x / 2, 1 if x == 2 * a else -1)) for x in range(2 * a, 2 * b + 1)] if lobe else [(a, BACK), (b, BACK)]
        if a > X0 and at(a, -1) < line[0][1]: line.insert(0, (a, at(a, -1)))
        if b < X1 and at(b, 1) < line[-1][1]: line.append((b, at(b, 1)))
        length = [0.0]
        for p, q in zip(line, line[1:]): length.append(length[-1] + math.dist(p, q))
        # (measured from the lobe's middle column)
        mid = min(range(len(line)), key=lambda k: abs(line[k][0] - (a + b) / 2)) if lobe else 0
        base = line[mid][0] - length[mid]
        def point(s):
            k = 0
            while k < len(length) - 2 and s > length[k + 1]: k += 1
            t = (s - length[k]) / max(1e-9, length[k + 1] - length[k])
            return tuple(p + (q - p) * t for p, q in zip(line[k], line[k + 1]))
        # a strip for each pixel of bark
        s = 0.0
        while s < length[-1] - 1e-6:
            e = min(length[-1], math.floor(base + s + 1e-6) + 1 - base)
            u = math.floor(base + s + 1e-6)
            while lobe and not first <= u < last: u = 2 * first - 1 - u if u < first else 2 * last - 1 - u      # (its sides: the lobe's bark again, turned)
            p, q = point(s), point(e)
            l = math.dist(p, q)
            n = ((p[1] - q[1]) / l, 0, (q[0] - p[0]) / l) if l > 1e-6 else (0, 0, 1)
            lo, door = 0, arch(u) if key(u // 8, 2) in DOOR else None
            v1 = drawn[u] if lobe else BACK
            if door: lo = v1 - door
            if l > 1e-6:
                quad([(p[0], lo, p[1]), (q[0], lo, q[1]), (q[0], HEIGHT, q[1]), (p[0], HEIGHT, p[1])],
                     [(u + 0.5, v1 - lo), (u + 0.5, v1 - lo), (u + 0.5, v1 - HEIGHT), (u + 0.5, v1 - HEIGHT)], n)
            if door:
                quad([(u, 0, NICHE), (u + 1, 0, NICHE), (u + 1, lo, NICHE), (u, lo, NICHE)], [BLACK] * 4, (0, 0, 1))
                quad([(u, 0.05, NICHE), (u, 0.05, BACK), (u + 1, 0.05, BACK), (u + 1, 0.05, NICHE)],
                     [(u + 0.5, NICHE), (u + 0.5, BACK), (u + 0.5, BACK), (u + 0.5, NICHE)], (0, 1, 0), 0)
                for side, other in ((-1, u - 1), (1, u + 1)):       # (its jambs)
                    if arch(other) is None:
                        x = u if side < 0 else u + 1
                        quad([(x, 0, NICHE), (x, 0, BACK), (x, lo, BACK), (x, lo, NICHE)], [BLACK] * 4, (-side, 0, 0))
            s = e
        # its top: the rows over its front's, from the front edge back; past the picture's top the bark's
        # rows 4-15, which the game too has over its row 0 (the doors are in the next 16)
        for x in range(a, b):
            g0, g1 = (at(x, 1), at(x + 1, -1)) if lobe else (BACK, BACK)
            for z0, z1, w0, w1 in ((REAR, BACK, REAR - 16, 16), (BACK, None, 0, None)):
                za, zb = (g0, g1) if z1 is None else (z1, z1)
                if max(za, zb) - z0 < 0.01: continue
                quad([(x, HEIGHT, z0), (x, HEIGHT, za), (x + 1, HEIGHT, zb), (x + 1, HEIGHT, z0)],
                     [(x + 0.5, w0), (x + 0.5, za - BACK if z1 is None else w1), (x + 0.5, zb - BACK if z1 is None else w1), (x + 0.5, w0)], (0, 1, 0))
    a, b = ps[0][0], ps[-1][1]
    quad([(b, 0, REAR), (a, 0, REAR), (a, HEIGHT, REAR), (b, HEIGHT, REAR)], [BLACK] * 4, (0, 0, -1))
    # nothing behind it, as behind the other rooms' walls
    quad([(a, 0.06, 0), (a, 0.06, REAR), (b, 0.06, REAR), (b, 0.06, 0)], [BLACK] * 4, (0, 1, 0))


def main():
    global tris, left, BLACK
    drawn = feet()
    ps, foot = narrowed(pieces(drawn), drawn)
    at = rounded(foot)
    for name, a, b in zip("abcd", PARTS, PARTS[1:]):
        tris, left = [], a
        BLACK = next((x + 0.5, y + 0.5) for y in range(24) for x in range(a, b) if not light(pixel(x, y)))
        wall([p for p in ps if a <= p[0] < b], drawn, at)
        keys = [[key(x // 8, ty) for x in range(a, b, 8)] for ty in range(ROWS)]
        propmesh.write("bark_07" + name, "29:12", [" ".join("%03x" % k if bark(k) or k in DOOR else "---" for k in r) for r in keys],
                       tris, "tools/tiles/make_bark.py", ground="plain", tops=False)


if __name__ == "__main__":
    main()
