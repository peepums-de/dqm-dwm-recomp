# Writes tools/tiles/models/post_*.dwm.json: the farm's fence posts (tileset 29:01) as round posts,
# a cylinder in the middle of its 16 x 16 block. The cap shows the picture's cut face (the ellipse in
# its top rows), the sides its bark (the rows under it), each side point the picture's pixel at the
# same place across, so the black outline falls on the silhouette. No studio model: run this, then
# tiles.py header.
#   python tools/tiles/make_posts.py
import json, math, os

HERE = os.path.dirname(os.path.abspath(__file__))
R = 6.6            # radius (map pixels): the picture's post is x 1..14
H = 13.0           # height
CX, CZ = 8.0, 9.0  # the middle of its foot, from the picture's top-left (z down the picture)
SEG = 20
TOP_C, TOP_H = 2.7, 2.7     # the cut face in the picture: middle row, half height
BOT_C = 13.0                # the foot's ellipse middle row in the picture
# the post's top-left tile: every one the farm uses (000 002 00e 01c over 010-013; each only ever a post's)
ANCHORS = ["002", "01c", "00e", "000"]


def clampu(u): return min(15.49, max(0.5, u))


def side_v(c, t):
    """the picture's row for a side point: c = cos of its angle (1 facing the camera), t = 0 foot .. 1 top"""
    c = abs(c)
    return min(15.49, max(0.5, TOP_H * c + BOT_C + (TOP_C - BOT_C) * t))


def mesh():
    tris = []
    def vert(x, y, z, u, v, n): return [round(x, 3), round(y, 3), round(z, 3), round(u, 3), round(v, 3)] + [round(a, 3) for a in n] + [0]
    rows = 4
    for i in range(SEG):
        a0, a1 = 2 * math.pi * i / SEG, 2 * math.pi * (i + 1) / SEG
        for j in range(rows):
            t0, t1 = j / rows, (j + 1) / rows
            q = []
            for a, t in ((a0, t0), (a1, t0), (a1, t1), (a0, t1)):
                s, c = math.sin(a), math.cos(a)
                q.append(vert(CX + R * s, H * t, CZ + R * c, clampu(8 + R * s), side_v(c, t), (s, 0, c)))
            tris += [q[0], q[1], q[2], q[0], q[2], q[3]]
        # the cap
        s0, c0, s1, c1 = math.sin(a0), math.cos(a0), math.sin(a1), math.cos(a1)
        cap = lambda s, c, r: vert(CX + r * s, H, CZ + r * c, clampu(8 + r * s), TOP_C + TOP_H * (r / R) * c, (0, 1, 0))
        tris += [cap(0, 1, 0), cap(s0, c0, R), cap(s1, c1, R)]
    return tris


def main():
    verts = mesh()
    for a in ANCHORS:
        p = {"format": "dwm-prop", "version": 1, "name": "post_" + a, "source": "tools/tiles/make_posts.py",
             "tileset": "29:01", "anchor": a, "w": 2, "h": 2, "ground": "pave", "cut": False,
             "triangles": len(verts) // 3, "verts": verts}
        with open(os.path.join(HERE, "models", "post_%s.dwm.json" % a), "w") as f: json.dump(p, f)
    print("%d posts, %d triangles each" % (len(ANCHORS), len(verts) // 3))


if __name__ == "__main__":
    main()
