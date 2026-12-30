# Writes the treasure chest (12-24): Dragon Quest's red one, our own model, shut and open, for Diorama, and the same chest as 16 x 16 pixel art for HD Enhanced.
#   python tools/tiles/make_chest.py      then tiles.py header
# tools/tiles/models/chest_*.dwm.json: chest_shut and chest_open stand where the game's treasure list has a
# box (diorama_scene.c floor_chests); one more for each tileset that has a chest among its tiles.
# src/diorama/chest_art.h: its colours (Game Boy Color ones, so a colour filter takes them too), the pictures
# and the tiles. No picture of any game is read: the shapes are the ones below.
import json, os

HERE = os.path.dirname(os.path.abspath(__file__))
MARK = 0x1000000      # a vertex colour that is a number of COLOURS (diorama_gl.c build_props)

# name: 5 bits each of red, green, blue: a red ramp and a gold one, and the dark
COLOURS = {
    "K": (4, 1, 2),      # the keyhole, the empty inside
    "r": (14, 1, 4),     # crimson, dark
    "R": (21, 2, 5),     # crimson
    "L": (27, 6, 9),     # crimson, lit: the lid's top
    "g": (15, 9, 2),     # gold, dark: the foot, the rivets, the edges
    "G": (25, 18, 5),    # gold
    "Y": (31, 29, 15),   # gold, pale
}
INDEX = {k: i for i, k in enumerate(COLOURS)}

# The drawing, a pixel a map pixel as everything else in the game has: 16 x 16, '.' clear. A barrel lid with gold end
# bands and two inner ones (their feet curled out at the rim), a palmette between them and a scroll each side; a pale
# line where lid and box meet (never a dark one: it read as half open); the lock in a pointed shield, a scroll each
# side of it. HD Enhanced shows it as it is; the solid below wears the same pixels.
SHUT_ART = """
.GrrGrrrrrrGrrG.
YLLLYLLLLLLYLLLY
GYYRGRRYYRRGRYYG
GRYRGYRYYRYGRYRG
gRYRGRYYYYRGRYRg
GYYRGRRYYRRGRYYG
GrrGGGrrrrGGGrrG
gGGGGGGGGGGGGGGg
YYYYYYYYYYYYYYYY
GrrrGrYKKYrGrrrG
gYYRGRYKKYRGRYYg
GYRRGRRYYRRGRRYG
GYYRGGRRRRGGRYYG
gRYRRGGRRGGRRYRg
GYYRRRGGGGRRRYYG
gggggggggggggggg"""
OPEN_ART = """
.GGGGGGGGGGGGGG.
GgKKKKKKKKKKKKgG
GgKKKKKKKKKKKKgG
GgKKKKKKKKKKKKgG
GgKKKKKKKKKKKKgG
GggggggggggggggG
YKKKKKKKKKKKKKKY
GKKKKKKKKKKKKKKG
""" + "\n".join(SHUT_ART.split()[8:])

# opened ones side by side (00's great hall): their outer columns the darker gold, or the two read as one wide one
EDGE = str.maketrans("gGY.", "Gggg")
PAIR_ART = "\n" + "\n".join((r[0].translate(EDGE) + (r[1:15] if not 1 <= i <= 5 else r[1:15].replace("g", "G")) + r[15].translate(EDGE)) if i < 15 else r
                            for i, r in enumerate(OPEN_ART.split()))

# Raised: the box's eight rows up its front, the lid's over its steps, each row about a pixel high on the screen
# (the camera looks down 56 degrees: a pixel up is 0.56 of one there, a pixel back 0.83).
X0, X1 = 0, 16        # columns
Z0, Z1 = 5, 13        # rows, back to front
TALL = 1.4            # a picture row up the front
BODY = 8 * TALL       # the box's height
# the lid's rows, from its rim up and back: how far each goes up, then how far back
STEPS = [(1.5, 0), (1, .5), (1, 1), (.5, 1), (.5, 1), (0, 1.5), (0, 1.5), (-1, 1.5)]
ROWS, LEAN = 1.45, .35   # the opened lid: a picture row's height, how far back it leans in one


def quad(t, p, c, n):
    v = [[*(round(k, 3) for k in q), -1, -1, *n, MARK | INDEX[c]] for q in p]
    t += [v[0], v[1], v[2], v[0], v[2], v[3]]


def runs(row):
    a = 0
    while a < len(row):
        e = a
        while e < len(row) and row[e] == row[a]: e += 1
        yield a, e, row[a]
        a = e


def front(t, row, y0, y1, z):
    for a, e, c in runs(row): quad(t, [(a, y0, z), (e, y0, z), (e, y1, z), (a, y1, z)], c, (0, 0, 1))


def top(t, row, y, z0, z1):
    for a, e, c in runs(row): quad(t, [(a, y, z0), (a, y, z1), (e, y, z1), (e, y, z0)], c, (0, 1, 0))


def side(t, y0, y1, z0, z1, c):
    for x, n in ((X0, -1), (X1, 1)): quad(t, [(x, y0, z0), (x, y0, z1), (x, y1, z1), (x, y1, z0)], c, (n, 0, 0))


def box(t, art, post="G"):
    for j, row in enumerate(art): front(t, row, BODY - (j + 1) * TALL, BODY - j * TALL, Z1)
    side(t, 0, TALL, Z0, Z1, "g")
    side(t, BODY - TALL, BODY, Z0, Z1, post)
    for a, b, c in ((Z0, Z0 + 1, post), (Z0 + 1, Z1 - 1, "R"), (Z1 - 1, Z1, post)): side(t, TALL, BODY - TALL, a, b, c)
    quad(t, [(X0, 0, Z0), (X1, 0, Z0), (X1, BODY, Z0), (X0, BODY, Z0)], "r", (0, 0, -1))


def shut():
    t = []
    box(t, SHUT_ART.split()[8:])
    y, z = BODY, Z1
    for (up, back), row in zip(STEPS, reversed(SHUT_ART.split()[:8])):
        row = row.replace(".", "G")
        if up > 0: front(t, row, y, y + up, z)
        y += up
        if back:
            top(t, row, y, z - back, z)
            side(t, BODY + 1.5, y - 1, z - back, z, "R")
            side(t, max(y - 1, BODY + 1.5), y, z - back, z, "G")
            z -= back
    side(t, BODY, BODY + 1.5, Z0, Z1, "G")
    quad(t, [(X0, BODY, Z0), (X1, BODY, Z0), (X1, y, Z0), (X0, y, Z0)], "r", (0, 0, -1))
    return t


def opened(art=OPEN_ART, post="G"):
    """post: its outer columns' gold"""
    t = []
    art = art.split()
    box(t, art[8:], post)
    rim = lambda c: (c if post == "G" else post) + c * 14 + (c if post == "G" else post)
    a, b, c, d = X0 + 1, X1 - 1, Z0 + 1, Z1 - 1
    top(t, rim("Y"), BODY, d, Z1)
    top(t, rim("G"), BODY, Z0, c)
    for x in (X0, b): quad(t, [(x, BODY, c), (x, BODY, d), (x + 1, BODY, d), (x + 1, BODY, c)], post, (0, 1, 0))
    # its inside: dark, a dark red edge along the back
    quad(t, [(a, 2, c), (a, 2, d), (b, 2, d), (b, 2, c)], "K", (0, 1, 0))
    # (the front wall's inner side: without it the sun came in at the top and out at the chest's foot)
    quad(t, [(X0, 0, d), (X1, 0, d), (X1, BODY, d), (X0, BODY, d)], "K", (0, 0, -1))
    for y0, y1, k in ((2, BODY - TALL, "K"), (BODY - TALL, BODY, "r")):
        quad(t, [(a, y0, c), (b, y0, c), (b, y1, c), (a, y1, c)], k, (0, 0, 1))
        for x, n in ((a, 1), (b, -1)): quad(t, [(x, y0, c), (x, y0, d), (x, y1, d), (x, y1, c)], k, (n, 0, 0))
    # the lid behind it, a picture row a step, leaning back
    for j, row in enumerate(reversed(art[:6])):
        row, y, z = row.replace(".", post), BODY + j * ROWS, Z0 + 1 - (j + 1) * LEAN
        front(t, row, y, y + ROWS, z)
        side(t, y, y + ROWS, z - 1, z, post)
        side(t, y, y + ROWS, Z0 - 2.5, z - 1, "R")
        top(t, rim("Y") if j == 5 else row, y + ROWS, z - (1.2 if j == 5 else LEAN), z)
    top(t, "r" * 16, BODY + 6 * ROWS, Z0 - 2.5, Z0 + 1 - 6 * LEAN - 1.2)
    quad(t, [(X0, BODY, Z0 - 2.5), (X1, BODY, Z0 - 2.5), (X1, BODY + 6 * ROWS, Z0 - 2.5), (X0, BODY + 6 * ROWS, Z0 - 2.5)], "r", (0, 0, -1))
    return t


# the tilesets with a chest among their tiles: its four, shut and open
TILES = [
    ("2a:00", ["00e 00f", "01e 01f"], ["00c 00d", "01e 01f"]),      # 00's great hall
    ("2a:14", ["00a 00b", "01a 01b"], None),                        # 02
    ("29:01", ["020 021", "022 023"], None),                        # 04 (none on it so far)
    ("30:02", ["017 018", "027 028"], None),                        # 0f
    ("26:1b", ["020 021", "022 023"], None),                        # 36
    ("23:03", ["000 001", "010 011"], None),                        # 39
    ("24:12", ["01c 01d", "01e 01f"], None),                        # 60, 65-67
    ("26:00", ["00e 00f", "01e 01f"], ["000 010", "01e 01f"]),      # 50, 5f
    ("26:06", ["030 031", "034 035"], ["032 033", "034 035"]),      # 5a
    ("26:08", ["030 031", "034 035"], ["032 033", "034 035"]),      # 5b
    ("26:0a", ["030 031", "034 035"], ["032 033", "034 035"]),      # 5c
    ("26:0c", None, ["01a 01b", "01c 01d"]),                        # 30
]


def write(name, tileset, keys, tris):
    p = {"format": "dwm-prop", "version": 1, "name": name, "source": "tools/tiles/make_chest.py", "tileset": tileset,
         "anchor": keys[0].split()[0], "w": 2, "h": 2, "ground": "plain", "cut": False, "tops": False,
         "triangles": len(tris) // 3, "keys": keys, "verts": tris}
    if tileset == "00:00": p["id"] = True
    with open(os.path.join(HERE, "models", name + ".dwm.json"), "w") as f: json.dump(p, f)


def main():
    a, b, c = shut(), opened(), opened(PAIR_ART, "g")
    write("chest_shut", "00:00", ["000 000", "000 000"], a)
    write("chest_open", "00:00", ["000 000", "000 000"], b)
    rows = []
    for ts, s, o in TILES:
        pair = ts == "2a:00"
        for keys, tris, what in ((s, a, "shut"), (o, c if pair else b, "open")):
            if not keys: continue
            write("chest_%s_%s" % (ts.replace(":", ""), what), ts, keys, tris)
            k = " ".join(keys).split()
            rows.append("  {0x%s, 0x%s, {%s}, %d}," % (*ts.split(":"), ", ".join("0x" + t for t in k), 0 if what == "shut" else 2 if pair else 1))
    out = ["// Written by tools/tiles/make_chest.py: the treasure chest's colours, its pictures (a colour's number + 1, 0", "// clear) shut, open, and open beside another; and the tiles a map's chest is drawn with.",
           "#ifndef DWM_CHEST_ART_H", "#define DWM_CHEST_ART_H", "#include <stdint.h>", "enum { CHEST_COLOURS = %d };" % len(COLOURS),
           "static const uint16_t chest_colour[CHEST_COLOURS] = {%s};   // %s" % (", ".join("0x%04x" % (r | g << 5 | b << 10) for r, g, b in COLOURS.values()), " ".join(COLOURS)),
           "static const uint8_t chest_art[3][16][16] = {"]
    for art in (SHUT_ART, OPEN_ART, PAIR_ART):
        lines = art.strip("\n").split("\n")
        assert len(lines) == 16 and all(len(r) == 16 for r in lines), [len(r) for r in lines]
        out.append("  {" + ",\n   ".join("{" + ", ".join(str(INDEX[c] + 1 if c != "." else 0) for c in r) + "}" for r in lines) + "},")
    out += ["};", "static const struct { uint8_t bank, entry; uint16_t key[4]; uint8_t open; } chest_tiles[] = {"] + rows + ["};", "#endif", ""]
    open(os.path.join(HERE, "../../src/diorama/chest_art.h"), "w", newline="\n").write("\n".join(out))
    print("shut %d triangles, open %d" % (len(a) // 3, len(b) // 3))


if __name__ == "__main__":
    main()
