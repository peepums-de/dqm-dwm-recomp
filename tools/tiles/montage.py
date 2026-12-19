# Research (local): the one-screen review sheets (320x256) twelve to a page with their tileset
# names -> local/tiles/page_N.png. usage: python tools/tiles/montage.py [TILESET ...]
import glob, os, sys
from PIL import Image, ImageDraw

paths = sorted(glob.glob("local/tiles/sheet_*.png"))
if len(sys.argv) > 1: paths = [p for p in paths if p[-9:-4].replace("_", ":") in sys.argv[1:]]
small = [p for p in paths if Image.open(p).size == (320, 256)]
for n in range(0, len(small), 12):
    page = Image.new("RGB", (4 * 330, 3 * 280), (30, 30, 30))
    dr = ImageDraw.Draw(page)
    for i, p in enumerate(small[n:n + 12]):
        x, y = (i % 4) * 330, (i // 4) * 280
        page.paste(Image.open(p), (x, y + 20))
        dr.text((x + 4, y + 4), p[-9:-4].replace("_", ":"), fill=(255, 255, 0))
    page.save("local/tiles/page_%d.png" % (n // 12))
    print("page_%d: %s" % (n // 12, " ".join(p[-9:-4].replace("_", ":") for p in small[n:n + 12])))
print("big:", " ".join(p[-9:-4].replace("_", ":") for p in paths if p not in small))
