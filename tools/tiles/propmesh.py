# Helpers for the scripts that write props (make_eggs.py, make_throne.py): quads and whole-pixel (voxel)
# solids whose every face shows pixels of the picture. Only picture coordinates are written, no colours.
#
# A vertex: x, y, z (map pixels from the picture's top-left, y up, z down the picture), u, v (the picture's
# pixel), the normal, how it is lit. The port moves a face's picture half a pixel in along its normal
# (diorama_gl.c prop_vs); quad() moves it out by as much, so u, v here are where the picture is really read.
# The last number says how the face is lit (diorama.h DIORAMA_PROP_*; 0: as furniture).
import json, os

WALL, FIGURE, RIM = 3, 4, 5
HERE = os.path.dirname(os.path.abspath(__file__))


def quad(tris, corners, uvs, n, lit=0):
    """two triangles; corners and uvs in the same order round the face; n: its normal, or one a corner"""
    ns = n if isinstance(n[0], (tuple, list)) else [n] * 4
    q = [[round(x, 3), round(y, 3), round(z, 3), round(u + m[0] * 0.5, 3), round(v + m[2] * 0.5, 3)] + [round(a, 4) for a in m] + [lit]
         for (x, y, z), (u, v), m in zip(corners, uvs, ns)]
    tris += [q[0], q[1], q[2], q[0], q[2], q[3]]


def voxels(tris, vox, bottom=False, back=None, lit=0):
    """The seen faces of a solid of 1 px cubes, {(x, y, z): (column, row)} (each cube one pixel of the
    picture), hidden ones left out. Neighbours in a line are one quad where the picture goes on with
    them (the next column of the same row) or stays the same pixel. back: the one pixel its back shows."""
    def line(faces, along, put):
        # faces: {(fixed coordinates): {position along the line: pixel}}
        for fixed, row in sorted(faces.items()):
            todo = sorted(row)
            while todo:
                a = todo[0]
                c, r = row[a]
                e, step = a + 1, None
                while e in row and row[e][1] == r:
                    s = row[e][0] - row[e - 1][0]
                    if s not in ((0, 1) if along == "x" else (0,)) or (step is not None and s != step): break
                    step = s
                    e += 1
                # (pixels a run: from edge to edge; one pixel over and over: its middle)
                u0, u1 = (c, c + e - a) if step == 1 else (c + 0.5, c + 0.5)
                put(fixed, a, e, u0, u1, r + 0.5)
                todo = [p for p in todo if p >= e]
    def faces(d, fixed, pos, pixel=None):
        out = {}
        for (x, y, z), p in vox.items():
            if (x + d[0], y + d[1], z + d[2]) in vox: continue
            out.setdefault(fixed(x, y, z), {})[pos(x, y, z)] = pixel or p
        return out
    for nz in (1, -1):
        def put(f, a, e, u0, u1, v, nz=nz):
            y, z = f
            zz = z + (nz > 0)
            quad(tris, [(a, y, zz), (e, y, zz), (e, y + 1, zz), (a, y + 1, zz)], [(u0, v), (u1, v), (u1, v), (u0, v)], (0, 0, nz), lit)
        line(faces((0, 0, nz), lambda x, y, z: (y, z), lambda x, y, z: x, back if nz < 0 else None), "x", put)
    for ny in (1, -1) if bottom else (1,):
        def put(f, a, e, u0, u1, v, ny=ny):
            y, z = f
            yy = y + (ny > 0)
            quad(tris, [(a, yy, z), (a, yy, z + 1), (e, yy, z + 1), (e, yy, z)], [(u0, v), (u0, v), (u1, v), (u1, v)], (0, ny, 0), lit)
        line(faces((0, ny, 0), lambda x, y, z: (y, z), lambda x, y, z: x), "x", put)
    for nx in (-1, 1):
        def put(f, a, e, u0, u1, v, nx=nx):
            x, y = f
            xx = x + (nx > 0)
            quad(tris, [(xx, y, a), (xx, y, e), (xx, y + 1, e), (xx, y + 1, a)], [(u0, v)] * 4, (nx, 0, 0), lit)
        line(faces((nx, 0, 0), lambda x, y, z: (x, y), lambda x, y, z: z), "z", put)


def write(name, tileset, keys, tris, source, ground="pave", cut=False, tops=True):
    """tools/tiles/models/NAME.dwm.json. keys: its tiles, a row of strings each (all must match). Every
    pixel the faces show is one of the picture's, so nothing is cut (no holes for the
    background), unless cut says so: then the port cuts it by its colour (diorama_scene.c cut_background)."""
    p = {"format": "dwm-prop", "version": 1, "name": name, "source": source, "tileset": tileset,
         "anchor": keys[0].split()[0], "w": len(keys[0].split()), "h": len(keys), "ground": ground, "cut": cut, "tops": tops,
         "triangles": len(tris) // 3, "keys": keys, "verts": tris}
    with open(os.path.join(HERE, "models", name + ".dwm.json"), "w") as f: json.dump(p, f)
    print("%s: %d triangles" % (name, len(tris) // 3))
