# Reads the dumps HEADLESS_TILES writes (diorama_scene_tiles_dump): the map's record, its 16 cached
# screens and both video memory banks.
import struct

TW, TH = 20, 16


class Dump:
    def __init__(self, path):
        d = open(path, "rb").read()
        assert d[:8] == b"DWMTILE1", path
        self.map, self.floor, self.bank, self.entry, self.threshold, self.sw, self.sh, self.lcdc = d[8:16]
        self.tileset = "%02x:%02x" % (self.bank, self.entry)
        p = 16
        self.screens = []
        for i in range(16):
            ok = d[p]
            p += 1
            tile = d[p:p + TW * TH]
            p += TW * TH
            attr = d[p:p + TW * TH]
            p += TW * TH
            pal = struct.unpack("<32H", d[p:p + 64])
            p += 64
            self.screens.append((ok, tile, attr, pal) if ok else None)
        self.vram = (d[p:p + 0x2000], d[p + 0x2000:p + 0x4000])
        p += 0x4000
        # what the scene made of it: a kind per tile (K_VOID, FLOOR, WALL, WATER, LEAVES, BANK, BUSH)
        # and the mound blocks (map pixels of their top-left corners)
        self.w, self.h, nm = d[p] | d[p + 1] << 8, d[p + 2] | d[p + 3] << 8, d[p + 4]
        p += 5
        tw, th = self.w // 8, self.h // 8
        self.kind = [d[p + y * tw:p + (y + 1) * tw] for y in range(th)]
        p += tw * th
        self.mounds = set()
        for i in range(nm):
            x, z = d[p] | d[p + 1] << 8, d[p + 2] | d[p + 3] << 8
            self.mounds.add((x, z))
            p += 4

    def at(self, tx, ty):
        """(tile, attr) of map tile (tx, ty), or None where the map has no screen."""
        s = self.screens[(ty // TH) * 4 + tx // TW]
        if not s: return None
        i = (ty % TH) * TW + tx % TW
        return s[1][i], s[2][i]

    def pal_of(self, tx, ty):
        s = self.screens[(ty // TH) * 4 + tx // TW]
        a = s[2][(ty % TH) * TW + tx % TW]
        return s[3][(a & 7) * 4:(a & 7) * 4 + 4]

    def tile_bytes(self, t, bank):
        a = (t * 16) if self.lcdc & 0x10 else 0x1000 + (t - 256 if t >= 128 else t) * 16
        return self.vram[bank][a:a + 16]

    def tile_pixels(self, t, bank):
        b = self.tile_bytes(t, bank)
        return [((b[y * 2 + 1] >> (7 - x) & 1) << 1) | (b[y * 2] >> (7 - x) & 1) for y in range(8) for x in range(8)]


def rgb(c):
    r, g, b = c & 31, (c >> 5) & 31, (c >> 10) & 31
    return (r * 255 // 31, g * 255 // 31, b * 255 // 31)
