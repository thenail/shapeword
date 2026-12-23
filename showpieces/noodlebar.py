"""A ramen bar at night on a slab of street. python noodlebar.py [width height samples seconds]"""
import random,sys; from kit import *
s=Scene(); c=Cam(20.045,81.143,(2.814,2.806,2.307),yaw=-45.137); random.seed(4)
# x runs from the stools to the back wall, y from the right corner of the slab to the left
fx=euler((0,-1,0),(0,0,1),(-1,0,0)); fy=(90,0,0)                      # facing the stools; facing the side street
PX=lambda x,y,v:c.at(x,y,v,0); PY=lambda x,y,v:c.at(x,y,v,1); PZ=lambda x,y,v:c.at(x,y,v,2)
z1=lambda x,y:(600+x/3,y/3); z3=lambda x,y:(600+x/3,400+y/3)          # enlarged details the points were read from
CON={"color":"#303237","roughness":.75,"pattern":"noise","pattern_color":"#292b2f","pattern_scale":.12,"bump":.0008}; TIN={"color":"#8a8d9c","metallic":.6,"roughness":.45}
WALL={"color":"#837c7a","metallic":.55,"roughness":.5,"pattern":"noise","pattern_color":"#74695f","pattern_scale":.09}; DK={"color":"#303338","metallic":.6,"roughness":.5}; BLK={"color":"#1a1c20","metallic":.5,"roughness":.45}
STEEL={"color":"#a4a6ab","metallic":1,"roughness":.28}; BRASS={"color":"#8f733f","metallic":1,"roughness":.4}; RED={"color":"#6b0a10","roughness":.18}; REDD={"color":"#42070b","roughness":.35}
BEAM={"color":"#4a2c1a","roughness":.6}; CREAM={"color":"#cfc3ae","roughness":.6}; WHITE={"color":"#d9d2c4","roughness":.4}; NAVY={"color":"#14264f","roughness":.85}; SOOT={"color":"#141416","roughness":.35}
NEON={"color":"#c9fbff","emission":"#4fe3fa","emission_strength":3.6}; PAPER={"color":"#ffd9a8","emission":"#ff7f2a","emission_strength":1.9}
def wood(a=(92,60,40),v=14): k=random.uniform(-v,v); return {"color":"#%02x%02x%02x"%tuple(max(0,min(255,int(q+k*q/70))) for q in a),"roughness":.6}
def bend(P,w=.16,n=5):
    """Rounds the bends of a pipe."""
    out=[P[0]]
    for a,b,d in zip(P,P[1:],P[2:]):
        la,ld=math.dist(a,b),math.dist(b,d); k=min(w,la*.45,ld*.45); u=[j+(i-j)*k/la for i,j in zip(a,b)]; v=[j+(i-j)*k/ld for i,j in zip(d,b)]
        out+=[[(1-t)**2*x+2*t*(1-t)*y+t*t*z for x,y,z in zip(u,b,v)] for t in(i/n for i in range(n+1))]
    return out+[P[-1]]
def pipe(n,P,r,mat,w=.16): s.tube(n,bend(P,w),r,mat,sides=16)
def up(n,x,y,prof,mat,**k): s.lathe(n,prof,mat,(x,y,0),**{"r":.012,"seg":48,**k})
def block(n,a,b,mat,bevel=.02): s.box(n,[abs(q-p) for p,q in zip(a,b)],mat,[(p+q)/2 for p,q in zip(a,b)],bevel=bevel)
# the slab
block("Slab",(0,0,-.53),(7.08,7.03,0),CON,.04)
# back wall with its panels, and the plant room it stands on
W=6.2; block("Back wall",(W,.72,0),(W+.26,6.68,5.16),DK,.03)
for i in range(5):
    y0,y1=.76+i*1.18,.76+(i+1)*1.18
    for zz0,zz1 in((3.78,4.02),(4.05,5.1)) if False else ((2.6,3.98),(4.02,5.1)):
        block("Wall panel",(W-.04,y0+.02,zz0),(W+.01,y1-.02,zz1),WALL,.012)
        for y in(y0+.1,y1-.1):
            for z in(zz0+.1,zz1-.1): s.along("Bolt",disc(.022,0,.018),STEEL,(W-.04,y,z),(-1,0,0),seg=12,r=0)
block("Plant room",(4.3,1.0,0),(W,6.6,3.72),DK,.02); block("Plant room top",(4.28,.98,3.72),(W,6.62,3.78),{**DK,"color":"#3d3e44"},.015)
# corrugated roof, rising to the back
SL=math.atan(.184); X0,Z0=.82,3.76; zr=lambda x:Z0+.184*(x-X0); N=36; Y0,Y1=.66,6.28; top=[]
for k in range(N*8+1): top.append([Y0+(Y1-Y0)*k/(N*8),.045*math.cos(2*math.pi*k/8)])
s.ext("Roof",[[a,b-.022] for a,b in top]+[[a,b] for a,b in top[::-1]],3.42/math.cos(SL),{**TIN,"smooth_angle":75},(X0,0,Z0+.04),euler((0,1,0),(-math.sin(SL),0,math.cos(SL)),(math.cos(SL),0,math.sin(SL))),bevel=0)
def rafter(n,y,x0,x1,w,h,mat,dz=0): a,b=(x0,y,zr(x0)-h/2-.02+dz),(x1,y,zr(x1)-h/2-.02+dz); s.box(n,[math.dist(a,b),w,h],mat,[(i+j)/2 for i,j in zip(a,b)],(0,-math.degrees(SL),0),bevel=.015)
for y in(.8,2.6,4.4,6.12): rafter("Rafter",y,.86,4.2,.09,.14,BEAM)
s.box("Eave beam",[.09,5.6,.09],BLK,(.92,3.47,zr(.92)-.1),bevel=.015); s.along("Gutter",disc(.05,0,5.66),BLK,(.8,.64,Z0-.06),(0,1,0),seg=24); s.box("Middle purlin",[.1,5.5,.1],BEAM,(2.6,3.45,zr(2.6)-.21),bevel=.015); s.box("Lantern rail",[.05,5.3,.05],BEAM,(1.4,3.45,zr(1.4)-.17),bevel=.01)
# posts
for x,y in((.95,.87),(1.05,6.04)): up("Iron post",x,y,disc(.055,0,zr(x)-.12),{**DK,"color":"#4a4e56"},seg=32); up("Post foot",x,y,disc(.11,0,.03),DK)
for x,y in((2.25,.93),(4.2,.93),(2.25,6.02),(4.2,6.05)): s.box("Wood post",[.16,.16,zr(x)-.05],BEAM if y<2 else {"color":"#7a4322","roughness":.6},(x,y,(zr(x)-.05)/2),bevel=.015)
pipe("Side rail",[(.95,.87,2.95),(2.2,.93,3.08)],.045,DK); pipe("Curtain rail",[(2.25,.86,3.08),(4.2,.86,3.08)],.035,DK)
# bar: boarded front and side, red counters
block("Bar plinth",(1.66,1.05,0),(2.3,5.95,.1),DK,.01); block("Side plinth",(1.7,1.02,0),(4.15,1.5,.1),DK,.01); block("Bar core",(1.66,1.06,.1),(2.4,5.93,1.27),SOOT,0); block("Side core",(1.7,1.06,.1),(4.15,1.5,1.27),SOOT,0)
n=38
for i in range(n): w=4.95/n; y=1.0+w*(i+.5); s.box("Bar board",[.05,w-.012,1.17],wood(),(1.63,y,.685),bevel=.008)
n=20
for i in range(n): w=2.55/n; x=1.62+w*(i+.5); s.box("Side board",[w-.012,.05,1.17],wood(),(x,1.02,.685),bevel=.008)
block("Counter",(1.2,.84,1.27),(2.12,6.14,1.35),RED,.012); block("Shelf front",(1.98,1.0,1.35),(2.5,5.95,1.54),REDD,.01); block("Shelf",(1.94,.98,1.54),(2.56,5.98,1.6),RED,.012); block("Shelf return",(2.4,5.42,1.54),(4.1,5.98,1.6),RED,.012); block("Return front",(2.5,5.5,1.2),(4.1,5.95,1.54),REDD,.01)
block("Side counter",(2.33,.82,1.27),(4.35,1.5,1.35),RED,.012)
R=.3
pipe("Foot rail",[(1.3,.98,0),(1.3,.98,R),(1.3,5.77,R),(1.3,5.77,0)],.045,STEEL,.12)
for y in(.98,5.77): up("Rail foot",1.3,y,disc(.09,0,.025),STEEL)
for y in(2.6,4.2): pipe("Rail stay",[(1.3,y,0),(1.3,y,R)],.025,STEEL)
# stools
for x,y in((.87,5.02),(.84,3.48),(.8,1.98)):
    up("Stool seat",x,y,[[0,1.02],[.3,1.02],[.31,1.05],[.31,1.1],[.29,1.13],[0,1.13]],{"color":"#3a2012","roughness":.38},seg=64); up("Stool rim",x,y,disc(.27,.97,1.02),SOOT)
    for d in(-1,1): e=.24*d; pipe("Stool leg",[(x-.15,y+e*.75,1.0),(x-.3,y+e*1.1,.03),(x+.3,y+e*1.1,.03),(x+.15,y+e*.75,1.0)],.022,STEEL,.09)
    for d in(-1,1): pipe("Stool rung",[(x-.262*d,y-.25,.3),(x-.262*d,y+.25,.3)],.014,STEEL)
# lanterns
for i,(px,py) in enumerate(((281,360),(336,378),(389,395),(440,412),(493,430),(546,447),(597,463))):
    p=PX(px,py,1.4); y,z=p[1],p[2]; h=.29; w=.15; FR={"color":"#5a2f18","roughness":.55}
    s.box("Lantern paper",[2*w-.03,2*w-.03,2*h-.05],PAPER,(1.4,y,z),bevel=.004)
    for a in(-w,w):
        for b in(-w,w): s.box("Lantern edge",[.03,.03,2*h+.05],FR,(1.4+a,y+b,z),bevel=.004)
        for e in(-h,h): s.box("Lantern bar",[.026,2*w,.026],FR,(1.4+a,y,z+e),bevel=.004); s.box("Lantern bar",[2*w,.026,.026],FR,(1.4,y+a,z+e),bevel=.004)
    for k in range(1,9): s.box("Lantern rib",[2*w-.022,2*w-.022,.005],{"color":"#ffcf98","emission":"#ff8a30","emission_strength":1.5},(1.4,y,z-h+k*2*h/9),bevel=0)
    pipe("Lantern cord",[(1.4,y,z+h),(1.4,y,zr(1.4)-.15)],.007,SOOT)
# neon: glass tubes in planes
def tube(P,r=.022,closed=False): s.tube("Neon",P,r,NEON,sides=10,closed=closed)
def outline(P,w,n=6):
    """The loop around a stroke, as sign makers bend it."""
    q=smooth(P,n) if len(P)>2 else P; l=[];g=[]
    for i,(x,y) in enumerate(q):
        a,b=q[max(0,i-1)],q[min(len(q)-1,i+1)]; d=math.dist(a,b); nx,ny=-(b[1]-a[1])/d,(b[0]-a[0])/d; l.append([x+nx*w,y+ny*w]); g.append([x-nx*w,y-ny*w])
    def cap(p,a,b): d=math.dist(a,b); t=math.atan2(b[1]-a[1],b[0]-a[0]); return [[p[0]+w*math.cos(t+math.pi/2-k*math.pi/5),p[1]+w*math.sin(t+math.pi/2-k*math.pi/5)] for k in range(1,5)]
    return unloop(l+cap(q[-1],q[-2],q[-1])+g[::-1]+cap(q[0],q[1],q[0]))
RA=[[(.2,.92),(.82,.92)],[(.1,.64),(.86,.64),(.8,.36),(.58,.14),(.3,.04)]]; BAR=[[(.08,.5),(.92,.5)]]; ME=[[(.8,.96),(.62,.5),(.12,.05)],[(.24,.68),(.84,.2)]]; NN=[[(.1,.86),(.38,.7)],[(.92,.82),(.7,.36),(.14,.08)]]
def frame2(a,b,r=.06):
    q=[]
    for (x,y),t in(((b[0]-r,b[1]-r),0),((a[0]+r,b[1]-r),90),((a[0]+r,a[1]+r),180),((b[0]-r,a[1]+r),270)): q+=[[x+r*math.cos(math.radians(t+k*22.5)),y+r*math.sin(math.radians(t+k*22.5))] for k in range(5)]
    return q
SX=1.5; a=PX(305,197,SX); b=PX(570,272,SX); zb=zr(SX)+.1; zt=(a[2]+b[2])/2; yl,yr=a[1],b[1]                 # sign on the roof, reads towards -y
M=lambda q,x=SX:[[x,yl-u,v] for u,v in q]; L=yl-yr
tube(M(frame2((0,zb),(L,zt))),.024,True); H=zt-zb; cw=H*.8; CW=cw*1.45; gap=(L-4*CW)/5
for i,g in enumerate((RA,BAR,ME,NN)):
    for P in g: tube(M(outline([(gap+i*(CW+gap)+u*CW,zb+H*.11+v*cw) for u,v in P],.036)),.017,True)
for y in(yl,yr): s.box("Sign post",[.05,.05,H+.18],BLK,(SX+.07,y,zb+H/2-.04),bevel=.008); pipe("Sign strut",[(SX+.08,y,zt-.08),(SX+.85,y,zr(SX+.85)+.05)],.022,BLK)
for z in(zb,zt): s.box("Sign bar",[.03,L,.03],BLK,(SX+.07,(yl+yr)/2,z),bevel=.005)
HX=1.0; a=PX(210,322,HX); b=PX(245,428,HX); yl2,yr2=a[1],b[1]; hz0,hz1=b[2],a[2]                              # hanging sign at the left post
for d in(0,.13): tube([[HX+d,yl2-u,v] for u,v in frame2((0,hz0),(yl2-yr2,hz1),.05)],.016,True)
w=yl2-yr2; ch=(hz1-hz0-.1)/4
for i,g in enumerate((RA,[[(.5,.95),(.5,.05)]],ME,NN)):
    for P in g: tube([[HX,yl2-(.1*w+.8*w*u),hz1-.05-ch*(i+1)+ch*(.1+.8*v)] for u,v in(smooth(P,5) if len(P)>2 else P)],.012)
s.box("Hanging sign glass",[.1,w-.04,hz1-hz0-.04],{"color":"#9fc4d0","transmission":.9,"roughness":.05},(HX+.065,(yl2+yr2)/2,(hz0+hz1)/2),bevel=.02); pipe("Hanging sign arm",[(1.05,6.04,hz1-.12),(1.05,yl2-.1,hz1-.12)],.018,BLK); pipe("Hanging sign arm",[(1.05,6.04,hz0+.15),(1.05,yl2-.1,hz0+.15)],.018,BLK)
s.box("Side sign board",[1.8,.06,.62],{"color":"#3b2f28","roughness":.6},(3.22,.95,3.42),bevel=.01); Q=lambda P,f=z1,y=.86:[PY(*f(*p),y) for p in P]
tube(bend(Q([(475,1095),(330,1137),(330,1245),(480,1192)]),.07),.02); tube(bend(Q([(490,1088),(660,1035),(660,1135),(527,1175)]),.07),.02)
for e in(0,16): tube(smooth(Q([(338,1200+e),(378,1150+e),(425,1172+e),(462,1150+e)]),6),.013); tube(smooth(Q([(532,1115+e),(570,1082+e),(606,1122+e),(628,1078+e)]),6),.013)
for r in(26,36): tube(Q([(495+r*.72*math.cos(t*math.pi/12),1137+r*1.1*math.sin(t*math.pi/12)) for t in range(24)]),.013,True)
TY=.93
tube(bend(Q([(890,140),(890,30),(888,-85),(978,-115),(976,-265),(840,-222),(838,235),(972,190),(970,112),(918,122)],z3,TY),.06),.022); tube(Q([(918,95),(920,178)],z3,TY),.02)
tube(bend(Q([(965,-212),(940,-210),(942,-130),(890,-122)],z3,TY),.04),.018); tube(bend(Q([(890,-210),(888,-165),(842,-148)],z3,TY),.04),.018)
tube(bend(Q([(970,222),(972,425),(838,470),(836,335)],z3,TY),.08),.022); tube(Q([(905+(8+68*t/64)*.82*math.cos(-t*math.pi/12+.4),332+(8+68*t/64)*1.12*math.sin(-t*math.pi/12+.4)) for t in range(65)],z3,TY),.02)
# curtains
for i in range(4): x=2.42+i*.42; s.box("Curtain",[.39,.018,.42],NAVY,(x+.2,.86,2.85),(2*(-1)**i,0,0),bevel=.004)
# kitchen
block("Kitchen floor",(2.4,1.5,0),(4.3,5.9,.04),CREAM,0); block("Kitchen wall",(4.18,1.0,0),(4.28,6.0,3.2),CREAM,.01)
for i in range(30): s.box("Gable board",[.05,.158,.95],wood((150,78,38),10),(4.2,1.08+i*.165,3.66),bevel=.006)
for x in(2.45,2.62,2.79,2.96): pass
F=3.45
def yy(px,py): return PX(px,py,F)[1]
K=.4   # the kitchen floor behind the bar is raised
block("Kitchen base",(F+.05,1.12,.04),(4.17,4.0,.1+K),SOOT,0)
_at=len(s.o)
a,b=yy(620,480),yy(702,500); a,b=max(a,b),min(a,b); block("Stove",(F,b,.1),(4.16,a,1.42),{"color":"#a9a297","metallic":.5,"roughness":.35},.02); block("Stove top",(F-.02,b-.01,1.42),(4.16,a+.01,1.46),SOOT,.01); block("Oven window",(F-.02,b+.1,.45),(F+.02,a-.1,.98),SOOT,.01); pipe("Oven handle",[(F-.07,b+.08,1.07),(F-.07,a-.08,1.07)],.018,STEEL)
for k in range(5): s.along("Stove knob",disc(.045,0,.05),SOOT,(F,b+.14+k*(a-b-.28)/4,1.24),(-1,0,0),seg=24)
for u in(.27,.73):
    for v in(.28,.74): up("Burner",F+.7*v,b+(a-b)*u,[[.05,1.46],[.13,1.46],[.13,1.49],[.05,1.49],[.05,1.46]],BLK,seg=32)
up("Stock pot",F+.5,a-.22,[[0,1.49],[.17,1.49],[.17,1.8],[.15,1.8],[.15,1.52],[0,1.52]],STEEL); up("Small pot",F+.2,b+.2,[[0,1.49],[.12,1.49],[.12,1.66],[.105,1.66],[.105,1.52],[0,1.52]],STEEL)
e=yy(757,500); block("Worktop",(F,e,1.32),(4.16,b-.03,1.38),WHITE,.01); block("Cabinet shelf",(F,e,.75),(4.16,b-.03,.79),WHITE,.005); block("Cabinet base",(F,e,.1),(4.16,b-.03,.2),WHITE,.005); block("Cabinet back",(4.1,e,.1),(4.16,b-.03,1.32),CREAM,0)
for k in(.3,.72): up("Bowl",F+.25,e+(b-e)*k,[[0,.8],[.07,.8],[.14,.92],[.125,.92],[.06,.82],[0,.82]],WHITE); up("Bowl",F+.25,e+(b-e)*k,[[0,.86],[.08,.86],[.145,.98],[.13,.98],[.07,.88],[0,.88]],WHITE)
up("Utensil cup",F+.4,e+.15,[[0,1.38],[.07,1.38],[.07,1.55],[.06,1.55],[.06,1.4],[0,1.4]],STEEL)
for k in range(4): pipe("Utensil",[(F+.4+.02*k-.03,e+.15,1.4),(F+.4+.05*k-.08,e+.13+.03*k,1.72)],.01,SOOT)
g=yy(815,500); g=max(g,1.12); block("Fridge",(F-.05,g,.08),(4.16,e-.02,2.6),CREAM,.03); block("Fridge gap",(F-.056,g,1.62),(F,e-.02,1.635),SOOT,0); 
for z0,z1_ in((.95,1.55),(1.7,2.2)): pipe("Fridge handle",[(F-.05,e-.1,z0),(F-.11,e-.1,z0),(F-.11,e-.1,z1_),(F-.05,e-.1,z1_)],.018,SOOT,.03)
for q in list(s.o)[_at:]: s.o[q]["location"][2]=round(s.o[q]["location"][2]+K*S,5)
block("Prep table",(3.0,4.1,1.06),(4.1,5.35,1.12),STEEL,.01)
for x in(3.05,4.05):
    for y in(4.15,5.3): pipe("Table leg",[(x,y,.04),(x,y,1.06)],.025,STEEL)
p=PZ(480,481,1.12)
for k in range(4): up("Dark plate",p[0],p[1],[[0,1.12+k*.035],[.14,1.12+k*.035],[.23,1.15+k*.035],[.22,1.155+k*.035],[0,1.135+k*.035]],SOOT)
p=PZ(424,476,1.12)
for k in range(4): up("White plate",p[0],p[1],[[0,1.12+k*.04],[.12,1.12+k*.04],[.18,1.17+k*.04],[.17,1.175+k*.04],[0,1.135+k*.04]],WHITE)
# on the counter
def on(px,py,z=1.35): p=PZ(px,py,z); return p[0],p[1]
def bottle(px,py,z,col,cap,h=.26,r=.055): x,y=on(px,py,z); up("Bottle",x,y,[[0,z],[r,z],[r,z+h*.65],[r*.45,z+h*.85],[0,z+h*.85]],{"color":col,"roughness":.15}); up("Bottle cap",x,y,[[0,z+h*.85],[r*.5,z+h*.85],[r*.35,z+h],[0,z+h*1.12]],{"color":cap,"roughness":.4})
def shaker(px,py,z,col): x,y=on(px,py,z); up("Shaker",x,y,disc(.05,z,z+.15),{"color":col,"roughness":.2}); up("Shaker cap",x,y,[[0,z+.15],[.052,z+.15],[.045,z+.21],[0,z+.22]],WHITE)
def bowl(px,py,mat,top):
    x,y=on(px,py); z=1.35; up("Ramen bowl",x,y,[[0,z],[.08,z],[.09,z+.03],[.19,z+.17],[.175,z+.17],[.08,z+.05],[0,z+.05]],mat,seg=64); up("Broth",x,y,disc(.15,z+.1,z+.125),{"color":"#7a4a22","roughness":.15})
    for k in range(26): t=random.random()*6.28; r=.125*random.random()**.5; s.ball("Topping",random.uniform(.018,.032),{"color":random.choice(top),"roughness":.5},(x+r*math.cos(t),y+r*math.sin(t),z+.135),seg=12)
def sticks(px,py,a=0):
    x,y=on(px,py)
    for d in(-.015,.02): s.along("Chopstick",disc(.007,0,.34),{"color":"#c79a5c","roughness":.6},(x-.17*math.cos(a)+d*math.sin(a),y-.17*math.sin(a)+d*math.cos(a),1.36),(math.cos(a),math.sin(a),.001),seg=8,r=0)
def holder(px,py):
    x,y=on(px,py); z=1.35; up("Holder",x,y,[[0,z],[.06,z],[.06,z+.22],[.05,z+.22],[.05,z+.02],[0,z+.02]],{"color":"#5a3d44","metallic":.5,"roughness":.35})
    for k in range(9): t=k*.7; pipe("Chopsticks",[(x+.02*math.cos(t),y+.02*math.sin(t),z+.03),(x+.05*math.cos(t),y+.05*math.sin(t),z+.4+.02*(k%3))],.007,{"color":"#c79a5c","roughness":.6})
bottle(346,500,1.35,"#2a1512","#b3121a",.3,.06); shaker(359,503,1.35,"#7a3a1c"); bowl(380,519,SOOT,["#e8cf9f","#d9b98a","#f0e0c0"]); sticks(395,526,.1); holder(431,528); bowl(461,549,WHITE,["#b5682c","#c98a4a","#8f4d20","#dcae6a"]); sticks(478,555,.1); bottle(503,557,1.35,"#2a100c","#b3121a",.24,.055); holder(523,562); shaker(541,571,1.35,"#7a4a34"); bowl(553,582,SOOT,["#4a3320","#6e4a2a","#2f2a20"]); bottle(593,591,1.35,"#2a1512","#b3121a",.32,.055)
bottle(372,465,1.6,"#20100a","#2a1a12",.3,.06); 
for px in(581,591): x,y=on(px,543,1.6); up("Pepper mill",x,y,disc(.04,1.6,1.72),SOOT); up("Mill top",x,y,[[0,1.72],[.042,1.72],[.035,1.78],[0,1.79]],STEEL)
# on the back wall and the plant room roof
V=W-.04
def grille(n,a,b,face,depth,mat=STEEL,k=9):
    """A vent with slats. face 0: on the back wall; 1: on the side."""
    (u0,z0),(u1,z1_)=a,b; w=u1-u0; h=z1_-z0
    if face==0:
        block(n,(V-depth,u0,z0),(V,u1,z1_),mat,.012); block(n+" dark",(V-depth-.004,u0+.05,z0+.05),(V-depth+.02,u1-.05,z1_-.05),SOOT,0)
        for i in range(k): s.box(n+" slat",[.05,w-.1,.012],mat,(V-depth-.005,(u0+u1)/2,z0+.07+(h-.14)*i/(k-1)),(0,-35,0),bevel=0)
    else:
        y=depth; block(n+" frame",(u0,y,z0),(u1,1.02,z1_),mat,.012); block(n+" dark",(u0+.04,y-.004,z0+.04),(u1-.04,y+.02,z1_-.04),SOOT,0)
        for i in range(k): s.box(n+" slat",[w-.08,.05,.012],mat,((u0+u1)/2,y-.005,z0+.06+(h-.12)*i/(k-1)),(35,0,0),bevel=0)
a=PX(740,97,V-.12); b=PX(783,152,V-.12); grille("Wall vent",(b[1],b[2]),(a[1],a[2]),0,.12)
a=PX(645,78,V-.35); b=PX(681,138,V-.35); y0,y1,h0,h1=b[1],a[1],b[2],a[2]                                    # open duct
for A,B in(((y0,h0),(y1,h0+.04)),((y0,h1-.04),(y1,h1)),((y0,h0),(y0+.04,h1)),((y1-.04,h0),(y1,h1))): block("Duct side",(V-.35,A[0],A[1]),(V,B[0],B[1]),STEEL,.006)
block("Duct dark",(V-.05,y0,h0),(V-.01,y1,h1),SOOT,0)
for i in range(7): s.box("Duct slat",[.03,(y1-y0)*.55,.01],STEEL,(V-.07,y0+(y1-y0)*.5,h0+.08+(h1-h0-.16)*i/6),bevel=0)
p=PX(568,57,5.55); up("Flue",p[0],p[1],[[0,3.75],[.24,3.75],[.24,p[2]],[.215,p[2]],[.215,p[2]-.5],[0,p[2]-.5]],STEEL,seg=64)
for z in(p[2]-.55,p[2]-1.07): up("Flue band",p[0],p[1],[[.2,z],[.255,z],[.255,z+.035],[.2,z+.035],[.2,z]],STEEL)
for px,py,r,m in((597,100,.075,STEEL),(622,98,.095,BRASS)): p=PX(px,py,5.75); pipe("Elbow pipe",[(5.75,p[1],3.75),(5.75,p[1],p[2]),(V,p[1],p[2])],r,m,.24); up("Pipe band",5.75,p[1],[[.05,p[2]-.4],[r+.015,p[2]-.4],[r+.015,p[2]-.36],[.05,p[2]-.36]],m)
# air conditioner
AX=5.2; a=PX(785,147,AX); b=PX(890,272,AX); y1,y0=a[1],b[1]; z0,z1_=b[2],PX(890,172,AX)[2]; D=.62; AC={"color":"#a39c98","metallic":.6,"roughness":.4}
block("Air conditioner",(AX,y0,z0),(AX+D,y1,z1_),AC,.025); block("Conditioner lid",(AX-.02,y0-.02,z1_-.05),(AX+D+.02,y1+.02,z1_+.01),AC,.015)
for y in(y0+.15,y1-.15): block("Conditioner foot",(AX-.06,y-.07,3.78),(AX+D,y+.07,z0),DK,.015)
fyc=y0+(y1-y0)*.62; fz=(z0+z1_)/2-.02; fr=(z1_-z0)*.41
s.along("Fan well",[[0,0],[fr,0],[fr,.012],[0,.012]],SOOT,(AX,fyc,fz),(-1,0,0),seg=64,r=0); s.along("Fan hub",[[0,0],[.09,0],[.07,.03],[0,.04]],DK,(AX-.012,fyc,fz),(-1,0,0),seg=32)
for k in range(4):
    t=k*math.pi/2+.5; q=[[.07*math.cos(t-.4),.07*math.sin(t-.4)]]+[[fr*.93*math.cos(t+u*.12),fr*.93*math.sin(t+u*.12)] for u in range(0,8)]+[[.07*math.cos(t+.9),.07*math.sin(t+.9)]]; s.ext("Fan blade",q,.012,{"color":"#77706e","metallic":.4,"roughness":.45},(AX-.012,fyc,fz),fx,bevel=0)
G=fr*1.08
for i in range(25): z=fz-G+2*G*i/24; s.box("Fan guard",[.006,2*G,.006],AC,(AX-.045,fyc,z),bevel=0)
for i in range(13): s.box("Fan guard",[.006,.006,2*G],AC,(AX-.045,fyc-G+2*G*i/12,fz),bevel=0)
for u,v,h,w in((0,-G,.03,2*G),(0,G,.03,2*G)): s.box("Guard edge",[.05,w,h],AC,(AX-.025,fyc,fz+v),bevel=.005)
for d in(-G,G): s.box("Guard edge",[.05,.03,2*G],AC,(AX-.025,fyc+d,fz),bevel=.005)
for k in range(4): s.box("Conditioner slot",[.012,.2,.018],WHITE,(AX-.004,y0+.19,z0+.14+k*.13),bevel=.003)
s.box("Conditioner badge",[.012,.2,.09],DK,(AX-.004,y0+.18,z1_-.2),bevel=.004); s.box("Conditioner valve box",[.26,.08,.36],AC,(AX+.36,y0-.03,z0+.68),bevel=.02)
for i,(r,m) in enumerate(((.045,STEEL),(.032,STEEL),(.024,BRASS))): d=.42-.13*i; zz=z0+.62-.15*i; pipe("Coolant pipe",[(AX+.3,y1,zz),(AX+.3,y1+d,zz),(AX+.3,y1+d,3.76)],r,m,.12); up("Pipe collar",AX+.3,y1+d,disc(r+.02,3.77,3.82),m)
# side street: pipes, conduits and boxes
for px,py,h in((848,677,3.42),(864,670,3.55)): x=PZ(px,py,0)[0]; pipe("Downpipe",[(x,.8,0),(x,.8,h),(x,1.15,h+.05)],.075,{**STEEL,"color":"#6f757e"},.2); [up("Pipe clamp",x,.8,disc(.095,z,z+.05),DK) for z in(0,1.4,2.6)]
CY_=.9; T=lambda P,r,m,w=.14:pipe("Conduit",[PY(*p,CY_) for p in P],r,m,w)
def j(P): return [z1(*p) for p in P]
T(j([(922,708),(985,715),(1060,700),(1095,750),(1095,960)]),.035,STEEL); T(j([(922,738),(1000,755),(1060,770),(1060,965)]),.035,STEEL); T(j([(918,768),(990,785),(1010,820),(1003,1390)]),.028,BRASS); T(j([(930,632),(965,650),(968,730)]),.016,BRASS)
for x in(1055,1090): T(j([(x,1065),(x,1420)]),.035,STEEL)
T([z3(1003,495),z3(1003,330),z3(1090,300)],.045,STEEL); T([z3(1085,300),z3(1085,520),z3(1072,560)],.04,BRASS)
for (px0,py0),(px1,py1),m in(((942,325),(973,355),BRASS),((942,404),(968,425),DK),((930,465),(963,497),DK)): a=PY(px0,py0,.8); b=PY(px1,py1,.8); block("Junction box",(a[0],.8,b[2]),(b[0],1.0,a[2]),m,.015)
a=PY(876,325,.95); b=PY(920,354,.95); grille("Side vent",(a[0],3.2),(b[0],3.5),1,.95,DK,8)
a=PZ(903,640,.0); x0,x1=5.18,6.05; grille("Street unit",(x0,.32),(x1,.98),1,.6,STEEL,11); pipe("Unit pipe",[(x0,.8,.72),(x0-.28,.8,.72),(x0-.28,.8,0)],.07,BRASS,.16); up("Unit pipe foot",x0-.28,.8,disc(.1,0,.04),BRASS)
# night around it
s.add("Street",{"shape":"plane","size":14},{"color":"#0f1721","roughness":.3},(0,0,-.62))
s.env={"sky":"studio","ambient":.11,"background":"#17212d","show_sky":False,"sun_strength":0}
s.camera(c.pos,c.t,c.lens)
s.light("Moon",(-1,24,13),(3,3,3),170,7,6,"#cdd6ea"); s.light("Street cool",(-14,-4,9),(2,3,1),24,8,8,"#93abd6"); s.light("Side cool",(6,-14,8),(4,2,2),20,8,6,"#8fa8d0")
s.light("Kitchen lamp",(3.0,3.4,3.35),(3.0,3.4,0),1.5,1.2,4.2,"#ffc48a"); s.light("Counter glow",(1.4,3.4,2.45),(1.6,3.4,0),.9,.2,4.6,"#ffa955"); s.light("Lantern spill",(1.1,3.4,2.4),(-1,3.4,-1),1.8,.3,4.4,"#ff9a48")
s.light("Wall warm",(3.6,4.2,6.3),(6.2,3.8,4.4),2.2,1.2,3,"#ffb98a"); s.light("Roof neon glow",(1.35,(yl+yr)/2,zb+.35),(.9,(yl+yr)/2,3.5),.8,.5,L,"#4fe0ff"); s.light("Side neon glow",(3.2,.7,3.4),(3.2,1.2,3.3),.18,1.5,.3,"#4fe0ff"); s.light("Tall neon glow",(5.3,.55,2.1),(5.3,1.4,2.0),.8,.6,1.9,"#4fe0ff"); s.light("Tall neon street",(5.3,.6,1.8),(5.3,-1.5,-.6),1.2,.6,1.6,"#4fe0ff")
if __name__=="__main__": s.run("noodlebar",*(int(v) for v in sys.argv[1:5]))
