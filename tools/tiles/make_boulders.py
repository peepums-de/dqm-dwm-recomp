# Writes tools/tiles/models/boulder.dwm.json: map 33's six round boulders (tileset 26:12) as balls of 1 px
# cubes (12-22, round 19; they were boxes with the floor's corners on their lids). A ball looks the same
# round from anywhere, so from the game camera it has the drawn outline as it is: the picture is laid on along
# the camera's line of sight, a cube a pixel, and the back mirrors the front. Run this, then tiles.py header.
#   python tools/tiles/make_boulders.py
import math
import propmesh

PITCH = math.radians(56)     # the game camera (diorama_gl.c CAM_PITCH_DEG)
SIN, COS = math.sin(PITCH), math.cos(PITCH)
R = 8.0
CY = 7.0                     # its middle's height: a little of the ball is in the ground
# the first column of the boulder in each picture row (the same from the right); outside it is floor
FIRST = [5, 3, 2, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 2]


def main():
    cells = {(x, y, z) for x in range(16) for y in range(16) for z in range(16)
             if (x - 7.5) ** 2 + (y + 0.5 - CY) ** 2 + (z - 7.5) ** 2 <= R * R}
    def pixel(x, y, z):
        s = (z - 7.5) * SIN - (y + 0.5 - CY) * COS          # down the picture from its middle
        up = (z - 7.5) * COS + (y + 0.5 - CY) * SIN         # towards the camera
        if up < 0:                                          # its far side: the near one's pixel, mirrored
            z, y = z - 2 * up * COS, y - 2 * up * SIN
            s = (z - 7.5) * SIN - (y + 0.5 - CY) * COS
        r = min(15, max(0, math.floor(8 + s)))
        return min(15 - FIRST[r], max(FIRST[r], x)), r
    tris = []
    propmesh.voxels(tris, {c: pixel(*c) for c in cells}, lit=propmesh.FIGURE)
    propmesh.write("boulder", "26:12", ["01c 01d", "01e 01f"], tris, "tools/tiles/make_boulders.py", ground="plain")


if __name__ == "__main__":
    main()
