import subprocess,glob,re,sys
fs=[]
for d in sys.argv[1:]:
    f=sorted(glob.glob('local/w/bat/%s/f_*.png'%d),key=lambda p:int(re.findall(r'(\d+)\.png',p)[0]))
    fs+=[f[i] for i in (4,7,16,24,40)]+['local/w/bat/%s/end.png'%d]
subprocess.run(['python','local/w/mont.py','local/w/m.png','6','320']+fs)
