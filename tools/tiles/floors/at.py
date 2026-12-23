# at.py SRC.state OUT.state X Z : put the player (and camera) at map pixel X,Z
import sys
d=bytearray(open(sys.argv[1],'rb').read()); b=len(d)-0x10000
x,y=int(sys.argv[3]),int(sys.argv[4])
print('now',d[b+0xff92]|d[b+0xff93]<<8,d[b+0xff95]|d[b+0xff96]<<8,'floor map %02x'%d[b+0xc968],d[b+0xc969],'layout',d[b+0xc93f],d[b+0xc940:b+0xc950].hex(),'exit',d[b+0xc960], d[b+0xc964]|d[b+0xc965]<<8,d[b+0xc966]|d[b+0xc967]<<8,'special',d[b+0xc926],d[b+0xc927]|d[b+0xc928]<<8,d[b+0xc929]|d[b+0xc92a]<<8,'kind',d[b+0xc92b])
def w16(a,v): d[b+a]=v&255; d[b+a+1]=v>>8&255
import os
w16(0xff92,x);w16(0xff95,y);w16(0xff99,x);w16(0xff9b,y);d[b+0xff97]=x>>4;d[b+0xff98]=y>>4
d[b+0xff91]=d[b+0xff94]=0
d[b+0xc96c]=0; d[b+0xc88f]=1; d[b+0xc8ea]=int(os.environ.get('FS','80'),16)
d[b+0xc925]=y//128*4+x//160
if len(sys.argv)>5:
    sys.path.insert(0,os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    from tiledump import Dump
    D=Dump(sys.argv[5]); S=D.screens[y//128*4+x//160]
    for r in range(16):
        for c in range(20): d[b+0xc300+r*32+c]=S[1][r*20+c]
        for c in range(0,20,2): d[b+0xc200+r*16+c//2]=(S[2][r*20+c]&15)<<4|S[2][r*20+c+1]&15
    for i in range(32): w16(0xc797+i*2,S[3][i])
if os.environ.get('LAY'): d[b+0xc940:b+0xc950]=bytes.fromhex(os.environ['LAY'])
open(sys.argv[2],'wb').write(d)
