"""A glass sculpture: three heavy rings of colored glass, linked around a stack of chrome balls. python glass.py [gpu] [width height samples seconds]"""
import sys; from kit import *
s=Scene()
c=Cam(9,24,(-.06,0,2.93))   # chosen from the floor lines of the picture; the rings' places and tilts were solved from their outlines
CHROME={"color":"#e9e7e4","metallic":1,"roughness":.015}
def glass(col): return {"color":col,"transmission":1,"roughness":.005,"ior":1.5}
GLOW={"color":"#000000","emission":"#ffffff","emission_strength":3}

# --- the rings: middle, the way the face looks, radius, color, and the thin lines of light: radius, height, from and to (degrees)
W=.9; TH=.66
RINGS={"Blue":((-.597,0,2.859),(-.53,-.362,.767),3.04,"#3a5fc6"),"Amber":((-.997,.95,2.965),(.298,-.505,.81),2.854,"#e27f12"),"Green":((.978,-1.35,2.475),(.387,-.367,.846),2.355,"#1aa257")}
def axes(n): n=norm(n); a=norm(cross(n,(0,0,1))); return a,cross(n,a),n
def bow(a,b,d,n=6):
    """From a to b along a gentle bow to the right: flat walls would repeat the room in patches, like a kaleidoscope."""
    L=math.dist(a,b); u=((b[0]-a[0])/L,(b[1]-a[1])/L); return [[a[0]+u[0]*L*t+u[1]*4*d*t*(1-t),a[1]+u[1]*L*t-u[0]*4*d*t*(1-t)] for t in(i/n for i in range(n))]
for k,(C,n,R,col) in RINGS.items():
    h=TH/2; b=.17; I=R-W   # a flat face, wide cut corners and a side, with crisp edges between them
    q=[[I,-h+b],[I+b,-h],[R-b,-h],[R,-h+b],[R,h-b],[R-b,h],[I+b,h],[I,h-b]]; d=[.02,0,.02,.02,.02,0,.02,.02]
    q=[p for m,p in enumerate(q) for p in(bow(p,q[(m+1)%8],d[m]) if d[m] else [p])]; q=q[-3:]+q[:-2]   # begins and ends in the middle of the inner side
    s.lathe(k+" ring",q,{**glass(col),"smooth_angle":18},C,frame(n),r=0,seg=512)
def line(k,r,h,a0,a1,rad=.008):
    """A thin line of light around a ring; 0 degrees is level, to the right, and they run against the clock."""
    C,n,R,_=RINGS[k]; a,b,m=axes(n); a=[-v for v in a] if sum(x*y for x,y in zip(a,c.right))<0 else a; b=cross(m,a); N=64
    pts=[[C[i]+r*(math.cos(t)*a[i]+math.sin(t)*b[i])+h*m[i] for i in range(3)] for t in(math.radians(a0+(a1-a0)*j/N) for j in range(N+1))]; s.tube(k+" light",pts,rad,GLOW,sides=8)
line("Green",2.355+.012,-.03,95,330); line("Blue",3.04-.05,.2,-10,75); line("Amber",2.854-.9+.05,.21,120,262)

# --- chrome
def ball(n,x,y,r,Y=0): p=c.at(x,y,Y,1); R=r*c.size(p); s.ball(n,R,CHROME,p,seg=96); return p,R
def foot(n,x,y,r):
    R=r/100
    for _ in range(20): p=c.at(x,y,R); R=r*c.size(p)
    s.ball(n,R,CHROME,(p[0],p[1],R),seg=96); return p,R
def neck(a,b,r):
    (p,R),(q,Q)=a,b; d=norm([y-x for x,y in zip(p,q)]); e=[x+R*.93*v for x,v in zip(p,d)]; f=[y-Q*.93*v for y,v in zip(q,d)]; L=math.dist(e,f); s.along("Neck",[[0,0],[r*1.5,0],[r,L*.35],[r,L*.65],[r*1.5,L],[0,L]],CHROME,e,d,r=.03,seg=48)
B=[ball("Top ball",606,147,59),ball("Second ball",606,245,34),ball("Third ball",606,316,32,-.3),ball("Middle ball",612,405,54,-.72),ball("Fourth ball",606,500,40,-.35),ball("Fifth ball",606,575,35),foot("Foot",606,674,63)]
for a,b,r in zip(B,B[1:],(.1,.1,.11,.16,.12,.12)): neck(a,b,r)
side=ball("Side ball",679,161,17); neck(B[0],side,.05)
foot("Left foot",353,706,61); foot("Right foot",864,736,44); ball("Green's ball",825,580,44,0); ball("Amber's ball",402,346,35,1.95); ball("Small ball",435,434,15,1.75)

# --- the studio: a white sheet sweeping down and on under the sculpture, in a grey room
SHEET={"color":"#eae8e4","roughness":.75}; ROOM={"color":"#85807a","roughness":.9}; YS=9.2; RS=3.2
x0,x1=c.at(118,300,YS,1)[0],c.at(1065,300,YS,1)[0]; top=c.at(600,83,YS,1)[2]
prof=[[YS,top],[YS,RS]]+[[YS-RS+RS*math.cos(t),RS-RS*math.sin(t)] for t in(math.pi/2*k/20 for k in range(1,21))]+[[YS-RS-.1,0],[-33,0]]; thick=[[y+.04,z] for y,z in prof[:2]]+[[YS-RS+(RS+.04)*math.cos(t),RS-(RS+.04)*math.sin(t)] for t in(math.pi/2*k/20 for k in range(1,20))]+[[-33,-.04]]
m=(x0+x1)/2; o=[[y,z+.02] for y,z in prof[::-1]]+[[y,z+.02] for y,z in thick]   # drawn from the side, stretched sideways
a=sum(p[0]*q[1]-q[0]*p[1] for p,q in zip(o,o[1:]+o[:1])); o=o if a>0 else o[::-1]
s.add("Sheet",{"extrusion":[[r5(y*S),r5(z*S)] for y,z in o],"height":r5((x1-x0)*S)},{"smooth_angle":40,**SHEET},(m,0,0),(90,0,90))
s.box("Floor",[60,60,.2],SHEET,(0,-8,-.1),bevel=0)
YR=c.at(600,523,0)[1]; s.box("Room wall",[60,.2,16],ROOM,(0,YR+.1,8),bevel=0)
for x in(-19,19): s.box("Side wall",[.2,60,16],ROOM,(x,-8,8),bevel=0)
s.box("Ceiling",[60,60,.2],{"color":"#5c5854","roughness":.9},(0,-8,16),bevel=0); s.box("Back wall",[60,.2,16],{"color":"#4a4744","roughness":.9},(0,-34,8),bevel=0); s.box("Doorway",[13,.2,8],{"color":"#030303","roughness":.9},(0,-33.8,5.5),bevel=0)
s.env={"sky":"studio","ambient":.12,"background":"#2a2927","show_sky":False,"sun_strength":0}
s.camera(c.pos,c.t,c.lens)
def pane(n,k,x,y,z,w,h,power):
    """A softbox at height z that shows as a white pane in ring k's face at this pixel."""
    C,m,_,_=RINGS[k]; m=norm(m); C=[a+b*TH/2 for a,b in zip(C,m)]; r=c.ray(x,y); q=sum((a-b)*v for a,b,v in zip(C,c.pos,m))/sum(a*b for a,b in zip(r,m)); p=[a+q*b for a,b in zip(c.pos,r)]
    g=2*sum(a*b for a,b in zip(r,m)); r=[a-g*b for a,b in zip(r,m)]; q=(z-p[2])/r[2]; s.light(n,[a+q*b for a,b in zip(p,r)],p,power,w,h,"#fffaf2")
pane("Window box","Amber",308,300,14.8,2.6,2.6,5); pane("Window box right","Green",512,445,14.6,1.5,1.5,3)
s.light("Front box",(0,-4,14.8),(0,0,2),10,7,3,"#fffaf2"); s.light("Cool side",(-15,-2,7),(0,5,4),20,2.5,8,"#cfe2ff"); s.light("Warm side",(15,-4,6),(0,2,1),11,2.5,8,"#ffd29c")
s.light("Streaks",(.3,5.2,14),(0,0,1.5),7,.45,.45,"#fffaf2")   # small and strong: it draws the colored streaks on the floor
if __name__=="__main__": a=sys.argv[1:]; s.run("glass",*(int(v) for v in a if v!="gpu"),device="gpu" if "gpu" in a else None)
