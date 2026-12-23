# after.py DIR... : is the field after a battle (bat.sh) the field before it? The share of pixels that differ from local/w/ref/NN_K.png (the settled field, no battle) in the best later frame
from PIL import Image, ImageChops
import glob, re, sys
for d in sys.argv[1:]:
    fs = sorted(glob.glob('local/w/bat/%s/f_*.png' % d), key=lambda p: int(re.findall(r'(\d+)\.png', p)[0]))
    cut = lambda f: Image.open(f).convert('RGB').crop((0, 60, 500, 330))
    a, best = cut('local/w/ref/%s_%s.png' % (d[:2], '5' if 'L3' in d or '_5_' in d else '1')), (9, '')
    for f in fs[45:]:
        h = ImageChops.difference(a, cut(f)).convert('L').histogram()
        best = min(best, (sum(h[25:]) / 135000, f[-9:-4]))
    print(d, 'differs %.4f at frame %s' % best)
