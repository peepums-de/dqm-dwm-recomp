import sys
from PIL import Image
out,cols,w=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]); fs=sys.argv[4:]
ims=[Image.open(f).convert('RGB') for f in fs]; ims=[i.resize((w,i.height*w//i.width),1) for i in ims]
h=ims[0].height; rows=(len(ims)+cols-1)//cols
o=Image.new('RGB',(cols*(w+4),rows*(h+4)))
for k,i in enumerate(ims): o.paste(i,(k%cols*(w+4),k//cols*(h+4)))
o.save(out)
