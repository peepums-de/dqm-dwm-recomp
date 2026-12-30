"""Presses the touch controls and the layout editor by test fingers, hidden and silent, and reads what the game was told
and what was saved. Run from the repository's folder; exit 1 on a failure.
  python tools/check_touch.py [--exe FILE] [--state FILE]   (a state in the field)"""
import argparse, os, subprocess, shutil, sys
from concurrent.futures import ThreadPoolExecutor
A=argparse.ArgumentParser(); A.add_argument('--exe',default='build-win/dwm-thor.exe'); A.add_argument('--state',default='local/diorama/throne.state'); A=A.parse_args()
EXE=os.path.abspath(A.exe)
m=16.6; w,H=2400,1080; K=min(m,.46*H/30); e=4*K; u=K
P=dict(cross=(23*K,H-23*K),a=(w-13*K,H-27*K),b=(w-29*K,H-15*K),ff=(w-e-6*K,e+3.75*K),menu=(w-e-22.5*K,e+3.75*K),gear=(e+4*K,e+4*K),extra=(w-e-6.5*K,H-40.5*K))
bx,by=round((w-43*u)/2),round((H-27.5*u)/2); w3=(43*u-6*u)/3; x=bx+2*u; y1=by+11.4*u; y2=by+21*u
B=dict(less=(x+4*u,y1),more=(x+19.7*u,y1),hide=(x+2*(w3+u)+w3/2,y1),reset=(x+w3/2,y2),cancel=(x+w3+u+w3/2,y2),done=(x+2*(w3+u)+w3/2,y2),yes=(bx+12*u,y2-3*u),no=(bx+32*u,y2-3*u))
def F(t,p,q=None,hold=4,n=1): return ['--finger',f'{t}:{n}:{p[0]:.0f}:{p[1]:.0f}:{hold}'+(f':{q[0]:.0f}:{q[1]:.0f}' if q else '')]
def run(name,ini,args,end):
    d=f'local/check_touch/{name}'
    shutil.rmtree(d,ignore_errors=True); os.makedirs(d); open(d+'/settings.ini','w').write('diorama=2\nstart_screen=0\n'+ini)
    r=subprocess.run([EXE,'local/dwm.gbc','--data',d,'--state',A.state,'--size',f'{w}x{H}','--touch',str(m)]+args+['--shot',f'{end}:{d}/end.png'],capture_output=True,text=True,timeout=60,
       env=dict(os.environ,SDL_AUDIO_DRIVER='dummy',SDL_RENDER_DRIVER='opengl',DWM_HELD_TRACE='1'))
    if r.returncode: print(name,'exit',r.returncode,r.stderr[-300:])
    held=[l[4:].split() for l in r.stderr.splitlines() if l.startswith('held')]
    s=dict(l.split('=',1) for l in open(d+'/settings.ini').read().splitlines() if '=' in l)
    return held,s
def rows():         # the Settings page's rows, asked of the program
    d='local/check_touch/rows'; shutil.rmtree(d,ignore_errors=True); os.makedirs(d)
    subprocess.run([EXE,'local/dwm.gbc','--data',d,'--touch',str(m),'--shot',f'2:{d}/end.png'],capture_output=True,timeout=60,env=dict(os.environ,SDL_AUDIO_DRIVER='dummy',SDL_RENDER_DRIVER='opengl',DWM_PAGE_LIST=d+'/list.txt'))
    return [l.split('\t')[1] for l in open(d+'/list.txt',encoding='utf8')]
R=rows(); n=R.index('Touch controls'); WALK=(['Down']*n if n*2<=len(R) else ['Up']*(len(R)-n))+['Return','Up','Return']
KEYS=[v for i,k in enumerate(WALK) for v in ('--key',f'{30+6*i}:{k}')]; T0=30+6*len(WALK)+12
OPEN=F(20,P['gear'],n=9)+KEYS
res=[]
def ok(n,v,note=''): res.append((v,n,note))
def ed(name,*acts,ini=''):
    a=list(OPEN); t=T0
    for x in acts: a+=F(t,*x) if isinstance(x,tuple) and isinstance(x[0],tuple) else F(t,x); t+=40
    return run(name,ini,a,t+40)[1]
flat=lambda h:[k for l in h for k in l]
def t1():
    h,_=run('tap','',F(30,P['a'],hold=1),90); ok('A by a one-frame tap',['a'] in h,h)
def t2():
    h,_=run('slide','',F(30,P['a'],P['b'],40),110); ok('sliding from A to B',['a'] in h and ['b'] in h and h.index(['a'])<h.index(['b']),h)
def t3():
    c=P['cross']; h,_=run('pad','',F(30,(c[0]+10*K,c[1]),(c[0],c[1]-10*K),40),110); ok('cross: right, then up',['right'] in h and ['up'] in h,h)
def t4():
    c=P['cross']; h,_=run('both','',F(30,(c[0]+10*K,c[1]),hold=40)+F(40,P['b'],hold=20,n=2),110); ok('two fingers: walking with B held',any('right' in l and 'b' in l for l in h),h)
def t5():
    h,_=run('padfirst','',['--pad','xbox','--pad-press','20:0:b:4']+F(50,P['a'])+F(90,P['a']),140); ok('a controller in use: the first touch only brings the buttons',flat(h).count('a')==1,h)
def t6():
    h,_=run('off','touch=2\n',F(30,P['a']),90); ok('Off: a touch does nothing',flat(h)==[],h)
def t7():
    h,_=run('empty','',F(30,(w/2,H/2.5)),90); ok('a touch on the map does nothing',flat(h)==[],h)
def t8():
    h,_=run('mid','touch_left=1\n',F(30,(w-P['a'][0],P['a'][1])),90); ok('left-handed: A at the lower left',['a'] in h,h)
c=P['cross']; to=(c[0]+12*K,c[1])
def e1(): s=ed('e1',(c,to,20),B['done']); ok('editor: drag, Done',s.get('touch_layout')=='1' and float(s['touch_cross'].split(',')[1])>28,s.get('touch_cross'))
def e2(): s=ed('e2',(c,to,20),B['cancel'],B['no']); ok('editor: drag, Cancel, No',s.get('touch_layout','0')=='0',s.get('touch_layout'))
def e3(): s=ed('e3',(c,to,20),B['cancel'],B['yes']); ok('editor: drag, Cancel, Yes',s.get('touch_layout')=='1',s.get('touch_layout'))
def e4(): s=ed('e4',P['ff'],B['hide'],B['done']); ok('editor: hide fast forward',s.get('touch_ff','').endswith(',0'),s.get('touch_ff'))
def e5(): s=ed('e5',P['a'],B['more'],B['more'],B['done']); ok('editor: A twice bigger',',1.2,' in s.get('touch_a',''),s.get('touch_a'))
def e6(): s=ed('e6',(c,to,20),B['reset'],B['done']); ok('editor: Reset, Done',s.get('touch_layout')=='0',s.get('touch_layout'))
def e7(): s=ed('e7',(P['a'],P['b'],20),B['done']); ok('editor: A dropped on B goes back',s.get('touch_layout','0')=='0',s.get('touch_a'))
def e8():
    L='touch_layout=1\ntouch_cross=2,40.0,30.0,1.0,1\ntouch_a=3,13.0,27.0,1.0,1\ntouch_b=3,29.0,15.0,1.0,1\ntouch_ff=1,10.0,7.8,1.0,0\ntouch_menu=1,26.5,7.8,1.0,1\ntouch_gear=0,8.0,8.0,1.0,1\ntouch_sort=3,10.5,40.5,1.0,1\n'
    h,s=run('own',L,F(30,(50*m,H-30*m))+F(70,P['ff']),120); ok('own layout: the moved cross works, hidden FF does not',['right'] in h and flat(h)==['right'],h)
with ThreadPoolExecutor(5) as ex: 
    for f in [ex.submit(t) for t in (t1,t2,t3,t4,t5,t6,t7,t8,e1,e2,e3,e4,e5,e6,e7,e8)]: f.result()
for v,n,note in res: print('ok  ' if v else 'FAIL',n,'' if v else note)
sys.exit(not all(v for v,*_ in res))
