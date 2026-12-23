# Writes four small props of 1 px cubes to tools/tiles/models (12-22, round 20): stairs_00 and stairs_03, the
# flight of steps up in maps 00 and 03 (drawn climbing to the right, light treads and dark sides: it lay on
# the floor); slot_36, the casino's slot machine (its orange top, its front, the lever with its knob beside
# it: a box had the lever flat on its lid); altar_51 (its candles stood nowhere: drawn on the cloth). Every
# cube shows a pixel of the thing's own picture. Run this, then tiles.py header.
#   python tools/tiles/make_furniture.py
import propmesh


def write(name, tileset, keys, vox):
    tris = []
    propmesh.voxels(tris, vox, lit=propmesh.WALL)
    propmesh.write(name, tileset, keys, tris, "tools/tiles/make_furniture.py")


def stairs():
    LIGHT, DARK, BLACK = (10, 3), (10, 11), (9, 3)      # a pixel of each colour (the two pictures are alike)
    STEP, Z0, Z1 = [(1, 6, 4), (6, 11, 8), (11, 15, 12)], 2, 10      # first and last column, height; its depth (in front of it a figure on it is whole)
    vox = {}
    for a, b, h in STEP:
        for x in range(a, b):
            for y in range(h):
                for z in range(Z0, Z1):
                    if y == h - 1: p = BLACK if x == a or z in (Z0, Z1 - 1) or x == 14 else LIGHT
                    else: p = BLACK if y == 0 or (z == Z1 - 1 and x in (a, 14)) else DARK
                    vox[x, y, z] = p
    return vox


def slot():
    vox = {}
    # the front: rows 6-15, columns 1-12; its top the orange panel in its black line
    for x in range(1, 13):
        for z in range(7, 15):
            for y in range(10): vox[x, y, z] = (x, 15 - y)
            vox[x, 9, z] = (1, 1) if z == 7 or x in (1, 12) else (6, 3) if z < 14 else (x, 0)
    # the lever at its side: its stem, and the knob over the top
    for r in range(1, 13):
        for x in (13, 14, 15) if r in (2, 3) else (13, 14):
            # (the knob white all over, as its middle is drawn, a black line on its far side)
            for z in (10, 11, 12) if r < 5 else (11,): vox[x, 15 - r, z] = (x, r) if r > 3 or x == 15 else (14, 2)
    return vox


def altar():
    RED, BLACK, WHITE = (12, 3), (12, 0), (5, 3)
    vox = {}
    for x in range(0, 32):
        for z in range(3, 16):
            for y in range(8):
                # (its corners rounded as drawn: the picture's corner pixels are the floor)
                if x in (0, 31) and (z == 3 or y == 0): continue
                vox[x, y, z] = (x, 15 - y)
            if (x, 7, z) in vox: vox[x, 7, z] = BLACK if z == 3 or x in (0, 31) else RED
    for c in (5, 26):
        for x in range(c - 1, c + 3):
            for z in range(7, 11): vox[x, 8, z] = BLACK
        for x in (c, c + 1):
            for z in (8, 9):
                for y in range(9, 14): vox[x, y, z] = WHITE
        vox[c, 14, 8] = BLACK
    return vox


write("stairs_00", "2a:00", ["078 079", "07a 07b"], stairs())
write("stairs_03", "2a:21", ["03e 03f", "03c 03d"], stairs())
write("slot_36", "26:1b", ["00c 00d", "00e 00f"], slot())
write("altar_51", "26:02", ["000 001 001 002", "010 011 011 012"], altar())
