import sys;sys.path.insert(0,'tools/tiles')
from tiledump import Dump,rgb
from PIL import Image
def full(p):
  d=Dump(p); im=Image.new('RGB',(d.w,d.h)); px=im.load()
  for ty in range(d.h//8):
    for tx in range(d.w//8):
      a=d.at(tx,ty)
      if not a: continue
      t,at=a; pal=d.pal_of(tx,ty); b=d.tile_pixels(t,at>>3&1)
      for i,c in enumerate(b): px[tx*8+i%8,ty*8+i//8]=rgb(pal[c])
  return im
if __name__=='__main__':
  for n in range(16): full('local/tiles/floor_%02x.bin'%n).resize((1280,1024),0).save('local/w/full_%02x.png'%n)
