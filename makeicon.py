import struct,sys
W,H=48,28
# 0 grey 1 black 2 white 3 blue : a drawer window with two arrows
g=[[0]*W for _ in range(H)]
def box(x0,y0,x1,y1,c):
    for y in range(y0,y1+1):
        for x in range(x0,x1+1): g[y][x]=c
box(2,2,45,25,1);box(3,3,44,24,2);box(3,3,44,6,3);box(5,8,22,22,0);box(25,8,42,22,0)
def arrow(x,y,d):
    for i in range(6):
        for k in range(-i//1,i+1):
            yy=y+k//1; xx=x+(5-i)*d
            if abs(k)<=i//1 and 0<=yy<H: g[yy][xx]=3
    box(min(x,x-8*d),y-1,max(x,x-8*d),y+1,3)
arrow(29,12,1); arrow(18,18,-1)
def planes():
    o=b''
    for p in(0,1):
        for r in g:
            v=0
            for c in r: v=v<<1|(c>>p&1)
            o+=v.to_bytes(W//8,'big')
    return o
img=struct.pack('>hhhhhIBBI',0,0,W,H,2,1,3,0,0)+planes()
gad=struct.pack('>IhhhhHHHIIIiIHI',0,0,0,W,H,5,1,1,1,0,0,0,0,0,1)
do=struct.pack('>HH',0xE310,1)+gad+struct.pack('>BBIIiiIII',3,0,0,0,-2**31,-2**31,0,0,16384)
open(sys.argv[1],'wb').write(do+img)
