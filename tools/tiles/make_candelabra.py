# Writes tools/tiles/models/candelabrum.dwm.json: map 4f's four candelabra (tileset 24:03, tiles 058-05d) as
# solid stands of 1 px cubes: a round foot, a stem, an arm across it, three cups with a candle each, its
# flame bright in any light. As cards they were pale lines three pixels wide on stone of the same greys,
# and their drawn black outline was lost on its black joints (12-22, round 20). The outline is a shell
# round the stand (diorama.h DIORAMA_PROP_RIM). It casts no shadow: on this stone it came out as grey dashes. Every face shows a pixel of the picture.
# Run this, then tiles.py header.
#   python tools/tiles/make_candelabra.py
import propmesh

GLOW, NO_SHADOW = 2, 9                                    # diorama.h DIORAMA_PROP_*
CREAM, GREY, BLACK = (2, 12), (4, 15), (3, 12)            # pixels of the picture
CZ = 20                                                   # the foot's middle: the picture's row
CANDLES = (2, 8, 14)                                      # their columns, as drawn
ARM = 11                                                  # the arm's height


def disc(vox, x, y, r, px, z=CZ):
    for dx in range(-6, 7):
        for dz in range(-6, 7):
            if dx * dx + dz * dz <= r * r: vox[(x + dx, y, z + dz)] = px


def main():
    vox, fire = {}, {}
    # the foot in two steps, the stem with a knob on it
    disc(vox, 8, 0, 4.2, GREY)
    disc(vox, 8, 1, 2.3, CREAM)
    for y in range(2, ARM + 5): disc(vox, 8, y, 1.0, GREY)
    disc(vox, 8, 6, 1.5, CREAM)
    # the arm, turned up at its ends
    for x in range(CANDLES[0], CANDLES[2] + 1): vox[(x, ARM, CZ)] = vox[(x, ARM + 1, CZ)] = GREY
    for c in CANDLES:
        for y in range(ARM + 2, ARM + 5): vox[(c, y, CZ)] = GREY
        disc(vox, c, ARM + 5, 1.5, CREAM)                 # the cup
        for y in range(ARM + 6, ARM + 13): disc(vox, c, y, 1.0, GREY)
        vox[(c, ARM + 13, CZ)] = BLACK                    # the wick: it keeps the flame apart from the candle
        for y, r in ((14, 0), (15, 1.0), (16, 1.0), (17, 0), (18, 0)): disc(fire, c, ARM + y, r, CREAM)
    rim = {(x + a, y + b, z + c): BLACK for x, y, z in vox for a, b, c in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, 0, 1), (0, 0, -1))}
    tris, shell = [], []
    propmesh.voxels(tris, vox, lit=NO_SHADOW)
    propmesh.voxels(tris, fire, lit=GLOW)
    propmesh.voxels(shell, rim, bottom=True, lit=propmesh.RIM)
    for v in shell: v[1] = max(v[1], 0.1)                 # (its underside just over the floor)
    propmesh.write("candelabrum", "24:03", ["05c 05d", "058 059", "05a 05b"], tris + shell, "tools/tiles/make_candelabra.py")


if __name__ == "__main__":
    main()
