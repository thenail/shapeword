"""A lunar lander on a lit pad. python lander.py [width height samples seconds]"""
import sys; from kit import *
YAW=33; O=(.06,-.85); s=Scene(YAW); c=Cam(8.288,35.355,(0,0,2.333)); cy,sy=math.cos(s.yaw),math.sin(s.yaw)
_add=s.add                                              # the ship's own axes: x to the engines, -y to the near side, from its middle
def add(n,make,mat,at=(0,0,0),rot=(0,0,0),world=False,**k):
    if not world: at=(at[0]+O[0]*cy+O[1]*sy,at[1]-O[0]*sy+O[1]*cy,at[2])
    return _add(n,make,mat,at,rot,world,**k)
s.add=add
def loc(p): dx,dy=p[0]-O[0],p[1]-O[1]; return [dx*cy+dy*sy,-dx*sy+dy*cy,p[2]]
E=loc(c.pos)
def hit(px,py,p0,n):
    """Where the sight line through this pixel of the picture meets the plane."""
    r=c.ray(px,py); r=[r[0]*cy+r[1]*sy,-r[0]*sy+r[1]*cy,r[2]]; t=sum((a-b)*k for a,b,k in zip(p0,E,n))/sum(a*b for a,b in zip(r,n)); return [a+t*b for a,b in zip(E,r)]
zo=lambda x,y:(300+x/3,160+y/3)                          # the enlarged detail the points were read from
D1={"color":"#565962","metallic":.9,"roughness":.36}; D2={"color":"#33353c","metallic":.85,"roughness":.4}; BL={"color":"#17181c","metallic":.5,"roughness":.4}; BR={"color":"#766a60","metallic":.9,"roughness":.42}
CU={"color":"#a5694b","metallic":1,"roughness":.3}; ST={"color":"#747173","metallic":1,"roughness":.3}; CR={"color":"#cfd3da","metallic":1,"roughness":.14}
CY={"color":"#4fe6f5","emission":"#22cfe8","emission_strength":1.7}; WA={"color":"#ffd79a","emission":"#ffb14e","emission_strength":1.9}; BG={"color":"#1a48c0","transmission":.6,"roughness":.05,"emission":"#0f2f9c","emission_strength":.22}; RG={"color":"#8e0713","transmission":.7,"roughness":.05,"emission":"#4a0006","emission_strength":.15}
AZ=3.36; AP=1.46; T=AP/math.cos(math.pi/8)
def octa(n,prof,mat,y=0,z=AZ,d=(1,0,0),**k):
    """An eight-sided body along the ship, given by the distance to its flat sides."""
    x=frame(d,(0,math.cos(math.pi/8),math.sin(math.pi/8))); s.lathe(n,[[a/math.cos(math.pi/8),b] for a,b in prof],mat,(0,y,z),x,seg=8,**{"r":.02,**k})
def ax(n,prof,mat,y,z,seg=80,**k): s.lathe(n,prof,mat,(0,y,z),frame((1,0,0),(0,1,0)),seg=seg,**{"r":.015,**k})
octa("Nose body",[[0,-2.5],[.95,-2.5],[1.46,-2.0],[1.46,-.3],[0,-.3]],D1); octa("Rib",[[0,-.32],[1.53,-.32],[1.53,-.12],[0,-.12]],D2); octa("Aft body",[[0,-.14],[1.38,-.14],[1.38,1.9],[1.1,2.2],[0,2.2]],D2)
q=.70710678
SIDE=((0,-AP,AZ),(0,-1,0)); UP=((0,-AP*q,AZ+AP*q),(0,-q,q)); LOW=((0,-AP*q,AZ-AP*q),(0,-q,-q)); nx,nr=-.51/math.hypot(.51,.5),.5/math.hypot(.51,.5)*1.0
nx,nr=-.714,.700
NS=((-2.0,-AP,AZ),(nx,-nr,0)); NU=((-2.0,-AP*q,AZ+AP*q),(nx,-nr*q,nr*q)); NL=((-2.0,-AP*q,AZ-AP*q),(nx,-nr*q,-nr*q)); NT=((-2.0,0,AZ+AP),(nx,0,nr))
def onplane(face,P,z=True):
    p0,n=face; Z=norm(n); x=(1,0,0) if abs(Z[0])<.5 else ((nr,-nx*0,0) if False else cross((0,0,1),Z)); d=sum(a*b for a,b in zip(x,Z)); X=norm([a-d*b for a,b in zip(x,Z)]); Y=cross(Z,X); q=[]
    for a in P: h=hit(*(zo(*a) if z else a),p0,Z); v=[i-j for i,j in zip(h,p0)]; q.append([sum(i*j for i,j in zip(v,X)),sum(i*j for i,j in zip(v,Y))])
    return p0,X,Y,Z,q
def plate(n,face,P,h,mat,lift=0,z=True,grow=0,bevel=.015):
    p0,X,Y,Z,q=onplane(face,P,z); m=[sum(v[i] for v in q)/len(q) for i in(0,1)]
    if grow: q=[[v[i]+(v[i]-m[i])/math.dist(v,m)*grow for i in(0,1)] for v in q]
    s.ext(n,q,h,mat,[a+b*(lift-.01) for a,b in zip(p0,Z)],euler(X,Y,Z),bevel=bevel)
def line(n,face,P,mat,r=.013,lift=.012,z=True):
    p0,X,Y,Z,q=onplane(face,P,z); s.tube(n,[[p0[i]+v[0]*X[i]+v[1]*Y[i]+Z[i]*lift for i in range(3)] for v in q],r,mat,sides=8,smooth=False)
# nose panels, each on a slightly larger copper edge
for n,f,P in(("Side",NS,[(445,575),(588,535),(590,815),(445,780)]),("Upper",NU,[(345,345),(455,255),(578,465),(432,512)]),("Lower",NL,[(425,830),(580,870),(480,1055),(355,965)]),("Top",NT,[(240,195),(418,218),(320,315),(182,303)])):
    plate(n+" nose edge",f,P,.035,CU,grow=.022,bevel=.008); plate(n+" nose panel",f,P,.05,D1 if n!="Lower" else D2)
for P in([(525,225),(690,205),(750,262),(705,332),(590,335)],[(738,205),(850,195),(880,245),(765,258)],[(600,355),(700,345),(770,435),(645,450)],[(790,285),(870,265),(940,420),(850,430)]): plate("Shoulder panel",UP,P,.045,{**D1,"color":"#6b6f79"})
for P in([(525,225),(585,342),(705,335),(748,265)],[(732,205),(760,262),(850,250)],[(598,360),(640,455),(768,440)],[(775,295),(845,435),(935,425)]): line("Shoulder light",UP,P,CY)
plate("Side plate",SIDE,[(630,488),(1055,445),(1060,825),(630,850)],.02,BR)
for P in([(685,525),(823,505),(823,798),(685,818)],[(850,503),(950,492),(1000,780),(850,797)]): plate("Side panel",SIDE,P,.06,BR)
for P in([(665,600),(665,520),(825,498)],[(838,560),(838,497),(950,486)],[(665,780),(665,826),(830,805)],[(838,765),(838,804),(940,792)]): line("Side light",SIDE,P,CY,lift=.022)
plate("Belly panel",LOW,[(615,965),(665,886),(805,870),(755,985),(605,1005)],.045,BL); plate("Belly panel",LOW,[(560,1080),(598,1024),(728,1010),(695,1066)],.045,BL)
for P in([(605,965),(660,878),(800,862)],[(825,860),(757,980)],[(540,1085),(590,1015),(735,1000),(705,1070)]): line("Belly light",LOW,P,CY)
plate("Aft shoulder edge",UP,[(1055,275),(1175,268),(1240,365),(1090,372)],.05,CU,grow=.02); plate("Aft shoulder panel",UP,[(1055,275),(1175,268),(1240,365),(1090,372)],.07,D1); line("Aft light",UP,[(1070,283),(1175,275)],CY,lift=.07); line("Aft light",UP,[(1070,300),(1175,292),(1215,365)],CY,lift=.07)
# round window in the nose
def nose(n,prof,mat,**k): s.lathe(n,prof,mat,(-2.48,0,3.32),frame((-1,0,0),(0,1,0)),seg=120,**{"r":.02,**k})
nose("Window collar",[[0,0],[.98,0],[.98,.06],[.9,.14],[.72,.14],[.72,.1],[0,.1]],D2); nose("Window copper",[[.6,.1],[.74,.1],[.74,.2],[.7,.24],[.62,.24],[.6,.18],[.6,.1]],CU); nose("Window rim",[[.55,.1],[.62,.1],[.62,.26],[.57,.28],[.55,.1]],BL)
g=[[.6*math.cos(k*math.pi/24),.18+.3*math.sin(k*math.pi/24)] for k in range(13)]; nose("Window",[[0,.1],[.6,.1]]+g,{"color":"#05070c","roughness":.03,"ior":1.7},r=0)
for k in range(6): a=math.radians(90+60*k); s.ball("Window light",.035,CY,(-2.62,-.83*math.cos(a),3.32+.83*math.sin(a)),seg=12)
def up(n,x,y,prof,mat,**k): s.lathe(n,prof,mat,(x,y,0),**{"r":.02,"seg":80,**k})
tz=AZ+AP
up("Beacon base",-1.35,0,[[0,tz-.02],[.43,tz-.02],[.43,tz+.06],[.36,tz+.12],[0,tz+.12]],CU); up("Beacon ring",-1.35,0,disc(.3,tz+.1,tz+.16),CR); up("Beacon",-1.35,0,[[0,tz+.14],[.27,tz+.14],[.31,tz+.2],[.31,tz+.28],[.26,tz+.34],[0,tz+.34]],BG,r=.03)
up("Turret",.98,0,[[0,tz-.15],[.78,tz-.15],[.78,tz+.02],[.56,tz+.24],[0,tz+.24]],D2); up("Turret copper",.98,0,[[0,tz+.22],[.48,tz+.22],[.48,tz+.3],[.43,tz+.34],[0,tz+.34]],CU); up("Turret top",.98,0,[[0,tz+.32],[.35,tz+.32],[.35,tz+.4],[.29,tz+.45],[.22,tz+.45],[.22,tz+.42],[0,tz+.42]],D1); up("Turret light",.98,0,disc(.2,tz+.41,tz+.44),CY)
up("Sensor",-1.4,-.05,[[0,1.6],[.36,1.6],[.5,1.68],[.5,1.9],[0,1.92]],{"color":"#0e1118","roughness":.08,"metallic":.3})
for k in range(9): a=math.radians(-160+k*17); s.box("Sensor glass",[.02,.12,.13],{"color":"#e8c98a","emission":"#d8a860","emission_strength":.5} if k%3 else BG,(-1.4+.5*math.cos(a),-.05+.5*math.sin(a),1.79),(0,0,math.degrees(a)),bevel=0)
# engine pods, three on each side
def bell(y,z,x=2.5,k=1):
    ax("Bell neck",[[0,x-.1],[.2*k,x-.1],[.2*k,x+.02],[.12*k,x+.05],[.12*k,x+.12],[0,x+.12]],ST,y,z); x+=.1
    ax("Bell",[[0,x],[.13*k,x],[.17*k,x+.1],[.36*k,x+.42],[.4*k,x+.45],[.36*k,x+.45],[.1*k,x+.05],[0,x+.05]],ST,y,z)
    p=[[.34*k,x+.44]]
    for i in range(7): r0=(.385+.021*i)*k; h=x+.45+i*.085; p+=[[r0,h],[r0+.035*k,h+.02],[r0+.035*k,h+.055],[r0,h+.075]]
    p+=[[.5*k,x+1.05],[.47*k,x+1.05],[.33*k,x+.46],[.34*k,x+.44]]; ax("Bell ribs",p,ST,y,z,r=.008,seg=96)
for m in(-1,1):
    y=1.9*m; z=3.47
    ax("Pod cap",[[0,.25],[.5,.25],[.57,.33],[.57,.8],[0,.8]],D2,y,z); ax("Pod ring",disc(.565,.8,.83),CU,y,z)
    for a0 in((-25,205),): s.lathe("Pod shell",[[0,.82],[.5,.82],[.5,1.75],[0,1.75]],BR,(0,y,z),frame((1,0,0),(0,1,0)),seg=80,r=.01)
    ax("Pod band",disc(.53,1.62,1.8),D2,y,z); ax("Pod copper",[[0,1.8],[.55,1.8],[.55,2.02],[.53,2.03],[.53,2.06],[.56,2.07],[.56,2.28],[0,2.28]],CU,y,z); ax("Pod end",[[0,2.28],[.54,2.28],[.54,2.4],[.44,2.45],[0,2.45]],BL,y,z); bell(y,z)
    for w,yy,zz in(("Upper",1.42*m,4.4),("Lower",1.42*m,2.58)):
        octa(w+" pod",[[0,.6],[.3,.6],[.47,.82],[.47,2.0],[0,2.0]],D2 if w=="Lower" else {**D2,"color":"#484a52"},yy,zz,r=.012); ax(w+" pod copper",[[0,1.98],[.45,1.98],[.45,2.12],[.43,2.13],[.43,2.16],[.45,2.17],[.45,2.26],[0,2.26]],CU,yy,zz); ax(w+" pod end",[[0,2.26],[.42,2.26],[.42,2.36],[.34,2.4],[0,2.4]],BL,yy,zz); bell(yy,zz,2.42,.96)
        s.tube("Fuel line",[[2.1,yy*1.1,zz-.42 if w=="Upper" else zz+.42],[2.55,yy*1.12,(zz+3.47)/2],[2.85,1.75*m,3.47+(.2 if w=="Upper" else -.2)]],.022,CR,sides=8)
# window with a blue cell in the near pod, and the red lamp
s.box("Cell window",[.72,.06,.36],{"color":"#0d0f16","roughness":.12,"metallic":.4},(1.24,-2.385,3.47),bevel=.03); s.lathe("Blue cell",[[0,.98],[.15,.98],[.17,1.02],[.17,1.44],[.15,1.48],[0,1.48]],{"color":"#2f6fe8","roughness":.12,"emission":"#1f5fe0","emission_strength":.7},(0,-2.36,3.47),frame((1,0,0),(0,1,0)),seg=48,r=.01); s.lathe("Cell end",disc(.165,.94,.985),CY,(0,-2.36,3.47),frame((1,0,0),(0,1,0)),seg=48,r=.01)
for z in(3.29,3.65): s.box("Cell edge",[.76,.05,.025],CR,(1.24,-2.38,z),bevel=.005)
s.box("Lamp plate",[.66,.1,1.0],BR,(.28,-1.45,3.42),bevel=.03); ax("Red lamp",[[0,-.12],[.26,-.12],[.32,-.04],[.32,.3],[0,.3]],RG,-1.88,3.44,seg=16,r=.02); ax("Red core",disc(.17,-.02,.28),{"color":"#ff2a2a","emission":"#a00010","emission_strength":.2},-1.88,3.44)
z2=lambda x,y:(660+x/2.5,160+y/2.5)
PU=((0,-1.42-.47*q,4.4+.47*q),(0,-q,q)); inv=lambda P:[z2(*a) for a in P]
plate("Button plate",PU,inv([(275,165),(380,152),(428,238),(320,250)]),.03,CU,z=False); plate("Pod lid",PU,inv([(390,145),(455,138),(505,232),(440,242)]),.035,D1,z=False)
h=hit(*z2(350,198),*PU); s.along("Blue button ring",[[0,0],[.13,0],[.13,.06],[.1,.08],[0,.08]],CR,h,(0,-q,q),r=.01); s.ball("Blue button",.1,BG,[a+b*.06 for a,b in zip(h,(0,-q,q))],seg=24)
# pipes over the near side
def surf(x,y,lift):
    a=hit(*zo(x,y),(0,-AP-lift,0),(0,-1,0))
    return a if a[2]<AZ+.62+lift*.41 else hit(*zo(x,y),[p+n*lift for p,n in zip(*UP)],UP[1])
def pipe(n,P,r,mat,lift=.12): s.tube(n,[[round(v,4) for v in p] for p in smooth3([surf(x,y,lift) for x,y in P])],r,mat,sides=14)
def smooth3(P,k=.35,n=4):
    """Rounds the bends of a pipe."""
    out=[P[0]]
    for a,b,d in zip(P,P[1:],P[2:]):
        la,ld=math.dist(a,b),math.dist(b,d); w=min(.16,la*k,ld*k); u=[j+(i-j)*w/la for i,j in zip(a,b)]; v=[j+(i-j)*w/ld for i,j in zip(d,b)]
        out+=[[(1-t)**2*x+2*t*(1-t)*y+t*t*z for x,y,z in zip(u,b,v)] for t in(i/n for i in range(n+1))]
    return out+[P[-1]]
pipe("Copper pipe",[(625,630),(715,632),(790,558),(930,545),(1005,440),(965,350)],.05,CU); pipe("Copper pipe",[(625,718),(725,712),(795,755),(935,745),(1000,850),(1040,925),(1090,960),(1175,957)],.045,CU)
pipe("Copper pipe",[(895,215),(855,150),(800,140)],.055,CU); pipe("Pipe sleeve",[(962,352),(893,212)],.1,D2); pipe("Pipe sleeve",[(810,140),(680,126)],.1,D2)
for P in([(968,365),(955,338)],[(900,226),(887,200)]): pipe("Sleeve ring",P,.115,CU)
for P in([(890,592),(960,580),(1030,510),(1095,400),(1160,385),(1340,370),(1385,312)],[(890,632),(960,620),(1040,545),(1110,440),(1170,420),(1380,412)],[(890,680),(960,680),(1030,730),(1110,815),(1200,815),(1340,800)],[(890,712),(950,715),(1010,780),(1050,870),(1110,912),(1175,908)]): pipe("Steel pipe",P,.036,ST,.14)
pipe("Hose",[(870,155),(960,170),(1010,230),(1095,390)],.07,D2,.1); pipe("Hose",[(1115,430),(1112,800)],.05,D2,.12)
for y in(908,957): pipe("Pipe end",[(1130,y),(1180,y)],.055,CU,.14)
for y in(630,718): pipe("Pipe clamp",[(618,y),(705,y)],.065,D1)
a=surf(850,660,.1); s.box("Pipe hub",[.27,.24,.46],D2,a,bevel=.08)
s.tube("Chin pipe",smooth3([hit(*zo(x,y),(0,-.95,0),(0,-1,0)) for x,y in((315,1080),(400,1112),(560,1115),(690,1105),(790,1060))]),.06,CU,sides=14); a=hit(*zo(240,1055),(0,-.6,0),(0,-1,0)); s.box("Chin block",[.42,.5,.4],D2,a,(0,0,0),bevel=.1)
s.box("Side box",[.52,.55,1.05],D2,(.02,-1.5,2.33),bevel=.08); s.box("Side box lid",[.34,.06,.66],D1,(.04,-1.79,2.35),bevel=.02); s.box("Belly frame",[3.4,1.6,.5],BL,(.2,0,2.0),bevel=.1)
s.tube("Belly pipe",[[.3,-1.2,1.95],[.7,-1.3,1.8],[1.1,-1.2,1.85]],.05,CU)
# legs
def rod(n,a,b,r,mat,**k): s.along(n,disc(r,0,math.dist(a,b)),mat,a,[j-i for i,j in zip(a,b)],**{"seg":32,**k})
def mix(a,b,t): return [i+(j-i)*t for i,j in zip(a,b)]
def leg(hx,fx,fy,m):
    d=1 if fx>hx else -1; H=[hx,2.05*m,2.27]; A=[fx,fy,.62]; y=m
    s.along("Hip",[[0,0],[.33,0],[.33,.5],[.4,.55],[.4,1.1],[.36,1.14],[0,1.14]],D2,(hx,1.2*m,2.27),(0,m,0),seg=80); s.along("Hip copper",[[.13,0],[.24,0],[.24,.04],[.2,.06],[.13,.04],[.13,0]],CU,(hx,2.32*m,2.27),(0,m,0),seg=64,r=.01); s.along("Hip cap",disc(.12,0,.05),CU,(hx,2.32*m,2.27),(0,m,0),seg=48)
    K=mix(H,A,.56); rod("Thigh",mix(H,A,.1),mix(H,A,.55),.17,D2); rod("Thigh end",mix(H,A,.12),mix(H,A,.17),.185,CU); rod("Knee",mix(H,A,.53),mix(H,A,.62),.2,CU); rod("Knee ring",mix(H,A,.5),mix(H,A,.525),.19,ST)
    u=norm([j-i for i,j in zip(K,A)]); X=norm(cross((0,1,0),u)); s.add("Shin",{"shape":"box","dimensions":[.022,.026,round(math.dist(K,A)*.95*S,5)],"bevel":.004},D1,mix(K,A,.52),euler(X,cross(u,X),u))
    J=[H[0]+d*.72,H[1]-.02*m,H[2]-.04]; Q=[A[0]+d*.02,A[1],A[2]+.16]; rod("Damper",J,mix(J,Q,.62),.145,D1); rod("Damper top",mix(J,Q,-.03),mix(J,Q,.03),.155,ST); rod("Damper chrome",mix(J,Q,.6),mix(J,Q,.64),.15,CR); rod("Damper copper",mix(J,Q,.64),mix(J,Q,.71),.13,CU); rod("Damper rod",mix(J,Q,.7),mix(J,Q,.95),.065,CR); rod("Damper foot",mix(J,Q,.92),Q,.1,D1)
    rod("Bracket",[H[0]+d*.2,H[1],H[2]+.02],[J[0]+d*.02,J[1],J[2]+.02],.09,D2); I=mix(H,J,.5); I2=mix(K,Q,.18); rod("Inner rod",[I[0],I[1]-.02,I[2]-.1],mix(I,I2,.4),.1,ST); rod("Inner chrome",mix(I,I2,.38),I2,.05,CR); rod("Thin rod",[I[0]-d*.12,I[1]-.14*m,I[2]-.2],[I2[0],I2[1]-.12*m,I2[2]],.025,CR)
    for e,w,mt in((-.17,.13,CU),(.04,.13,CU),(-.04,.08,D1)): s.along("Ankle",disc(.21,0,w),mt,(A[0],A[1]+e*m,A[2]),(0,m,0),seg=64)
    if m>0: s.along("Ankle bolt",[[0,0],[.13,0],[.13,.05],[.09,.08],[0,.05]],CR,(A[0],A[1]-.17,A[2]),(0,-1,0),seg=48)
    s.along("Ankle bolt",[[0,0],[.13,0],[.13,.05],[.09,.08],[0,.05]],CR,(A[0],A[1]+.17*m,A[2]),(0,m,0),seg=48)
    up("Foot",fx,fy,[[0,.0],[.52,.0],[.54,.04],[.54,.1],[.5,.13],[.37,.14],[.37,.18],[.43,.19],[.43,.25],[.36,.26],[.36,.3],[.45,.31],[.46,.35],[.46,.4],[.43,.43],[0,.43]],ST,r=.012,seg=96)
leg(-1.05,-2.61,-2.18,-1); leg(1.07,3.08,-2.25,-1); leg(-1.05,-3.1,2.21,1); leg(1.07,2.75,2.25,1)
# landing pad
W={"world":True}; ang=lambda k:math.radians(-112.5-4.131+45*k); pad=lambda R:[[R*math.cos(ang(k)),R*math.sin(ang(k))] for k in range(8)]; PC=(.078,-.997)
s.ext("Pad",pad(6.45),.3,{"color":"#45464f","metallic":.55,"roughness":.42},(*PC,-.3),bevel=.03,**W); s.ext("Pad light",pad(6.2),.03,WA,(*PC,-.012),bevel=0,holes=[pad(6.08)],**W)
g=lambda x,y:c.at(x,y,0)
def crack(P,mat,w,h):
    for a,b in zip(P,P[1:]):
        a,b=g(*a),g(*b); s.box("Pad light line" if mat is WA else "Pad seam",[math.dist(a,b)+w*.6,w,h],mat,[(i+j)/2 for i,j in zip(a[:2],b[:2])]+[0],(0,0,math.degrees(math.atan2(b[1]-a[1],b[0]-a[0]))),bevel=0,**W)
SE={"color":"#08080b","roughness":.8}
for P in([(0,705),(165,700)],[(20,700),(205,740)],[(105,775),(205,740),(320,705),(308,672),(440,652),(560,650)],[(205,740),(365,752),(335,785),(160,795)],[(335,785),(440,810),(420,835)],[(440,810),(655,792),(610,740),(500,742),(365,752)],[(655,792),(755,818),(738,843)],[(755,818),(1015,803)],[(655,792),(812,758),(720,730),(755,712),(715,688),(555,680),(440,652),(340,622),(350,608)],[(610,740),(720,730)],[(812,758),(1015,803),(1170,770)],[(812,758),(1000,740),(965,713),(755,712)],[(1000,740),(1165,768)],[(715,688),(840,672),(862,643),(765,622),(765,600)],[(765,622),(670,640),(640,680)],[(840,672),(965,713)],[(1045,705),(1195,708)],[(862,643),(960,640)],[(1030,660),(1065,637)],[(205,672),(308,672)]): crack(P,SE,.035,.012)
for P in([(420,835),(440,810)],[(338,783),(362,755)],[(612,742),(655,790)],[(738,843),(755,818)],[(715,688),(755,712),(722,729)],[(640,680),(670,642)],[(840,672),(862,645)],[(765,600),(765,622)],[(308,674),(320,703)],[(967,714),(1000,739)],[(333,622),(350,608)],[(1030,660),(1065,637)]): crack(P,WA,.05,.02)
# surroundings
prof=[[-40,-.36],[20,-.36]]+[[20+14*math.sin(t*math.pi/20),-.36+14*(1-math.cos(t*math.pi/20))] for t in range(1,11)]+[[34,40],[34.5,40],[34.5,-1],[-40,-1]]
s.ext("Surroundings",prof,120,{"color":"#22334a","roughness":.72},(-60,0,0),euler((0,1,0),(0,0,1),(1,0,0)),bevel=0,**W)
for x,y,w,h in((66,460,1.12,1.9),(216,415,.82,.95)):
    p=c.at(x,y,-.36); s.box("Block",[w*c.size(p)*97,w*c.size(p)*97,h*c.size(p)*90],{"color":"#4d4a50","roughness":.6},(p[0],p[1]+1,-.36+h*c.size(p)*45),(0,0,38),bevel=.12,**W)
s.env={"sky":"studio","ambient":.2,"background":"#1c2b42","show_sky":False,"sun_strength":0}
WIDE=len(sys.argv)>2 and int(sys.argv[1])>1.5*int(sys.argv[2])   # a wide picture steps back, so the pad stays whole
s.camera(c.pos,c.t,c.lens*(.76 if WIDE else 1))
s.light("Cool top",(-8,-3,16),(0,0,2),32,12,9,"#c4d6ff"); s.light("Warm side",(15,-9,5),(0,0,2.5),52,6,8,"#ffb27c"); s.light("Warm front",(6,-22,6),(0,0,2.5),26,8,5,"#ffdcb8"); s.light("Cool rim",(-6,18,9),(0,0,3),45,14,5,"#9db8f0"); s.light("Sky",(0,8,22),(0,24,6),75,30,10,"#7fa6d8")
gp=c.at(1190,455,-.36); s.light("Glow",(gp[0]+1,gp[1],3.5),(gp[0],gp[1],-.36),26,2,2,"#ff8f3c")
if __name__=="__main__": s.run("lander",*(int(v) for v in sys.argv[1:5]))
