"""A tin robot with glowing valves under a glass dome. python robot.py [width height samples seconds]"""
import sys; from kit import *
s=Scene(yaw=35)
TEAL={"color":"#17585b","roughness":.36}; RED={"color":"#9a3520","roughness":.4}; STEEL={"preset":"brushed_steel","color":"#aaa49b","roughness":.27}
DARK={"color":"#5a5550","metallic":1,"roughness":.35}; BRASS={"color":"#c9a566","metallic":1,"roughness":.26}; BLACK={"color":"#141312","roughness":.35}
COPPER={"color":"#d98a62","metallic":1,"roughness":.25}; GLASS={"color":"#ffffff","transmission":1,"roughness":0,"ior":1.45}; CORE={"color":"#0b2526","roughness":.6}
GLOW={"color":"#ff9a3c","emission":"#ff6a12","emission_strength":3.2}
# pedestal
s.lathe("Base",disc(2.39,0,.36),BLACK,r=.06,seg=128); s.lathe("Pedestal foot",disc(2.2,.36,.5),STEEL,r=.04,seg=128); s.lathe("Pedestal",disc(2.04,.5,.68),STEEL,r=.04,seg=128)
X=(1,0,0)
def side(n,p,mat,u,y,z,sg,**k): return s.along(n,p,mat,(u*sg,y,z),(sg,0,0),**k)   # turned part on the sideways axis, pointing outwards
for sg in(-1,1):
    u=sg*1.0
    s.lathe("Foot plate",disc(.78,.68,.78),STEEL,(u,0,0)); s.lathe("Foot",[[0,.78],[.73,.78],[.74,.95],[.5,1.13],[0,1.13]],RED,(u,0,0),r=.04)
    s.lathe("Ankle",[[0,1.13],[.45,1.13],[.45,1.21],[.37,1.21],[.37,1.26],[.44,1.27],[.45,1.33],[.35,1.52],[.335,1.62],[.335,2.1],[0,2.1]],STEEL,(u,0,0))
    # knee and hip barrels
    s.along("Knee",[[0,-.45],[.4,-.45],[.4,.45],[0,.45]],STEEL,(u,0,2.17),X); 
    for e in(-1,1):
        s.along("Knee cap",[[0,0],[.41,0],[.41,.08],[.31,.19],[0,.19]],STEEL,(u+e*.45,0,2.17),(e,0,0))
    prof=[[-.40,.0],[-.40,-.05],[-.44,-.93],[-.06,-.93],[.06,-.93],[.40,-.93],[.38,-.05],[.38,0]]
    s.ext("Thigh",[[-.36,.05],[-.36,-.62],[-.2,-.8],[.24,-.8],[.36,-.62],[.36,.05]],.62,TEAL,(u-.31,0,3.08),euler((0,1,0),(0,0,1),(1,0,0)),bevel=.03)
    s.ext("Thigh plate",[[-.31,-.84],[.31,-.84],[.24,.05],[-.24,.05]],.13,TEAL,(u,-.35,3.02),(90-6,0,0),bevel=.03)
    side("Hip",[[0,-.24],[.41,-.24],[.41,.4],[0,.4]],TEAL,1.0,0,3.08,sg)
    side("Hip cap",[[0,0],[.39,0],[.39,.09],[.29,.2],[0,.2]],STEEL,1.4,0,3.08,sg); side("Hip ring",disc(.36,0,.09),STEEL,.68,0,3.08,sg); side("Hip washer",disc(.31,0,.3),RED,.4,0,3.08,sg)
half=[[.39*math.cos(a),.02+.39*math.sin(a)] for a in[math.pi+math.pi*k/14 for k in range(15)]]
s.ext("Pelvis",[[.39,.34],[-.39,.34]]+half,.86,TEAL,(-.43,0,3.06),euler((0,1,0),(0,0,1),X),bevel=.03)
for u in(-.24,.24): s.ball("Pelvis rivet",.05,STEEL,(u,-.39,3.27),seg=16,scale=(1,.6,1))
s.lathe("Waist red",disc(.69,3.38,3.52),RED,r=.04); s.lathe("Waist lower",disc(.82,3.52,3.63),STEEL,r=.035); s.lathe("Waist neck",disc(.7,3.63,3.69),DARK); s.lathe("Waist upper",disc(.88,3.69,3.8),STEEL,r=.035); s.lathe("Waist top",disc(.8,3.8,3.86),DARK)
# body: seven sides, measured from the concept (the camera looks along +Y)
AP=1.59; Z0,Z1=4.41,5.93; W={"world":True}
V=[(1.055,-1.507),(1.763,-.60),(1.80,.20),(.78,1.67),(-1.055,1.507),(-1.833,-.16),(-.778,-1.668)]
ring=lambda k:[[x*k,y*k] for x,y in V]
s.ext("Body core",ring(.9),1.96,CORE,(0,0,3.9),bevel=0,**W); s.ext("Body lid",ring(.985),.05,TEAL,(0,0,Z1-.06),**W); s.ext("Body floor",ring(.915),.06,RED,(0,0,3.83),**W)
K=.935; F=[]
for (x0,y0),(x1,y1) in zip(V[-1:]+V[:-1],V):
    L=math.dist((x0,y0),(x1,y1)); a=math.degrees(math.atan2(y1-y0,x1-x0)); t=math.radians(a); ap=((x0+x1)/2)*math.sin(t)-((y0+y1)/2)*math.cos(t); F.append((a,L,ap,((x0+x1)/2,(y0+y1)/2)))
def on(f,x,z,out,k=1):
    a,L,ap,(mx,my)=f; t=math.radians(a); return (mx*k+math.sin(t)*out+math.cos(t)*x,my*k-math.cos(t)*out+math.sin(t)*x,z)
h=Z1-Z0
for f in F:
    a,L,ap,m=f; w=L/2-.012
    s.ext("Side",[[-w,0],[w,0],[w,h],[-w,h]],.12,TEAL,on(f,0,Z0,-.12),(90,0,a),bevel=.03,**W)
    tilt=math.degrees(math.atan2(ap*(1-K),.58)); wb=w*K
    s.ext("Lower side",[[-wb,0],[wb,0],[w-.005,.59],[-w+.005,.59]],.12,RED,on(f,0,3.82,-.12,K),(90+tilt,0,a),bevel=.035,**W)
    n=max(3,round((L-.15)/.28)); e=w-.075
    riv=[(-e+2*e*i/n,z) for i in range(n+1) for z in(Z0+.12,Z1-.11)]+[(x,Z0+.12+k*(h-.23)/5) for x in(-e,e) for k in(1,2,3,4)]
    for x,z in riv: s.ball("Rivet",.036,STEEL,on(f,x,z,.004),(0,0,a),seg=12,scale=(1,.75,1),**W)
    for z in(4.27,3.95):
        k=K+(1-K)*(z-3.82)/.59
        for x in(-e*k,e*k): s.ball("Rivet",.036,STEEL,on(f,x,z,.004,k),(0,0,a),seg=12,scale=(1,.75,1),**W)
# gauges
for f,x0,dz in((F[0],.27,0),(F[1],-.02,-.05)):
    a=f[0]; zc=5.17; rot=(90,0,a); t0=math.radians(a); nrm=(math.sin(t0),-math.cos(t0),0); P=lambda x,z,o:on(f,x0+x,zc+z,o+dz)
    s.lathe("Gauge ring",[[.40,0],[.5,0],[.5,.19],[.47,.23],[.385,.23],[.385,.1],[.40,.1]],BRASS,P(0,0,0),rot,r=.015,**W)
    s.lathe("Gauge face",disc(.41,0,.06),{"color":"#d8cfbd","roughness":.5},P(0,0,0),rot,r=0,**W)
    s.lathe("Gauge glass",disc(.385,.17,.18),GLASS,P(0,0,0),rot,r=0,**W)
    for k in range(6): t=math.radians(60*k+30); s.ball("Gauge screw",.026,DARK,P(.435*math.cos(t),.435*math.sin(t),.23),rot,seg=12,scale=(1,1,.5),**W)
    for k in range(17):
        t=math.radians(200-k*13.75); L=.07 if k%4==0 else .04; q=.36-L/2; c,d=math.cos(t0),math.sin(t0)
        s.box("Gauge mark",[L,.012,.01],BLACK,P(q*math.cos(t),q*math.sin(t),.063),euler([c*math.cos(t),d*math.cos(t),math.sin(t)],[-c*math.sin(t),-d*math.sin(t),math.cos(t)],nrm),bevel=0,**W)
    s.tube("Gauge needle",[[0,0,0],[.19,.21,0]],.011,BLACK,P(-.03,.0,.1),rot,smooth=False,**W); s.lathe("Gauge hub",disc(.045,.06,.13),BLACK,P(-.03,0,0),rot,seg=24,**W)
    for gx,gz,gr,tn,sp,o,m in((-.12,-.15,.155,16,5,.075,BRASS),(.07,-.15,.09,11,4,.085,BRASS),(-.03,0,.08,11,0,.07,DARK)):
        g,ho=gear(gr,tn,.028,sp,.28,.58); s.ext("Gauge gear",g,.03,m,P(gx,gz,o),rot,bevel=.004,holes=ho,**W)
        s.lathe("Gauge gear pin",disc(.022,0,.05),DARK,P(gx,gz,o),rot,r=.005,seg=20,**W)
# neck ring, dome
s.lathe("Neck flange",[[0,5.93],[1.45,5.93],[1.45,5.98],[1.38,6.04],[0,6.04]],BRASS,r=.03,seg=128); s.lathe("Neck ring",[[1.2,6.04],[1.35,6.04],[1.36,6.08],[1.36,6.36],[1.32,6.4],[1.2,6.4]],BRASS,r=.025,seg=128); s.lathe("Neck floor",disc(1.21,6.04,6.33),DARK,seg=96)
q=1.225; arc=lambda r:[[r*math.cos(t),6.76+r*math.sin(t)] for t in[math.pi/2*k/28 for k in range(29)]]
s.lathe("Dome",[[q-.035,6.34],[q,6.34]]+arc(q)+arc(q-.035)[::-1]+[[q-.035,6.34]],GLASS,r=0,seg=128)
def helix(r,z0,z1,turns,n=14): return [[r*math.cos(2*math.pi*i/n),r*math.sin(2*math.pi*i/n),z0+(z1-z0)*i/(turns*n)] for i in range(turns*n+1)]
def valve(x,y,r,h,kind):
    z=6.33; W={"world":True}
    s.lathe("Valve base",disc(r*.9,0,.07),BLACK,(x,y,z),**W)
    o=[[r*.96,.07],[r,.1],[r,h-.18],[r*.86,h-.06],[r*.5,h],[.03,h+.02]]; i=[[max(.012,a-.018),b-.018] for a,b in o[1:]]
    s.lathe("Valve glass",o+i[::-1]+[[r*.96-.018,.07],[r*.96,.07]],GLASS,(x,y,z),r=0,seg=48,**W)
    s.lathe("Valve cap",[[0,h],[.045,h],[.04,h+.07],[.018,h+.1],[0,h+.1]],STEEL,(x,y,z),seg=24,**W)
    for zz in(.14,h-.27): s.lathe("Valve mica",disc(r*.82,zz,zz+.012),{"color":"#c9c2b4","roughness":.4},(x,y,z),r=0,seg=32,**W)
    for k in range(4):
        t=math.pi/4+k*math.pi/2; s.tube("Valve post",[[r*.66*math.cos(t),r*.66*math.sin(t),.07],[r*.66*math.cos(t),r*.66*math.sin(t),h-.24]],.01,STEEL,(x,y,z),sides=8,smooth=False,**W)
    if kind=="plate":
        s.lathe("Valve plate",disc(r*.6,.24,h-.34),{"color":"#1a1613","metallic":1,"roughness":.4},(x,y,z),seg=32,**W)
        for zz in(.18,h-.305): s.ball("Valve spark",.045,GLOW,(x,y,z+zz+.02),seg=16,**W)
    else:
        s.tube("Valve coil",helix(r*.52,.22,h-.34,9),.014,GLOW,(x,y,z),sides=8,**W); s.lathe("Valve heart",disc(.03,.15,h-.28),{"color":"#ff9a3c","emission":"#ff5a0a","emission_strength":2},(x,y,z),r=0,seg=16,**W)
VP=[(-.55,-.42,.225,.92,"plate"),(-.27,.3,.17,.84,"coil"),(.31,-.42,.235,.94,"coil"),(.62,.3,.18,.82,"plate")]
for v in VP: valve(*v)
top=lambda v:(v[0],v[1],6.33+v[3]+.09)
coil=[[-.25+.42*i/(5*14),-.2+.15*math.cos(2*math.pi*i/14),7.5-.15*math.sin(2*math.pi*i/14)-.0] for i in range(5*14+1)]
a,b,c=top(VP[0]),top(VP[2]),top(VP[3])
s.tube("Copper wire",[list(a),[a[0]+.02,a[1]+.02,7.5],[-.44,-.3,7.64],[-.32,-.12,7.62]]+coil+[[.24,-.1,7.6],[.3,-.3,7.52],list(b)],.017,COPPER,sides=10,world=True)
s.tube("Copper wire",[[.2,-.05,7.6],[.4,0,7.62],[.57,.2,7.5],list(c)],.017,COPPER,sides=10,world=True)
# arms
def bellows(n,p0,p1,r,rings,mat=STEEL):
    L=math.dist(p0,p1); st=L/rings; p=[[0,0],[r*.7,0]]
    for i in range(rings):
        for f,q in((.12,.72),(.22,.97),(.36,1),(.62,1),(.76,.97),(.88,.72)): p.append([r*q,(i+f)*st])
    s.along(n,p+[[r*.7,L],[0,L]],mat,p0,[b-a for a,b in zip(p0,p1)],r=.012)
for sg,el,cu in((-1,(-2.55,.33,3.98),(-2.5,-.35,2.72)),(1,(2.2,.2,3.86),(2.3,-.7,2.66))):
    z=5.24
    side("Shoulder ring",[[0,0],[.52,0],[.52,.08],[.46,.15],[0,.15]],BRASS,AP,0,z,sg); side("Shoulder neck",disc(.36,.15,.35),DARK,AP,0,z,sg)
    if sg<0:
        side("Shoulder",[[0,0],[.48,0],[.54,.06],[.54,.52],[.47,.6],[0,.6]],RED,1.8,0,z,sg,r=.04)
        side("Shoulder cap",[[0,0],[.43,0],[.43,.05],[.34,.13],[.27,.13],[.27,.05],[0,.05]],STEEL,2.4,0,z,sg); side("Shoulder bolt",[[0,.0],[.2,.0],[.2,.13],[.16,.17],[0,.17]],{**STEEL,"color":"#d8d4cd"},2.4,0,z,sg)
    else:
        side("Shoulder",[[0,0],[.48,0],[.54,.06],[.54,.46],[.47,.54],[0,.54]],RED,1.68,0,z,sg,r=.04); side("Shoulder cap",[[0,0],[.4,0],[.36,.04],[0,.04]],STEEL,2.22,0,z,sg)
    sh=(sg*2.1,0,4.86); d=norm([e-a for a,e in zip(sh,el)]); bellows("Upper arm",[a+q*-.12 for a,q in zip(sh,d)],[e-q*.2 for e,q in zip(el,d)],.31,4)
    side("Elbow",[[0,-.26],[.27,-.26],[.31,-.21],[.31,.16],[.27,.21],[0,.21]],RED,abs(el[0]),el[1],el[2],sg,r=.03); side("Elbow cap",[[0,0],[.23,0],[.23,.05],[.17,.12],[0,.12]],STEEL,abs(el[0])+.21,el[1],el[2],sg)
    side("Elbow ring",disc(.24,-.34,-.26),STEEL,abs(el[0]),el[1],el[2],sg)
    d=norm([c-e for e,c in zip(el,cu)]); at=lambda base,k:[a+q*k for a,q in zip(base,d)]
    bellows("Forearm",at(el,.22),at(cu,-.42),.395,4); s.along("Wrist collar",disc(.23,0,.3),BRASS,at(cu,-.48),d)
    fr=frame(d,(sg,.35,0)); s.box("Hand",[.62,.62,.52],TEAL,cu,fr,bevel=.035)
    s.along("Hand plate",disc(.29,0,.04),BRASS,at(cu,.26),d); s.along("Hand socket",[[0,0],[.25,0],[.25,.12],[.2,.2],[.2,.26],[0,.26]],STEEL,at(cu,.3),d); s.along("Hand tip",disc(.13,0,.05),DARK,at(cu,.56),d)
    # claws: two curved fingers in the plane of the arm and its side
    zx=norm([sg,.35,0]); k=sum(a*b for a,b in zip(zx,d)); sx=norm([a-k*b for a,b in zip(zx,d)]); nn=cross(sx,d); cen=at(cu,.84)
    for q in(-1,1):
        A=[math.radians(t) for t in range(-46,82,6)]; o=[[q*.47*math.cos(t),.47*math.sin(t)] for t in A]; i=[[q*.27*math.cos(t),.27*math.sin(t)] for t in A]
        pts=o+i[::-1]; pts=pts if q>0 else pts[::-1]
        s.ext("Claw",pts,.2,STEEL,[c-m*.1 for c,m in zip(cen,nn)],euler(sx,d,nn),bevel=.025)
        pv=[c+q*.31*a-.3*b for c,a,b in zip(cen,sx,d)]
        s.along("Claw bolt",[[0,-.13],[.085,-.13],[.085,.13],[0,.13]],STEEL,pv,nn,seg=32); s.along("Claw pin",disc(.045,-.15,.15),DARK,pv,nn,seg=24)
# studio
s.add("Backdrop",{"backdrop":True,"width":9,"depth":5,"height":5,"radius":1.6},{"color":"#a59d93","roughness":.85},(0,0,0),world=True)
s.env={"sky":"studio","ambient":.3,"background":"#7c7062","show_sky":False,"sun_strength":0}
s.camera((-.05,-25,4.4),(-.09,0,3.94),75)
s.light("Backdrop glow",(-5,6,9),(-5,30,5),24,8,6,"#fffaf4"); s.light("Key",(4,-15,13),(0,0,4),26,8,6,"#fff8ef"); s.light("Fill",(-13,-7,6),(0,0,4),13,3,10,"#fff4e8"); s.light("Rim",(-7,9,11),(0,0,5),26,4,5,"#fff3e4"); s.light("Rim right",(8,13,8),(0,0,4),12,3,7,"#fff0e0")
if __name__=="__main__": s.run("robot",*(int(v) for v in sys.argv[1:5]))
