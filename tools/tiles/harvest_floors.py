# Research (local): dump every generated floor layout (floor maps 0..15, tilesets 28:00..28:0f) to
# local/tiles/floor_XX.bin and a second build of it to floor_XX_b.bin. A copy of the ROM with gate
# 0's floor chance table (16:71a6, PickFromChanceTable: the first entry >= the roll, 100 = always)
# made to pick floor N (local/tiles/patched.gbc, never anywhere else), then gate 0 is entered from
# a floor state. usage: python tools/tiles/harvest_floors.py STATE
import os, subprocess, sys
sys.path.insert(0, os.path.dirname(__file__))
from tiledump import Dump

src = sys.argv[1]
os.makedirs("local/tiles", exist_ok=True)
rom = bytearray(open("local/dwm.gbc", "rb").read())
table = 0x16 * 0x4000 + 0x71a6 - 0x4000
d = bytearray(open(src, "rb").read())
base = len(d) - 0x10000
for n in range(16):
    r = bytearray(rom)
    r[table:table + 16] = bytes(0x64 if i == n else 0 for i in range(16))
    open("local/tiles/patched.gbc", "wb").write(r)
    for k, seed in enumerate((0x11, 0x5c)):
        s = bytearray(d)
        def w(a, v): s[base + a] = v & 0xFF
        w(0xC96C, 1); w(0xC96D, 0); w(0xC96E, 1)
        w(0xC96F, 0x58); w(0xC970, 0); w(0xC971, 0x48); w(0xC972, 0)
        w(0xC88F, 1)
        w(0xC899, seed); w(0xC89A, seed * 3)
        open("local/tiles/warp.state", "wb").write(s)
        out = "local/tiles/floor_%02x%s.bin" % (n, "_b" if k else "")
        if os.path.exists(out): os.remove(out)
        env = dict(os.environ, HEADLESS_TILES=out)
        subprocess.run(["./build-win/dwm-headless.exe", "local/tiles/patched.gbc", "--state-in", "local/tiles/warp.state",
                        "--frames", "400", "--diorama-dump", "390:local/tiles/last"], env=env,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        t = Dump(out) if os.path.exists(out) else None
        print("floor %02x%s: %s" % (n, "b" if k else " ", "%s map %02x floor %d" % (t.tileset, t.map, t.floor) if t else "none"), flush=True)
os.remove("local/tiles/patched.gbc")
