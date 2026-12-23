import re,glob,sys,statistics as S
for tag in sys.argv[1:]:
  for n in range(16):
    r=[]
    for f in glob.glob('local/w/%s/%02x_*.txt'%(tag,n)):
      m=re.findall(r'scene ([\d.]+) ms, draw ([\d.]+) ms \(built',open(f).read())
      r+=[tuple(map(float,x)) for x in m[:1]]
    if r: print(tag,'%02x'%n,'scene med %.1f max %.1f  draw med %.1f max %.1f'%(S.median(a for a,b in r),max(a for a,b in r),S.median(b for a,b in r),max(b for a,b in r)),len(r))
