# Every graphics asset of the game, each kind in its own folder under tools/tiles/sheets/, for
# Big Baba Asset Studio (File > Open Sprite Sheet) and for looking at:
#
#   maps/         each map as the game draws it from its tileset and screen layouts (tiles.py
#                 sheetdump, from the dumps in local/tiles), with every tile's key: pick furniture
#                 here, the port places it where the same tiles are
#   tilesets/     each map tileset, the sheet the screen layouts draw from: tile key BTT at row
#                 BT, column T (16 a row; bank 1 tiles from row 16). Coloured with the palette
#                 the maps give each tile; tiles no dumped map shows are grey
#   monsters/     field/NNN_Name.png the walking sprite's six frames (dwm-headless
#                 --avatar-dump), portraits/NNN_Name.png the 48 x 48 picture of the menus and
#                 battles (portrait table 00:2b9f, palette 17:62fd), and both all in one sheet
#   people/       the 96 map object sprites (people, objects): NN.png its frames (blocks from
#                 00:2adf, frames 05:407f, palette 05:4152), tiles/NN.png its tiles as stored
#   font/         the text box letters (4f:4010, 256 tiles)
#   menus/        the menus' and special screens' tile blocks (bank $2e)
#   battle/       battle screen tiles (bank $5b) and battle effect tiles (bank $5a)
#   sgb/          the Super Game Boy borders (dwm-headless --sgb-dump)
#
# Each sheet has a .json beside it: kind, name, and the cell the studio's picker snaps to. Tiles
# with no colours of their own (font, menus, battle, people's tiles) are drawn in four greys.
# All of it is the game's graphics: tools/tiles/sheets/ is in .gitignore, never commit or upload.
#
#   python tools/tiles/tiles.py sheetdump    (maps from the dumps, then this)
import json, os, subprocess, sys
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
OUT = os.path.join(HERE, "sheets")
sys.path.insert(0, os.path.join(ROOT, "ref", "dwm-decomp", "tools"))
from dwm.lz import decompress   # noqa: E402  (the game's block format, DecompressUnlocked 00:14e1)
import text as dwm_text          # noqa: E402

GREYS = [(255, 255, 255), (170, 170, 170), (85, 85, 85), (0, 0, 0)]
CLEAR = (0, 0, 0, 0)


def rom_bytes():
    return open(os.path.join(ROOT, "local", "dwm.gbc"), "rb").read()


def off(bank, addr):
    return addr if addr < 0x4000 else bank * 0x4000 + addr - 0x4000


def word(rom, bank, addr):
    o = off(bank, addr)
    return rom[o] | rom[o + 1] << 8


def block(rom, bank, entry):
    """compressed block `entry` of `bank` (the address list at bank:4001), unpacked"""
    p = word(rom, bank, 0x4001 + 2 * entry)
    if not 0x4000 <= p < 0x8000: return None
    r = decompress(rom, off(bank, p), (bank + 1) * 0x4000)
    return r[0] if r else None


def blocks_of(rom, bank):
    """every block of a data bank, in address list order (until the list runs into the data)"""
    out, i, first = [], 0, 0x8000
    while 0x4001 + 2 * i < first:
        p = word(rom, bank, 0x4001 + 2 * i)
        if not 0x4000 <= p < 0x8000: break
        first = min(first, p)
        out.append((i, block(rom, bank, i)))
        i += 1
    return out


def colour(c):
    r, g, b = c & 31, (c >> 5) & 31, (c >> 10) & 31
    return (r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2)


def palette(rom, bank, addr):
    return [colour(word(rom, bank, addr + 2 * i)) for i in range(4)]


def tile(data, n):
    """tile n of 2bpp tile data: 64 colour numbers"""
    b = data[n * 16:n * 16 + 16]
    if len(b) < 16: return [0] * 64
    return [((b[y * 2 + 1] >> (7 - x) & 1) << 1) | (b[y * 2] >> (7 - x) & 1) for y in range(8) for x in range(8)]


def put_tile(px, x0, y0, t, pal, clear0=False, flip_x=False, flip_y=False):
    for y in range(8):
        for x in range(8):
            c = t[(7 - y if flip_y else y) * 8 + (7 - x if flip_x else x)]
            if clear0 and c == 0: continue
            px[x0 + x, y0 + y] = pal[c] + ((255,) if len(pal[c]) == 3 else ())


def tile_sheet(data, per_row=16, pal=GREYS):
    n = len(data) // 16
    rows = (n + per_row - 1) // per_row
    im = Image.new("RGBA", (per_row * 8, max(1, rows) * 8), CLEAR)
    px = im.load()
    for i in range(n): put_tile(px, (i % per_row) * 8, (i // per_row) * 8, tile(data, i), pal)
    return im


def save(im, folder, name, kind, cell=None, **extra):
    d = os.path.join(OUT, folder)
    os.makedirs(d, exist_ok=True)
    im.save(os.path.join(d, name + ".png"))
    meta = {"format": "dwm-sheet", "kind": kind, "name": name}
    if cell: meta["cell"] = list(cell)
    meta.update(extra)
    open(os.path.join(d, name + ".json"), "w").write(json.dumps(meta, indent=1) + "\n")


def safe(s):
    return "".join(ch if ch.isalnum() or ch in "-_" else "_" for ch in s).strip("_")


def species_names(rom):
    cm = dwm_text.load_charmap()
    names = []
    for i in range(215):
        s, _ = dwm_text.decode(rom, off(0x41, word(rom, 0x41, 0x4339 + 2 * i)), cm, 24)
        end = cm.get(dwm_text.END, "<f0>")
        names.append(s.split(end)[0].replace("<", "").replace(">", "").strip() or "species%d" % i)
    return names


# --- the map tilesets -----------------------------------------------------------------------------

def tilesets(rom):
    """each tileset as the dumps show it (both video memory banks, coloured as the maps colour each
    tile), or, never dumped, unpacked from the ROM in grey"""
    sys.path.insert(0, HERE)
    import tiles as T
    import collections
    dumped = T.dumps()
    done = set()
    for ts, ds in sorted(dumped.items()):
        pals = collections.defaultdict(collections.Counter)
        for d in ds:
            for tx, ty, key, k, m in T.tiles_of(d):
                pals[key][tuple(d.pal_of(tx, ty))] += 1
        d = ds[0]
        used_bank1 = any(k >> 8 for k in pals)
        rows = 32 if used_bank1 else 16
        im = Image.new("RGBA", (128, rows * 8), CLEAR)
        px = im.load()
        for key in range(rows * 16):
            t = d.tile_pixels(key & 255, key >> 8)
            pal = [colour(c) for c in pals[key].most_common(1)[0][0]] if pals[key] else GREYS
            put_tile(px, (key % 16) * 8, (key // 16) * 8, t, pal)
        maps = sorted({"%02x%s" % (q.map, "f" if q.floor else "") for q in ds})
        save(im, "tilesets", "tileset_%s" % ts.replace(":", ""), "tileset", (8, 8), tileset=ts, maps=maps,
             note="tile key BTT at row BT, column T; grey: no dumped map shows it")
        done.add(ts)
    # the ones no dump has: every map record's tileset (00:26dd, floors 00:2a5d), from the ROM
    n = len(done)
    for base, count in ((0x26dd, 0x70), (0x2a5d, 16)):
        for i in range(count):
            b, e = rom[base + i * 8], rom[base + i * 8 + 1]
            ts = "%02x:%02x" % (b, e)
            if ts in done or not 0x20 <= b < 0x40: continue
            data = block(rom, b, e)
            if not data: continue
            shared = block(rom, 0x29, 0x1d) or b""   # (unpacked to $8800 on every map: tiles $80-$ff)
            save(tile_sheet(data[:0x800] + shared[:0x800]), "tilesets", "tileset_%02x%02x" % (b, e), "tileset", (8, 8),
                 tileset=ts, note="from the ROM, no dumped map: grey")
            done.add(ts)
    print("tilesets: %d (%d coloured from the maps)" % (len(done), n))


# --- monsters -------------------------------------------------------------------------------------

def monsters(rom, names):
    exe = os.path.join(ROOT, "build-win", "dwm-headless.exe")
    tmp = os.path.join(OUT, "monsters", "_field.png")
    os.makedirs(os.path.dirname(tmp), exist_ok=True)
    subprocess.run([exe, os.path.join(ROOT, "local", "dwm.gbc"), "--avatar-dump", tmp], check=True, stdout=subprocess.DEVNULL)
    sheet = Image.open(tmp).convert("RGBA")
    os.remove(tmp)
    cw, ch = sheet.width // 6, sheet.height // 215
    # (the dump's background is white: clear it)
    px = sheet.load()
    for y in range(sheet.height):
        for x in range(sheet.width):
            if px[x, y][:3] == (255, 255, 255): px[x, y] = CLEAR
    save(sheet, "monsters", "field_all", "monsters", (cw, ch), note="a species a row (its number from 0 at the top), six frames")
    for s in range(215):
        save(sheet.crop((0, s * ch, sheet.width, (s + 1) * ch)), "monsters/field", "%03d_%s" % (s, safe(names[s])), "monster",
             (cw, ch), species=s, species_name=names[s], note="six frames: the walking sprite")
    # portraits: 36 tiles, rows of six, the species' own palette
    allp = Image.new("RGBA", (48 * 16, 48 * 14), CLEAR)
    for s in range(215):
        e, b = rom[0x2b9f + 2 * s], rom[0x2ba0 + 2 * s]
        data = block(rom, b, e)
        if not data: continue
        pal = palette(rom, 0x17, 0x62fd + 8 * s)
        im = Image.new("RGBA", (48, 48), CLEAR)
        p = im.load()
        for i in range(36): put_tile(p, (i % 6) * 8, (i // 6) * 8, tile(data, i), pal)
        save(im, "monsters/portraits", "%03d_%s" % (s, safe(names[s])), "portrait", (48, 48), species=s, species_name=names[s])
        allp.paste(im, ((s % 16) * 48, (s // 16) * 48))
    save(allp, "monsters", "portraits_all", "portraits", (48, 48), note="species n at column n % 16, row n // 16")
    print("monsters: 215 field sprites and portraits")


# --- people and objects (map object sprites) ------------------------------------------------------

def people(rom):
    pals = [palette(rom, 0x17, 0x5615 + 8 * i) for i in range(8)]   # DefaultOBJPalettes
    sprites = []
    for n in range(96):
        e, b = rom[0x2adf + 2 * n], rom[0x2ae0 + 2 * n]
        data = block(rom, b, e) if 0x20 <= b < 0x80 else None
        if not data: continue
        save(tile_sheet(data, 8), "people/tiles", "%02d" % n, "tiles", (8, 8), block="%02x:%02x" % (b, e))
        # its frames: piece lists {dy, dx, tile, attr} ending with $80, as the monsters' (avatar.c)
        table = word(rom, 5, 0x407f + 2 * n)
        frames = []
        for f in range(8):
            q = word(rom, 5, table + 2 * f)
            if not 0x4000 <= q < 0x7600: break
            pieces = []
            for piece in range(33):
                dy = rom[off(5, q)]
                if dy == 0x80: break
                dx, t, attr = rom[off(5, q + 1)], rom[off(5, q + 2)], rom[off(5, q + 3)]
                pieces.append((dx - 256 if dx > 127 else dx, dy - 256 if dy > 127 else dy, t, attr))
                q += 4
            if dy != 0x80 or not pieces or any(abs(x) > 48 or abs(y) > 48 for x, y, t, a in pieces): break
            frames.append(pieces)
        if frames: sprites.append((n, b, e, data, pals[rom[off(5, 0x4152 + n)] & 7], frames))
    # one frame size for all, the feet (the pieces' origin) at the same place in each
    xs = [x for s in sprites for f in s[5] for x, y, t, a in f]
    ys = [y for s in sprites for f in s[5] for x, y, t, a in f]
    ox, oy = -min(xs), -min(ys)
    W, H = max(xs) + 8 + ox, max(ys) + 8 + oy
    def strip_of(data, pal, frames, ox, oy, W, H):
        strip = Image.new("RGBA", (W * len(frames), H), CLEAR)
        px = strip.load()
        for i, pieces in enumerate(frames):
            for x, y, t, attr in pieces:
                put_tile(px, i * W + ox + x, oy + y, tile(data, t % (len(data) // 16)), pal, clear0=True,
                         flip_x=bool(attr & 0x20), flip_y=bool(attr & 0x40))
        return strip
    rows = []
    for n, b, e, data, pal, frames in sprites:
        # its own sheet: frames just big enough for its pieces (the feet at the same place in each)
        fx = [x for f in frames for x, y, t, a in f]
        fy = [y for f in frames for x, y, t, a in f]
        w, h = max(fx) + 8 - min(fx), max(fy) + 8 - min(fy)
        save(strip_of(data, pal, frames, -min(fx), -min(fy), w, h), "people", "%02d" % n, "person", (w, h),
             block="%02x:%02x" % (b, e), frames=len(frames))
        rows.append((n, strip_of(data, pal, frames, ox, oy, W, H)))
    cols = max(st.width for n, st in rows) // W
    sheet = Image.new("RGBA", (cols * W, 96 * H), CLEAR)
    for n, st in rows: sheet.paste(st, (0, n * H))
    save(sheet, "people", "people_all", "people", (W, H), note="object sprite n in row n, its frames across")
    print("people: %d sprites, frames %d x %d" % (len(rows), W, H))


# --- tiles with no colours of their own -----------------------------------------------------------

def plain(rom):
    font = rom[off(0x4f, 0x4010):off(0x4f, 0x4010) + 256 * 16]
    save(tile_sheet(font), "font", "font", "tiles", (8, 8), note="the text box letters, character code n at row n // 16")
    n = 0
    for bank, folder, prefix in ((0x2e, "menus", "menu"), (0x5b, "battle", "screen"), (0x5a, "battle", "effect")):
        for i, data in blocks_of(rom, bank):
            if not data or len(data) < 16 or len(data) % 16: continue
            save(tile_sheet(data), folder, "%s_%02x" % (prefix, i), "tiles", (8, 8), block="%02x:%02x" % (bank, i))
            n += 1
    print("font, and %d menu and battle tile blocks" % n)


def sgb():
    d = os.path.join(OUT, "sgb")
    os.makedirs(d, exist_ok=True)
    exe = os.path.join(ROOT, "build-win", "dwm-headless.exe")
    subprocess.run([exe, os.path.join(ROOT, "local", "dwm.gbc"), "--sgb-dump", os.path.join(d, "border_")], check=True, stdout=subprocess.DEVNULL)
    for i in range(4):
        p = os.path.join(d, "border_%d.png" % i)
        if os.path.exists(p):
            meta = {"format": "dwm-sheet", "kind": "sgb", "name": "border_%d" % i, "cell": [8, 8]}
            open(p[:-4] + ".json", "w").write(json.dumps(meta, indent=1) + "\n")
    print("sgb borders")


def main():
    rom = rom_bytes()
    names = species_names(rom)
    tilesets(rom)
    monsters(rom, names)
    people(rom)
    plain(rom)
    sgb()


if __name__ == "__main__":
    main()
