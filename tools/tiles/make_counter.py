# Writes tools/tiles/models/counter_02.dwm.json: the stall of map 02's screen 2,0 in its second version
# (tileset 2a:14), a long counter seen end on and two short ones at its right, the keeper between them (12-23,
# round 23). Each is a box 8 high whose top is the drawn top and whose front the drawn front, so nothing of
# the drawing is left on the ground behind it. Only picture coordinates here. Run this, then tiles.py header.
#   python tools/tiles/make_counter.py
import propmesh


def box(tris, x0, x1, r0, rf, r1, lit=propmesh.WALL):
    """a counter: its top the picture's rows r0-rf, its front rf-r1 (its foot at r1)"""
    h, z0 = r1 - rf, r0 + r1 - rf
    def q(c, uv, n): propmesh.quad(tris, c, uv, n, lit)
    q([(x0, h, z0), (x0, h, r1), (x1, h, r1), (x1, h, z0)], [(x0, r0), (x0, rf), (x1, rf), (x1, r0)], (0, 1, 0))
    q([(x0, 0, r1), (x1, 0, r1), (x1, h, r1), (x0, h, r1)], [(x0, r1), (x1, r1), (x1, rf), (x0, rf)], (0, 0, 1))
    # its sides: the front's edge column all the way back
    for y in range(h):
        r = r1 - y - 0.5
        for x, c, n in ((x0, x0 + 0.5, -1), (x1, x1 - 0.5, 1)):
            q([(x, y, z0), (x, y, r1), (x, y + 1, r1), (x, y + 1, z0)], [(c, r)] * 4, (n, 0, 0))
    q([(x0, 0, z0), (x1, 0, z0), (x1, h, z0), (x0, h, z0)], [(x0 + 3.5, r0 + 0.5)] * 4, (0, 0, -1))


tris = []
box(tris, 0, 16, 0, 40, 48)
box(tris, 16, 32, 0, 8, 16)
box(tris, 16, 32, 32, 40, 48)
propmesh.write("counter_02", "2a:14", ["00c 00d 00c 00d", "00e 00f 01c 01d", "00e 00f --- ---", "00e 00f --- ---", "00e 00f 00c 00d", "01c 01d 01c 01d"],
               tris, "tools/tiles/make_counter.py", tops=False)
