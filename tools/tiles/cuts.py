# Every way the port can cut each card (a small thing stood up: a brazier, a pot) on one screen, side
# by side, to pick a card.WAY label for materials.txt (tiles.py CUTS) by eye.
#
#   python tools/tiles/cuts.py STATE OUT.png [--scale 3]
#   python tools/tiles/cuts.py mask MM C R W H NAME [--way WAY]
#       writes the prop of W x H tiles at (C, R) on map MM to tools/tiles/cutmasks/TS.txt with the cut
#       the port took there (or WAY) as its mask, to correct by hand: '#' the thing, '.' the room, '*'
#       the thing glowing (a flame: drawn bright whatever the light). After
#       each mask row, the picture's row (0 darkest .. 3 lightest colour). tiles.py header embeds them;
#       ("alone" after the tile numbers: a card of it ends where another thing's tiles begin, as 3f's
#       fires over trees; not for a pillar whose pieces have a mask each)
#       a card whose every tile has a mask is cut by them (diorama_scene.c, the way "mask").
#       Needs local/scenes/cuts/MM_*.png.cuts (the first form, run on one of the map's screens).
#
# Runs the port hidden on STATE with DWM_CARD_CUTS (diorama_scene.c writes the picture and the seven cuts
# of every card) and draws a row per card: the picture, then colour, pattern, ref, edge, one, under,
# outline, the cut room in magenta, the way the port took boxed in green. Game graphics: the output
# goes under local/, never into the repository.
import argparse, glob, os, struct, sys

sys.path.insert(0, os.path.dirname(__file__))
import scene

WAYS = ["colour", "pattern", "ref", "edge", "one", "under", "outline"]
TAKEN = WAYS + ["whole", "flame", "mask"]
MASKS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "cutmasks")


def load_masks():
    """{tileset: [{'name', 'w', 'h', 'keys': [[key]], 'rows': ['#..'], 'src'}]}"""
    out = {}
    for path in sorted(glob.glob(os.path.join(MASKS, "*.txt"))):
        cur = None
        for n, line in enumerate(open(path), 1):
            words = line.split() if cur is not None else line.split("#")[0].split()
            if not words: continue
            if words[0] == "prop":
                name, ts, size, keys = words[1:5]
                w, h = (int(x) for x in size.split("x"))
                ks = [int(k, 16) for k in keys.split(",")]
                assert len(ks) == w * h, (path, n)
                cur = {"name": name, "w": w, "h": h, "keys": [ks[r * w:(r + 1) * w] for r in range(h)], "alone": "alone" in words[5:], "rows": [], "src": "%s:%d" % (path, n)}
                out.setdefault(ts, []).append(cur)
            elif words[0] == "end":
                assert cur and len(cur["rows"]) == cur["h"] * 8, (path, n, "rows")
                cur = None
            elif cur is not None:
                row = words[0]
                assert len(row) == cur["w"] * 8 and set(row) <= set("#.*"), (path, n, row)
                cur["rows"].append(row)
    return out


def write_mask(m, c, r, w, h, name, way=None):
    import scene as sc
    d = sc.dump_of(m)
    dumps = sorted(glob.glob(os.path.join(sc.ROOT, "local", "scenes", "cuts", "%02x_*.png.cuts" % m)))
    cards = read_cuts(dumps[0]) if dumps else []
    rows, pics, keys = [], [], []
    for ty in range(r, r + h):
        keys.append([])
        for tx in range(c, c + w):
            a = d.at(tx, ty)
            keys[-1].append(((a[1] >> 3) & 1) << 8 | a[0])
    for y in range(r * 8, (r + h) * 8):
        row, pic = "", ""
        for x in range(c * 8, (c + w) * 8):
            keep = True
            for cd in cards:
                if cd["x0"] <= x < cd["x1"] and cd["z"] - cd["h"] <= y < cd["z"]:
                    cw = cd["x1"] - cd["x0"]
                    q = cd["way"] if way is None else WAYS.index(way)
                    p = (y - (cd["z"] - cd["h"])) * cw + x - cd["x0"]
                    keep = q >= 7 or not cd["masks"][q][p]
            tx, ty = x // 8, y // 8
            a = d.at(tx, ty)
            pal = d.pal_of(tx, ty)
            idx = d.tile_pixels(a[0], (a[1] >> 3) & 1)[(y % 8) * 8 + x % 8]
            lum = lambda v: (v & 31) * 3 + ((v >> 5) & 31) * 6 + ((v >> 10) & 31)
            rank = sorted(range(4), key=lambda i: lum(pal[i])).index(idx)
            row += "#" if keep else "."
            pic += str(rank)
        rows.append(row), pics.append(pic)
    os.makedirs(MASKS, exist_ok=True)
    path = os.path.join(MASKS, d.tileset.replace(":", "-") + ".txt")
    old = open(path).read().splitlines() if os.path.exists(path) else ["# Card masks for tileset %s (tools/tiles/cuts.py mask): '#' the thing, '.' the room behind it;" % d.tileset,
                                                                       "# after each row, the picture's (0 darkest .. 3 lightest). Hand-corrected: the cut a card stands with.", ""]
    out, skip = [], False
    for ln in old:
        if ln.startswith("prop %s " % name): skip = True; continue
        if skip:
            if ln.strip() == "end": skip = False
            continue
        out.append(ln)
    while out and not out[-1].strip(): out.pop()
    out += ["", "prop %s %s %dx%d %s   # map %02x c%d r%d" % (name, d.tileset, w, h, ",".join("%03x" % k for kr in keys for k in kr), m, c, r)]
    out += ["%s  %s" % (a, b) for a, b in zip(rows, pics)] + ["end"]
    open(path, "w").write("\n".join(out) + "\n")
    print("%s: %s" % (path, name))


def read_cuts(path):
    b = open(path, "rb").read()
    o, out = 0, []
    while o < len(b):
        assert b[o:o + 4] == b"CARD", "bad cut dump at %d" % o
        x0, x1, z, h, way, forced = struct.unpack("<6h", b[o + 4:o + 16])
        o += 16
        cw = x1 - x0
        pix = [struct.unpack("<I", b[o + 4 * i:o + 4 * i + 4])[0] & 0xffffff for i in range(cw * h)]
        o += 4 * cw * h
        masks = []
        for q in range(7):
            masks.append(b[o:o + cw * h]); o += cw * h
        out.append({"x0": x0, "x1": x1, "z": z, "h": h, "way": way, "forced": forced, "pix": pix, "masks": masks})
    return out


def sheet(cards, out, S=3):
    from PIL import Image, ImageDraw
    cols = 1 + len(WAYS)
    cwmax = max((c["x1"] - c["x0"] for c in cards), default=8)
    CW = cwmax * S + 6
    rows = []
    for c in cards:
        rows.append(c["h"] * S + 16)
    img = Image.new("RGB", (cols * CW + 160, sum(rows) + 20), (30, 30, 34))
    d = ImageDraw.Draw(img)
    for q, name in enumerate(["picture"] + WAYS): d.text((q * CW + 2, 2), name, fill=(220, 220, 220))
    y = 16
    for n, c in enumerate(cards):
        cw, h = c["x1"] - c["x0"], c["h"]
        for q in range(cols):
            tile = Image.new("RGB", (cw, h))
            for p, col in enumerate(c["pix"]):
                rgb = (col & 255, (col >> 8) & 255, (col >> 16) & 255)
                if q and c["masks"][q - 1][p]: rgb = (255, 0, 255)
                tile.putpixel((p % cw, p // cw), rgb)
            img.paste(tile.resize((cw * S, h * S), Image.NEAREST), (q * CW, y))
            if q and c["way"] == q - 1: d.rectangle((q * CW - 2, y - 2, q * CW + cw * S + 1, y + h * S + 1), outline=(0, 255, 0))
        d.text((cols * CW + 4, y), "card %d  tiles c%d-%d r%d-%d" % (n, c["x0"] // 8, (c["x1"] - 1) // 8, (c["z"] - h) // 8, (c["z"] - 1) // 8), fill=(230, 230, 230))
        d.text((cols * CW + 4, y + 14), "took %s%s" % (TAKEN[c["way"]], " (label)" if c["forced"] else ""), fill=(230, 230, 230))
        y += h * S + 16
    img.save(out)


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "mask":
        ap = argparse.ArgumentParser()
        ap.add_argument("cmd"); ap.add_argument("m"); ap.add_argument("c", type=int); ap.add_argument("r", type=int)
        ap.add_argument("w", type=int); ap.add_argument("h", type=int); ap.add_argument("name"); ap.add_argument("--way")
        a = ap.parse_args()
        write_mask(int(a.m, 16), a.c, a.r, a.w, a.h, a.name, a.way)
        return
    ap = argparse.ArgumentParser()
    ap.add_argument("state")
    ap.add_argument("out")
    ap.add_argument("--scale", type=int, default=3)
    a = ap.parse_args()
    dump = a.out + ".cuts"
    if os.path.exists(dump): os.remove(dump)
    p = scene.render(a.state, a.out + ".shot.png", size="320x180", env_extra={"DWM_CARD_CUTS": dump}, frame=3)
    p.wait(timeout=240)
    cards = read_cuts(dump) if os.path.exists(dump) else []
    sheet(cards, a.out, a.scale)
    print("%s: %d cards" % (a.out, len(cards)))


if __name__ == "__main__":
    main()
