"""pc/icon.ico: the app's own monster egg, the same drawing as the Android icon (ic_launcher_fg.xml)."""
import os
from PIL import Image, ImageDraw
S = 16                                                    # pixels a unit; the drawing's box is 24..88
def bez(p0, p1, p2, p3, n=40):
    return [tuple((1 - t) ** 3 * a + 3 * (1 - t) ** 2 * t * b + 3 * (1 - t) * t * t * c + t ** 3 * d for a, b, c, d in zip(p0, p1, p2, p3)) for t in (i / n for i in range(n))]
egg = bez((54, 26), (70, 26), (80, 48), (80, 62)) + bez((80, 62), (80, 76), (68, 84), (54, 84)) + bez((54, 84), (40, 84), (28, 76), (28, 62)) + bez((28, 62), (28, 48), (38, 26), (54, 26))
at = lambda p: ((p[0] - 22) * S, (p[1] - 23) * S)
im = Image.new("RGBA", (64 * S, 64 * S), (0, 0, 0, 0))
shell = Image.new("L", im.size, 0)
ImageDraw.Draw(shell).polygon([at(p) for p in egg], fill=255)
art = Image.new("RGBA", im.size, "#F4E9C8")
d = ImageDraw.Draw(art)
d.polygon([at(p) for p in ((20, 58), (30, 58), (40, 52), (48, 60), (56, 50), (64, 60), (72, 52), (79, 58), (90, 58), (90, 68), (20, 68))], fill="#3D8FD1")
for x, y, r in ((44, 38, 4), (62, 76, 3)): d.ellipse([at((x - r, y - r)), at((x + r, y + r))], fill="#E8C34A")
back = ImageDraw.Draw(im)
back.rounded_rectangle([0, 0, 64 * S - 1, 64 * S - 1], 12 * S, fill="#22344F")
line = Image.new("L", im.size, 0)
ImageDraw.Draw(line).line([at(p) for p in egg + egg[:2]], fill=255, width=3 * S, joint="curve")
im.paste("#101828", (0, 0), line)
im.paste(art, (0, 0), shell)
im.resize((256, 256), Image.LANCZOS).save(os.path.join(os.path.dirname(os.path.abspath(__file__)), "icon.ico"), sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
