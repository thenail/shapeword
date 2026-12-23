"""An old robot monk with a temple bell for a head, holding a lamp at dusk. python monk.py [gpu] [face left hands trees] [width height samples seconds]
The robe is cloth that fell on this body: see monk_robe.py. The bricks are in monk_ruin.py, the trees in monk_trees.py."""
import sys; import numpy as np; from kit import *
import monk_robe as robe,monk_ruin as ruin,monk_trees as wood
from monk_robe import DIR,TORSO,FLAT,EDGE
s=Scene(); add=lambda a,b,k=1.:[x+k*y for x,y in zip(a,b)]; sub=lambda a,b:[x-y for x,y in zip(a,b)]
# ---- materials: old bronze, green where water stood, bright where hands and cloth rub it
def metal(dark,mid,light,green,cover,scale=11,rough=(.3,.55)):
    return {"graph":{"coordinates":"world","nodes":{"n":{"type":"noise","scale":scale,"detail":6,"roughness":.6},"f":{"type":"noise","scale":scale*9,"detail":4,"seed":3},"p":{"type":"noise","scale":scale*1.7,"detail":8,"roughness":.68,"seed":7},
        "c":{"type":"color_ramp","fac":"n","stops":[[.30,dark],[.48,mid],[.68,light]]},"m":{"type":"map_range","value":"p","from_min":cover,"from_max":cover+.07,"to_min":0,"to_max":1,"clamp":True},"g":{"type":"color_ramp","fac":"f","stops":[[.3,green[0]],[.7,green[1]]]},
        "col":{"type":"mix","fac":"m","a":"c","b":"g"},"met":{"type":"map_range","value":"m","from_min":0,"from_max":1,"to_min":1,"to_max":.1},"r0":{"type":"map_range","value":"f","from_min":.3,"from_max":.7,"to_min":rough[0],"to_max":rough[1]},"r":{"type":"mix","fac":"m","a":"r0","b":.85},"h":{"type":"mix","fac":"m","a":"f","b":"p"}},
        "output":{"base_color":"col","metallic":"met","roughness":"r","bump":"h","bump_depth":.0011}}}
BRONZE=metal("#4a2f1d","#8d6039","#c08a52",("#3f6f63","#79a898"),.575); BELL=metal("#3f2a1c","#80573a","#b98450",("#3c6c62","#86b3a2"),.56,8); BRASS=metal("#7a5524","#c39443","#e6bd6b",("#5c5a3a","#7d8a62"),.66,14,(.2,.42)); IRON=metal("#1d1b1a","#393532","#5d564f",("#4a2a18","#7a4526"),.60,13,(.35,.6))
VISOR={"color":"#0b0a0c","roughness":.12}; EYE={"color":"#ffcf8a","emission":"#ff8a2a","emission_strength":2.6}
CLAY={"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":30,"detail":5},"c":{"type":"color_ramp","fac":"n","stops":[[.3,"#5a2a1a"],[.7,"#94492c"]]}},"output":{"base_color":"c","roughness":.55,"bump":"n","bump_depth":.0008}}}
def cloth(a,b,c): return {"smooth_angle":180,"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":3.2,"detail":5},"w":{"type":"noise","scale":420,"detail":2,"seed":4},"c":{"type":"color_ramp","fac":"n","stops":[[.3,a],[.5,b],[.72,c]]},"uv":{"type":"coordinates"},"sp":{"type":"separate","vector":"uv.uv"},
    "e1":{"type":"math","operation":"subtract","a":"sp.y","b":.016},"e2":{"type":"math","operation":"absolute","a":"e1"},"hem":{"type":"map_range","value":"e2","from_min":.0006,"from_max":.002,"to_min":.62,"to_max":1,"clamp":True},"col":{"type":"mix","blend":"multiply","fac":1,"a":"c","b":"hem"}},"output":{"base_color":"col","roughness":.88,"bump":"w","bump_depth":.0004,"subsurface":.1,"subsurface_radius":.004}}}
SAFFRON=cloth("#a9560f","#cc7418","#dd8a28"); RUST=cloth("#7c2c10","#9c3d16","#b14f20")
BRICK={"smooth_angle":60,"graph":{"coordinates":"world","nodes":{"uv":{"type":"coordinates"},"s":{"type":"separate","vector":"uv.uv"},"b":{"type":"color_ramp","fac":"s.x","stops":[[0,"#5e3022"],[.25,"#8a4630"],[.5,"#a0573a"],[.75,"#7c3d2c"],[1,"#b06a48"]]},
    "n":{"type":"noise","scale":7,"detail":7,"roughness":.65},"f":{"type":"noise","scale":95,"detail":5,"roughness":.7,"seed":2},"l":{"type":"noise","scale":3.1,"detail":8,"roughness":.7,"seed":9},"sh":{"type":"map_range","value":"f","from_min":.25,"from_max":.75,"to_min":.55,"to_max":1.25},"c1":{"type":"mix","blend":"multiply","fac":1,"a":"b","b":"sh"},
    "ms":{"type":"map_range","value":"l","from_min":.50,"from_max":.64,"to_min":0,"to_max":.88,"clamp":True},"c2":{"type":"mix","fac":"ms","a":"c1","b":"#2b2723"},"mg":{"type":"map_range","value":"n","from_min":.60,"from_max":.72,"to_min":0,"to_max":.75,"clamp":True},"c3":{"type":"mix","fac":"mg","a":"c2","b":"#8d8674"}},"output":{"base_color":"c3","roughness":.93,"bump":"f","bump_depth":.003}}}
MORTAR={"graph":{"coordinates":"world","nodes":{"n":{"type":"noise","scale":60,"detail":6},"c":{"type":"color_ramp","fac":"n","stops":[[.3,"#29241f"],[.7,"#5f5546"]]}},"output":{"base_color":"c","roughness":.97,"bump":"n","bump_depth":.004}}}
LEAF={"smooth_angle":80,"graph":{"coordinates":"world","nodes":{"uv":{"type":"coordinates"},"s":{"type":"separate","vector":"uv.uv"},"c":{"type":"color_ramp","fac":"s.x","stops":[[0,"#6b4a1e"],[.4,"#a07428"],[.7,"#8a4f1f"],[1,"#7d7a34"]]}},"output":{"base_color":"c","roughness":.7}}}
# ---- parts placed in a tilted frame
class Frame:
    def __init__(f,at,z,x=(1,0,0)): f.o=at; f.z=norm(z); d=sum(a*b for a,b in zip(x,f.z)); f.x=norm([a-d*b for a,b in zip(x,f.z)]); f.y=cross(f.z,f.x)
    def __call__(f,x,y,z): return [f.o[k]+x*f.x[k]+y*f.y[k]+z*f.z[k] for k in range(3)]
    def d(f,x,y,z): return [x*f.x[k]+y*f.y[k]+z*f.z[k] for k in range(3)]
    def rot(f): return euler(f.x,f.y,f.z)
def rod(n,a,b,r,mat,**k): s.along(n,disc(r,0,math.dist(a,b)),mat,a,sub(b,a),**{"seg":24,"r":.015,**k})
# ---- body: the part the robe leaves bare
P=[[r*10*.95,z*10] for z,r in TORSO[1:]]; s.lathe("Chest",[[0,P[0][1]]]+[[a,b] for a,b in smooth(P,5)]+[[0,P[-1][1]]],BRONZE,scale=(1,FLAT,1),seg=96,r=0)
wid=lambda z:float(np.interp(z/10,*zip(*TORSO)))*10*.95
for z in(4.75,5.35): r=wid(z); s.lathe("Chest band",[[r-.05,z-.07],[r+.05,z-.05],[r+.06,z],[r+.05,z+.05],[r-.05,z+.07]],BRASS,scale=(1,FLAT,1),seg=96,r=0)
for k in range(30):
    a=2*math.pi*k/30
    for z in(4.55,5.55): r=wid(z); s.ball("Chest rivet",.045,BRASS,(r*math.cos(a),r*FLAT*math.sin(a),z),seg=12)
s.lathe("Collar",[[.55,6.05],[.86,6.0],[.92,6.1],[.80,6.28],[.60,6.34],[.55,6.05]],BRASS,scale=(1,.9,1),seg=64)
# ---- head: a temple bell, bowed over the lamp
T=math.radians(24); H=Frame((0,-.42,6.72),(0,-math.sin(T),math.cos(T)))
n0,n1=(0,-.02,6.0),H(0,.1,.35); d=norm(sub(n1,n0)); L=math.dist(n0,n1); b=[[0,0]]
for i in range(6): b+=[[.36,(i+.1)*L/6],[.47,(i+.35)*L/6],[.47,(i+.65)*L/6],[.36,(i+.9)*L/6]]
s.along("Neck",b+[[0,L]],IRON,n0,d,r=.02)
for sg in(-1,1): rod("Neck piston",(sg*.62,.1,6.1),H(sg*.62,.12,.25),.075,BRASS)
PB=[[1.02,.02],[1.26,.0],[1.30,.07],[1.27,.18],[1.19,.30],[1.13,.5],[1.09,.8],[1.075,1.2],[1.06,1.55],[1.02,1.82],[.92,2.08],[.74,2.29],[.50,2.42],[.30,2.47]]
RB=lambda z:float(np.interp(z,[p[1] for p in PB[1:]],[p[0] for p in PB[1:]]))
s.lathe("Bell head",[[.95,.1]]+PB[:2]+[list(p) for p in smooth(PB[1:],4)[1:]]+[[0,2.48],[0,2.38],[.3,2.36],[.85,2.0],[.96,1.5],[.98,.5],[.95,.1]],BELL,H(0,0,0),H.rot(),r=0,seg=128)
for z,w,o in((.36,.035,.035),(.44,.02,.02),(1.62,.03,.03),(1.70,.018,.02),(2.0,.022,.022)): r=RB(z); s.lathe("Bell band",[[r-.05,z-w-.02],[r+o,z-w],[r+o*1.25,z],[r+o,z+w],[r-.05,z+w+.02]],BRASS if w>.025 else BELL,H(0,0,0),H.rot(),r=0,seg=128)
s.lathe("Crown",[[0,2.4],[.44,2.4],[.46,2.47],[.36,2.53],[.30,2.55],[.34,2.62],[.30,2.70],[.20,2.73],[.17,2.78],[.21,2.86],[.17,2.95],[.09,3.02],[.07,3.12],[.03,3.3],[0,3.36]],BRASS,H(0,0,0),H.rot(),r=.02,seg=64)
on=lambda a,z,o=0.:((RB(z)+o)*math.sin(a),-(RB(z)+o)*math.cos(a),z)       # a place on the bell: angle from the face, height
def studs():
    for z in(1.86,):
        for k in range(24): a=2*math.pi*(k+.5)/24; s.ball("Bell stud",.05,BRASS,H(*on(a,z,.0)),seg=14)
    for k in range(5):
        for z in(.74,1.0,1.26):
            for sg in(-1,1): a=sg*(1.95+k*.27); s.ball("Bell stud",.07,BRASS,H(*on(a,z,.0)),seg=16)
studs()
def plate(name,a0,z0,z1,out,thick,mat,e=3.2,n=33):
    """A plate bent around the bell, its outline a rounded square."""
    t=np.linspace(-1,1,n); u,v=np.meshgrid(t,t,indexing="ij"); k=np.maximum(np.abs(u),np.abs(v))+1e-9; l=(np.abs(u)**e+np.abs(v)**e)**(1/e)+1e-9; u,v,m=u*k/l,v*k/l,k; A=u*a0; Z=(z0+z1)/2+v*(z1-z0)/2; dome=out+thick*(1-m**6)
    R=np.interp(Z,[p[1] for p in PB[1:]],[p[0] for p in PB[1:]]); f=lambda o:np.stack([(R+o)*np.sin(A),-(R+o)*np.cos(A),Z],-1)@np.array([H.x,H.y,H.z])+np.array(H.o); V=np.concatenate([f(dome).reshape(-1,3),f(-.1+0*dome).reshape(-1,3)])*S; i,j=np.meshgrid(np.arange(n-1),np.arange(n-1),indexing="ij"); q=(i*n+j).ravel(); T=np.concatenate([np.stack([q,q+n,q+n+1],1),np.stack([q,q+n+1,q+1],1)]); B=np.concatenate([np.arange(n)*n,(n-1)*n+np.arange(n),(np.arange(n)*n+n-1)[::-1],np.arange(n)[::-1]]); B2=np.roll(B,-1); N=n*n
    F=np.concatenate([T,T[:,::-1]+N,np.stack([B,B+N,B2],1),np.stack([B2,B+N,B2+N],1)]); F=F[(F[:,0]!=F[:,1])&(F[:,1]!=F[:,2])&(F[:,0]!=F[:,2])]; robe.ply(DIR/f"{name}.ply",V,F,np.zeros((len(V),2))); MESH[name]=mat
    w=np.linspace(0,2*math.pi,73)[:-1]; c,q=np.cos(w),np.sin(w); r=(np.abs(c)**e+np.abs(q)**e)**(-1/e); return [(float(a0*x),float((z0+z1)/2+(z1-z0)/2*y)) for x,y in zip(c*r,q*r)]
MESH={}; DIR.mkdir(parents=True,exist_ok=True)
rim=plate("Face",.80,.56,1.50,.015,.07,{**VISOR,"smooth_angle":50}); s.tube("Face rim",[H(*on(a,z,.03)) for a,z in rim],.055,BRASS,closed=True,sides=14)
for sg in(-1,1): s.tube("Closed eye",[H(*on(sg*.36+x*.215,1.10-.105*(1-(x*x)),.085)) for x in np.linspace(-1,1,15)],.024,EYE,sides=10)
s.ball("Forehead light",.045,EYE,H(*on(0,1.60,.045)),seg=20); s.lathe("Forehead ring",[[.05,0],[.085,0],[.085,.04],[.05,.04],[.05,0]],BRASS,H(*on(0,1.60,.02)),frame(H.d(0,-1,0)),r=.01,seg=32)
for x in np.linspace(-.17,.17,5): s.tube("Voice slot",[H(*on(float(x),z,.088)) for z in(.70,.76,.82)],.014,IRON,sides=8)
for sg in(-1,1):        # ears with the long lobes of a statue
    f=lambda x,y,z:H(sg*x,y,z); q=H.d(sg,0,0); s.along("Ear",[[0,1.0],[.36,1.0],[.38,1.06],[.38,1.16],[.32,1.24],[.27,1.24],[.25,1.19],[.17,1.19],[.15,1.27],[0,1.29]],BRASS,H(0,0,1.06),q,seg=64)
    lobe=[f(1.17,-.05,.78),f(1.24,-.16,.5),f(1.34,-.17,.12),f(1.37,-.10,-.16),f(1.36,.02,-.22),f(1.35,.11,-.12),f(1.31,.13,.16),f(1.22,.08,.5),f(1.17,.02,.78)]; s.tube("Ear lobe",lobe,.062,BRASS,sides=14); s.ball("Ear drop",.10,BRASS,f(1.365,-.0,-.02),seg=20,scale=(.5,1,1.25))
# ---- arms
EL,WR={},{}
for sg in(-1,1):
    m=lambda p:(sg*p[0]*10,p[1]*10,p[2]*10); sh,el,wr=m(robe.SH),m(robe.EL),m(robe.WR); up=norm(sub(el,sh)); fo=norm(sub(wr,el)); ax=norm(cross(up,fo)); la,lb=math.dist(sh,el),math.dist(el,wr); at=lambda o,d,k:add(o,d,k); side=norm(cross(up,(0,1,0))); EL[sg],WR[sg]=el,wr
    rod("Shoulder axle",(sg*.9,0,5.3),sh,.30,IRON,seg=32); s.along("Axle ring",disc(.40,.74,.88),BRASS,(sg*.9,0,5.3),sub(sh,(sg*.9,0,5.3)),seg=40)
    s.ball("Shoulder ball",.50,IRON,sh,seg=40); o=norm((sg,-.12,.42)); s.along("Shoulder cap",[[.62,-.12],[.68,-.10],[.68,-.02],[.64,.06],[.60,.24],[.46,.44],[.28,.54],[0,.57],[0,.48],[.5,.2],[.6,-.12],[.62,-.12]],BRONZE,sh,o,r=.015,seg=72); s.along("Shoulder ring",[[.62,-.06],[.715,-.06],[.73,.0],[.715,.05],[.62,.05]],BRASS,sh,o,seg=72)
    if sg<0: s.along("Shoulder boss",[[0,.5],[.2,.5],[.21,.58],[.13,.64],[.1,.72],[0,.74]],BRASS,sh,o,seg=40)
    for k in range(10): t=2*math.pi*k/10; F=Frame(sh,o,(0,1,0)); s.ball("Shoulder rivet",.04,BRASS,F(.55*math.cos(t),.55*math.sin(t),.335),seg=12)
    rod("Upper arm bone",sh,el,.17,IRON); s.along("Upper arm",[[0,.62],[.30,.62],[.40,.70],[.43,.95],[.42,1.35],[.35,1.72],[.27,1.80],[0,1.80]],BRONZE,sh,up,seg=56)
    for k,r in((.80,.425),(1.52,.40)): s.along("Arm band",[[r-.05,k-.05],[r+.03,k-.04],[r+.03,k+.04],[r-.05,k+.05]],BRASS,sh,up,seg=56,r=.01)
    F=Frame(sh,up,ax)
    for q in(-1,1): u,v=F(.0+.43*q,.0,1.2),F(.36*q,0,la); s.along("Piston sleeve",disc(.085,0,.62),IRON,u,sub(v,u),seg=24); rod("Piston rod",u,v,.045,BRASS,seg=20)
    e0=at(el,ax,-.46); s.along("Elbow",[[0,.14],[.33,.14],[.33,.78],[0,.78]] if sg>0 else [[0,0],[.33,0],[.36,.04],[.36,.2],[.30,.24],[.30,.68],[.36,.72],[.36,.88],[.33,.92],[0,.92]],BRONZE,e0,ax,seg=56)
    for q in(-1,1) if sg<0 else (): s.along("Elbow cap",[[0,0],[.24,0],[.24,.05],[.18,.09],[.10,.09],[.09,.13],[0,.14]],BRASS,at(el,ax,.46*q),[q*v for v in ax],seg=40)
    s.along("Forearm",[[0,.36],[.24,.36],[.38,.50],[.44,.78],[.43,1.05],[.36,1.55],[.29,1.98],[.24,2.04],[0,2.04]],BRONZE,el,fo,seg=56); s.along("Wrist bone",disc(.15,1.9,lb+.02),IRON,el,fo,seg=32)
    for k,r in((.60,.415),(1.0,.44),(1.82,.32)): s.along("Arm band",[[r-.05,k-.045],[r+.03,k-.035],[r+.03,k+.035],[r-.05,k+.045]],BRASS,el,fo,seg=56,r=.01)
    F=Frame(el,fo,ax)
    for k in range(4): t=math.pi/4+k*math.pi/2; rod("Wrist tendon",F(.22*math.cos(t),.22*math.sin(t),1.95),F(.19*math.cos(t),.19*math.sin(t),lb-.1),.032,BRASS,seg=14)
    s.along("Wrist collar",[[0,lb-.16],[.27,lb-.16],[.29,lb-.1],[.29,lb+.02],[.25,lb+.08],[0,lb+.08]],BRASS,el,fo,seg=40)
    w=norm(add(ax,up,-.2)); c=[add(at(sh,up,1.0),side,.40*sg*-1),add(at(sh,up,1.8),side,.52*sg*-1),add(el,add(up,fo,-1),.44),add(at(el,fo,.55),up,.50),add(at(el,fo,1.2),up,.38)]; s.tube("Arm cable",c,.05,IRON,sides=12)
# ---- the lamp: a clay bowl with a flame, and the hands under it
BC=(0,-3.0); BZ=2.42; BP=[[0,.34],[.04,.42],[.15,.62],[.32,.78],[.52,.86],[.70,.86],[.82,.81]]; Rb=lambda h:float(np.interp(h,[p[0] for p in BP],[p[1] for p in BP])); hb=lambda r:float(np.interp(r,[p[1] for p in BP[:5]],[p[0] for p in BP[:5]]))
def lamp(at,k=1.,big=False,power=0):
    x,y,z=at; q=[[r*k,h*k] for h,r in smooth(BP,4)]; i=[[(r-.07)*k,max(h,.07)*k] for h,r in smooth(BP,4)][::-1]; s.lathe("Bowl",[[0,0]]+q+[[.77*k,.845*k]]+i+[[0,.07*k]],CLAY,at,r=0,seg=96 if big else 40)
    s.lathe("Wax",[[0,.5*k],[.12*k,.505*k],[.45*k,.535*k],[.77*k,.56*k],[.77*k,.45*k],[0,.45*k]],{"color":"#e8c98e","roughness":.25,"subsurface":1,"subsurface_radius":.02},at,r=0,seg=64); s.tube("Wick",[(0,0,.45*k),(.01,0,.62*k),(.03,0,.72*k)],.022*k,{"color":"#15100c","roughness":.9},at,sides=8)
    f=[[0,.60],[.06,.63],[.115,.72],[.128,.83],[.108,.97],[.07,1.11],[.032,1.25],[.010,1.35],[0,1.39]]; s.lathe("Flame",[[r*k,h*k] for r,h in smooth(f,4)],{"graph":{"coordinates":"object","nodes":{"o":{"type":"coordinates"},"p":{"type":"separate","vector":"o.object"},"t":{"type":"map_range","value":"p.z","from_min":.06*k,"from_max":.146*k,"to_min":0,"to_max":1},"c":{"type":"color_ramp","fac":"t","stops":[[0,"#7a3a10"],[.18,"#ff9a3a"],[.5,"#ffd890"],[1,"#ff9a30"]]}},"output":{"base_color":"#000000","emission":"c","emission_strength":4.5}}},(x+.02*k,y,z),r=0,seg=32)
    if power: s.light(s.name("Flame light"),(x+.02*k,y,z+1.47*k),(x,y,0),power,1,color="#ffab58",kind="point")
lamp((0,-3.0,BZ),1.,True,6.2)
def finger(sg,x,y,d,l,r):
    """Lies under the bowl, then climbs its side."""
    path=[]; h=0; p=[x,y]; n=60
    for i in range(n+1):
        q=[p[0]-BC[0],p[1]-BC[1]]; rho=math.hypot(*q); lim=.86+r+.02
        if rho<lim-.02 or i==0: z=BZ+hb(max(rho-r*.75,.0))-r*1.05 if rho>.42 else BZ-r*1.05; path.append([sg*p[0],p[1],z]); step=l/n; p=[p[0]+d[0]*step*(.8 if rho>.7 else 1),p[1]+d[1]*step*(.8 if rho>.7 else 1)]
        else: h+=l/n; path.append([path[-1][0],path[-1][1],path[-1][2]+l/n])
    c=[0]; [c.append(c[-1]+math.dist(a,b)) for a,b in zip(path,path[1:])]; J=[[float(np.interp(f*c[-1],c,[p[k] for p in path])) for k in range(3)] for f in(0,.42,.74,1)]
    for i,(a,b) in enumerate(zip(J,J[1:])):
        q=r*(1-.10*i); g=math.dist(a,b); s.ball("Knuckle",q*.98,IRON,a,seg=20); s.along("Finger",[[0,.05],[q*.75,.05],[q,.10],[q*.94,g-.09],[q*.7,g-.05],[0,g-.05]] if i<2 else [[0,.05],[q*.75,.05],[q,.10],[q*.95,g-.12],[q*.72,g-.03],[q*.35,g+.02],[0,g+.03]],BRONZE,a,sub(b,a),seg=28,r=.01)
        if i<2: s.along("Finger ring",disc(q*1.05,g*.5-.03,g*.5+.03),BRASS,a,sub(b,a),seg=28,r=.008)
for sg in(-1,1):
    for x,y,l in((.88,-2.62,1.02),(.655,-2.60,1.30),(.43,-2.60,1.42),(.205,-2.64,1.30)): finger(sg,x,y,(-.05,-1) if x>.5 else (0,-1),l,.10)
    wr=WR[sg]; c=(sg*.56,-2.42,2.24); F=Frame(c,(sg*.18,.22,1),(1,0,0)); s.box("Palm",[.86,.50,.20],BRONZE,c,F.rot(),bevel=.07); s.box("Palm plate",[.62,.30,.04],BRASS,F(0,-.0,-.11),F.rot(),bevel=.015); s.ball("Wrist joint",.22,IRON,wr,seg=32); rod("Hand bone",wr,c,.15,IRON)
    t=[(sg*.98,-2.40,2.36),(sg*1.06,-2.62,2.72),(sg*.97,-2.86,3.05),(sg*.86,-3.05,3.27)]
    for i,(a,b) in enumerate(zip(t,t[1:])): q=.115-.01*i; g=math.dist(a,b); s.ball("Knuckle",q,IRON,a,seg=20); s.along("Thumb",[[0,.05],[q*.75,.05],[q,.10],[q*.92,g-.08],[q*.6,g-.02],[0,g]],BRONZE,a,sub(b,a),seg=28,r=.01)
# ---- sash
def sash():
    W,N=360,56; a=np.linspace(0,2*np.pi,W+1)[:-1][:,None]; v=np.linspace(0,1,N)[None]; h=.082+.010*np.sin(a*2+.6); z=.198+.012*np.sin(a+.8)+h*v; ph=5*v+.55*np.sin(a*2+1)*v*(1-v)*4+.25*np.sin(5*a)
    r=.0165+.0075*np.abs(np.sin(np.pi*ph))**.6*np.sin(np.pi*v)**.35+.004*np.sin(np.pi*v)+.0018*np.sin(a*9+6*v)+.0012*np.sin(23*a-9*v); w=np.interp(z,*zip(*TORSO)); w=np.maximum(w,.150); X=np.stack([(w+r)*np.cos(a),(w*FLAT+.004+r)*np.sin(a),z],-1).transpose(1,0,2); robe.ply(DIR/"Sash.ply",*robe.shell(X,True,.003)); MESH["Sash"]=RUST
sash()
# ---- the place
def place():
    s.box("Mortar",[55.4,16.2,5.6],MORTAR,(8.5,EDGE*10+.19+8.1,-2.8-.09),bevel=0); W={"world":True}
    s.add("Meadow",{"shape":"box","dimensions":[900,900,.1]},{"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":.9,"detail":7},"c":{"type":"color_ramp","fac":"n","stops":[[.3,"#2f3a1c"],[.55,"#566030"],[.75,"#7d7440"]]}},"output":{"base_color":"c","roughness":1,"bump":"n","bump_depth":.05}}},(0,4300,-6.1),**W)
    old={"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":1.1,"detail":8,"roughness":.65},"c":{"type":"color_ramp","fac":"n","stops":[[.32,"#3c2f28"],[.5,"#7d5441"],[.68,"#a88d76"]]}},"output":{"base_color":"c","roughness":.95,"bump":"n","bump_depth":.06}}}
    def chedi(x,y,h): k=h*10; s.lathe("Stupa",[[a*k,b*k] for a,b in((0,0),(.36,0),(.36,.05),(.33,.05),(.33,.10),(.30,.10),(.30,.15),(.27,.155),(.275,.18),(.25,.19),(.255,.215),(.23,.225),(.225,.25),(.205,.33),(.19,.42),(.165,.48),(.11,.525),(.07,.535),(.075,.54),(.075,.58),(.055,.585),(.058,.60),(.048,.61),(.05,.625),(.042,.635),(.043,.65),(.035,.66),(.036,.675),(.028,.69),(.012,.84),(.004,1),(0,1))],old,(x*10,y*10,-6),r=0,seg=48,**W)
    chedi(27,52,6.4); chedi(38.5,58,7.4); chedi(21,66,6.0)
    for i,(x,y,w,h) in enumerate(((60,420,150,30),(190,460,170,42),(330,430,160,28),(-80,440,170,34),(270,560,260,62))): s.add("Hill",{"shape":"uv_sphere","radius":1,"segments":64,"rings":32},{"color":"#77727a" if i==4 else "#6a6a66","roughness":1,"emission":"#b08d86" if i==4 else "#8f7a70","emission_strength":.30},(x*10,y*10,-20),scale=(w,60,h),**W)
    for x,y,k in((10.6,-4.7,.62),(14.2,-3.2,.56),(18.6,-4.4,.62),(24.5,-3.4,.6),(-8.8,2.6,.6)): lamp((x,y,0),k,power=2)
place()
# trees: kind, x, y, height as a share of the grown one, turn; the first of a kind is the imported one, the rest are copies
TREES=[("oldtree",1.5,27,.98,20),("widetree",6.5,34,.92,80),("youngtree",-2.2,24,.95,0),("oldtree",13.2,46,1.0,140),("widetree",30.5,64,1.12,200),("oldtree",36,74,1.15,260),("youngtree",17.5,60,1.05,90),("widetree",24,88,1.2,310),("oldtree",47,86,1.35,40),("youngtree",44,70,1.0,170),("widetree",9.5,62,1.1,20),("youngtree",33,92,1.25,220),
    ("thicket",8.0,24,.8,0),("thicket",3.0,20,.75,120),("thicket",12.6,29,.85,60),("thicket",18,37,1.,200),("thicket",25,44,1.1,280),("thicket",.4,17,.7,30),("thicket",31,50,1.2,90),("thicket",5.2,26,1.1,170),("thicket",22,46,.9,10)]
BARK={"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":7,"detail":6},"c":{"type":"color_ramp","fac":"n","stops":[[.3,"#2c211a"],[.7,"#6a5442"]]}},"output":{"base_color":"c","roughness":.95,"bump":"n","bump_depth":.02}}}
def foliage(a,b,c): return {"smooth_angle":20,"graph":{"coordinates":"uv","nodes":{"uv":{"type":"coordinates"},"s":{"type":"separate","vector":"uv.uv"},"c":{"type":"color_ramp","fac":"s.x","stops":[[0,a],[.5,b],[1,c]]}},"output":{"base_color":"c","roughness":.6}}}
GREEN={"oldtree":foliage("#2f3d16","#5a6a26","#8d8a38"),"widetree":foliage("#33401a","#66702a","#a08f3c"),"youngtree":foliage("#3c4a1c","#75803a","#a89a48"),"thicket":foliage("#38451b","#6d7331","#a48d42")}
def forest():
    out={}; seen={}
    for i,(k,x,y,f,turn) in enumerate(TREES):
        for part,mat in(("wood",BARK),("leaves",GREEN[k])):
            m=wood.middle(f"{k}_{part}")*f; c,q=math.cos(math.radians(turn)),math.sin(math.radians(turn)); n=f"Tree {i+1} {part}"; e={"location":[r5(float(x+c*m[0]-q*m[1])),r5(float(y+q*m[0]+c*m[1])),r5(float(m[2]-.62))],"rotation":[0,0,turn],"scale":[f,f,f]}
            if (k,part) in seen: e["make"]={"copy":seen[k,part]}
            else: seen[k,part]=n; e["material"]=mat
            out[n]=e
    return out,{f"{k}_{p}":n for (k,p),n in seen.items()}
s.env={"sky":"sky","sun_direction":[.80,.60,.225],"sun_strength":11,"sun_color":"#ffa860","ambient":.72,"show_sky":True,"view_transform":"agx","exposure":.95}
s.light("Low sun",(24,17,21),(0,0,4.5),95,6,color="#ffb066"); s.light("Low sun left",(-15,24,19),(-1,0,5.5),42,6,color="#ffc48c"); s.light("Sky fill",(-32,-28,24),(-4,-4,5),8,22,18,"#cfe0ff")
LOOK=(.27,-.12,.445)
VIEWS={"":((-2.25,-4.95,.62),LOOK,76,1.5),"face":((-.75,-2.6,.75),(0,-.2,.68),85,5.6),"trees":((-2.25,-2.5,.75),(9,30,2.6),42,0),"left":((2.3,-4.2,1.0),(0,-.1,.38),72,8),"hands":((-.75,-1.9,.55),(0,-.28,.28),95,8)}
if __name__=="__main__":
    a=[int(v) for v in sys.argv[1:] if v.isdigit()] or [960,540,24,40]; views=[v for v in VIEWS if v in sys.argv[1:]] or [""]; R=robe.robe(); ruin.ruin(); wood.trees(); FOREST,FIRST=forest()
    for n,X in R.items(): robe.ply(DIR/f"{n}_cloth.ply",*robe.shell(robe.fine(X,n!="shawl"),n!="shawl"))
    M={**MESH,"skirt_cloth":SAFFRON,"wrap_cloth":SAFFRON,"shawl_cloth":RUST,"ledge":BRICK,"pillar":BRICK,"wall":BRICK,"pillar_mortar":MORTAR,"wall_mortar":MORTAR,"leaves":LEAF}; NAME={"skirt_cloth":"Robe skirt","wrap_cloth":"Robe wrap","shawl_cloth":"Shawl","ledge":"Brick ledge","pillar":"Broken pillar","wall":"Broken wall","pillar_mortar":"Pillar mortar","wall_mortar":"Wall mortar","leaves":"Bodhi leaves"}
    step=lambda t,**k:{"tool":t,"arguments":k}; st=[step("apply_scene",objects=s.o,environment=s.env,mode="replace",capture=False)]
    for f,m in M.items():
        st.append(step("import_mesh",path=(DIR/f"{f}.ply").as_posix()))
        if f in NAME: st.append(step("rename_object",name=f,new_name=NAME[f]))
    st.append(step("apply_scene",objects={NAME.get(f,f):{"material":m} for f,m in M.items()},capture=False))
    for f,n in FIRST.items(): st+=[step("import_mesh",path=(DIR/f"{f}.ply").as_posix()),step("rename_object",name=f,new_name=n)]
    st+=[step("apply_scene",objects={n:e for n,e in FOREST.items() if "make" not in e},capture=False)]+[step("duplicate_object",name=e["make"]["copy"],new_name=n,**{k:e[k] for k in("location","rotation","scale")}) for n,e in FOREST.items() if "make" in e]
    for v in views:
        at,look,lens,fs=VIEWS[v]; focus=math.dist(at,(0,-.25,.55)); st+=[step("apply_scene",objects={"Camera":{"camera":{"lens":lens,"fstop":fs,"focus_distance":round(focus-.08,3)},"location":list(at),"look_at":list(look)}},capture=False)]
        if v=="": st.append(step("save_scene",path=(OUT/"monk.shapeword").as_posix(),overwrite=True))
        st.append(step("render_image",camera="Camera",width=a[0],height=a[1],samples=a[2],max_seconds=a[3],path=f"monk{'_'+v if v else ''}.png",overwrite=True,**({"device":"gpu"} if "gpu" in sys.argv else {})))
    f=DIR/f"steps{''.join(views)}.json"; f.write_text(json.dumps({"steps":st})); t=time.time(); p=subprocess.run([str(EXE),"--run",str(f),"--out",str(OUT)],capture_output=True,text=True,encoding="utf-8",errors="replace")
    print(p.returncode,len(s.o)+len(M),"objects",round(time.time()-t),"s"); print("\n".join(l[:420] for l in (p.stdout+p.stderr).splitlines() if not l.startswith("import_mesh: ok")))
