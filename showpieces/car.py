from pathlib import Path
"""A compact electric family car of our own design, on a road by the forest.  python car.py [front side back ...] [width height samples seconds]"""
import json,math,random,subprocess,sys
import numpy as np
from scipy.ndimage import gaussian_filter,gaussian_filter1d
from kit import EXE,OUT
from car_skin import *
RED={"color":"#5e0f0a","roughness":.045}; WHITE={"color":"#dcd8cd","roughness":.05}; GLOSS={"color":"#060708","roughness":.04}; CLAD={"color":"#1c1e20","roughness":.58}; DARK={"color":"#0a0a0b","roughness":.85}
GLASS={"color":"#a9b8b2","transmission":1,"roughness":0,"ior":1.36}; PRIV={"color":"#46504d","transmission":1,"roughness":0,"ior":1.36}; CLEAR={"color":"#eef2f4","transmission":1,"roughness":0,"ior":1.45}; REDGLASS={"color":"#d01208","transmission":1,"roughness":0,"ior":1.2}
ALLOY={"color":"#b9bcc0","metallic":1,"roughness":.22}; STEEL={"color":"#8d9094","metallic":1,"roughness":.32}; RUBBER={"color":"#17171a","roughness":.78}; CHROME={"color":"#e8eaec","metallic":1,"roughness":.06}
FABRIC={"color":"#8f6f4c","roughness":.9}; FABRIC2={"color":"#2b2a28","roughness":.9}
ROT=0; MESH=[]; O={}; mm=lambda *v:[round(float(a)/1000,5) for a in v]
SHIFT=[0.,0.,0.]; APART=[0.]; KEEP=[None]; BLOB=[49,96]     # for the taken-apart view: where the next parts go, how far the wheels stand off, which parts are wanted, and how many faces a pillow shape has up and around
def mesh(n,M,mat):
    if KEEP[0] and not KEEP[0](n): return
    f=n.replace(" ","_"); write(OUT/f"car/{f}.ply",(M[0]+np.array(SHIFT),*M[1:])); MESH.append((f,mat))
def add(n,make,mat,at=(0,0,0),rot=(0,0,0),**k):
    if KEEP[0] and not KEEP[0](n): return
    at=[float(a)+b for a,b in zip(at,SHIFT)]; O[n]={"make":make,"material":mat,"location":mm(*at),"rotation":[round(float(r),3) for r in rot],**k}
def box(n,d,mat,at,rot=(0,0,0),b=5): add(n,{"shape":"box","dimensions":mm(*d),"bevel":round(min(b,.45*min(d))/1000,5)},mat,at,rot)
def tube(n,p,r,mat,smooth=True): add(n,{"tube":[mm(*q) for q in p],"radius":r/1000,"sides":14,"smooth":smooth},mat)
def turned(n,p,mat,at,q,seg=128): add(n,{"lathe":[mm(a,b) for a,b in p],"segments":seg},{"smooth_angle":38,**mat},at,(-90*q,0,0))   # points outwards along y
def blob(n,size,mat,at,e=3.,shear=0.):
    """A pillow shape: a ball pushed towards a box."""
    a,b=BLOB; u=np.linspace(-math.pi/2,math.pi/2,a+1); v=np.linspace(-math.pi,math.pi,b+1); U,V=np.meshgrid(u,v,indexing="ij"); s=lambda q:np.sign(q)*np.abs(q)**(2/e); g=lambda q:np.sign(q)*np.abs(q)**(2-2/e)
    P=np.stack([s(np.cos(U))*s(np.cos(V)),s(np.cos(U))*s(np.sin(V)),s(np.sin(U))],-1)*np.array(size)/2; N=np.stack([g(np.cos(U))*g(np.cos(V)),g(np.cos(U))*g(np.sin(V)),g(np.sin(U))],-1)/np.array(size); N/=np.linalg.norm(N,axis=-1,keepdims=True)+1e-12
    P[...,0]+=shear*P[...,2]; N[...,2]-=shear*N[...,0]; N/=np.linalg.norm(N,axis=-1,keepdims=True)+1e-12; w=b+1; i=(np.arange(a)[:,None]*w+np.arange(b)).ravel(); T=np.concatenate([np.stack([i,i+w+1,i+w],1),np.stack([i,i+1,i+w+1],1)]); P=P.reshape(-1,3); N=N.reshape(-1,3); c=np.cross(P[T[:,1]]-P[T[:,0]],P[T[:,2]]-P[T[:,0]]); T=T[np.linalg.norm(c,axis=1)>1e-9]
    if (np.cross(P[T[:,1]]-P[T[:,0]],P[T[:,2]]-P[T[:,0]])*N[T[:,0]]).sum()<0: T=T[:,::-1]
    mesh(n,(P+np.array(at),N,T),mat)
def outside():
    A,G=parts(); m=mirrored
    mesh("Body",m(A["Body"]),RED); mesh("Roof",m(lipped(A["Roof"],12)),WHITE); mesh("Cladding",m(lipped(A["Cladding"],20)),CLAD); mesh("Window frame",m(lipped(inset(A["Window frame"],2.5),12)),GLOSS); mesh("Window posts",m(lipped(inset(A["Window posts"],2.5),8)),GLOSS); mesh("Under skin",m(A["Under skin"]),DARK)
    mesh("Cowl",m(lipped(inset(A["Cowl"],5),14)),CLAD); mesh("Screen edge",m(lipped(inset(A["Screen edge"],3),6)),GLOSS)
    mesh("Windscreen",m(lipped(inset(G["Windscreen"],3),5,True)),GLASS); f,b=split(G["Side glass"],lambda x,y,z:330-x); mesh("Front windows",m(lipped(inset(f,4),4,True)),GLASS); mesh("Back windows",m(lipped(inset(b,4),4,True)),PRIV); mesh("Rear screen",m(lipped(inset(G["Rear screen"],3),4,True)),PRIV)
    lamp,mid=split(G["Front lamp"],lambda x,y,z:y-250); mesh("Front band",m(lipped(inset(mid,3),20)),GLOSS); mesh("Lamp cover",m(lipped(inset(lamp,1.5),4,True)),CLEAR); mesh("Lamp housing",m(inset(lamp,48)),GLOSS); mesh("Lamp wall",m(wall(lamp,6,48)),GLOSS)
    t=G["Tail lamp"]; mesh("Tail cover",m(lipped(inset(t,1.5),4,True)),REDGLASS); mesh("Tail housing",m(join(inset(t,40),wall(t,6,40))),GLOSS)
    mesh("Intake",m(join(inset(A["Intake hole"],55),wall(A["Intake hole"],0,55))),DARK)
def wall(M,a,b): P,N,T=lipped(inset(M,a),b-a); k=len(M[0]); n=len(M[2]); return compact(P,N,T[n:])
def details():
    ys=[];y=775.;st=19.
    while y>262: ys.append(y); y-=st; st*=1.045
    for q in(1,-1):
        for k,y in enumerate(ys):
            if not any(abs(y-c)<41 for c in(655,548)): box(f"Day light {q}{k}",(9,5.5,66),{"color":"#ffffff","emission":"#fff6ea","emission_strength":5},(Xf(y,721)+27,q*y,721),b=2)
            box(f"Tail light {q}{k}",(8,7,56),{"color":"#5a0201","emission":"#ff0000","emission_strength":.6},(Xr(y,886)-22,q*y,886),b=2)
        for k,y in enumerate((655,548)):
            x=Xf(y,721)+40; add(f"Lens ring {q}{k}",{"lathe":[mm(*p) for p in((27,0),(34,0),(35,14),(29,16),(27,0))],"segments":64},CHROME,(x,q*y,721),(0,-90,0)); add(f"Lens {q}{k}",{"lathe":[mm(*p) for p in((0,-2),(27,-2),(27,2),(22,10),(12,16),(0,18))],"segments":64},{**CLEAR,"smooth_angle":60},(x,q*y,721),(0,-90,0)); add(f"Lamp glow {q}{k}",{"shape":"uv_sphere","radius":.009},{"color":"#ffffff","emission":"#f4f7ff","emission_strength":14},(x+12,q*y,721))
        blob(f"Mirror {'right' if q>0 else 'left'}",(125,205,128),RED,(-790,q*1022,1052),3.4,-.12); blob(f"Mirror foot {'right' if q>0 else 'left'}",(70,190,26),GLOSS,(-790,q*925,985),3.6); blob(f"Mirror glass {'right' if q>0 else 'left'}",(8,176,102),CHROME,(-727,q*1024,1052),4.)
        tube(f"Wiper {q}",[(x,y,Zt(x,np.array(y))+9) for x,y in((-1105,-330 if q<0 else 260),(-1085,-120 if q<0 else 420),(-1035,60 if q<0 else 640))],5,DARK)
        for k in range(18): y=15+k*31; box(f"Intake slat {q}{k}",(16,7,112),CLAD,(Xf(y,395)+18,q*y,395),b=2)
        for x in(-120,1290): blob(f"Rail foot {q}{x}",(110,26,34),GLOSS,(x,q*598,float(Zt(x,np.array(598.)))+8),3.)
        tube(f"Roof rail {q}",[(x,q*598,float(Zt(np.array(float(x)),np.array(598.)))+h) for x,h in((-175,8),(-100,26),(150,30),(600,30),(1100,30),(1270,26),(1345,8))],10,GLOSS)
    for n,x,z,r,q in(("Front plate",float(Xf(np.array(0.),np.array(560.)))-7,560,-90,-1),("Back plate",float(Xr(np.array(0.),np.array(730.)))+7,730,90,1)):
        box(n,(10,520,112),{"color":"#e9ebea","roughness":.45},(x,0,z),b=3); box(n+" strip",(11,40,110),{"color":"#123a9c","roughness":.45},(x+q*.5,-q*-1*0+(238 if q<0 else -238),z),b=2); add(n+" text",{"text":"SHAPE","size":.098,"depth":.002,"align":"center"},{"color":"#0c0c0c","roughness":.5},(x+q*6,0,z-35),(90,0,r))
def spokes():
    """Ten spokes in pairs, each bending in from the rim and out again to the hub, as (along the wheel's plane twice, outwards)."""
    L=[]
    for k in range(10):
        c=2*math.pi*(k//2)/5; sg=1 if k%2 else -1; u=np.linspace(0,1,26); r=40+212*u; a=c+sg*(.40-.17*u+.05*u*u)*np.clip(u*3+.55,0,1); depth=-13-25*np.sin(math.pi*np.clip(u*1.02,0,1))**1.2-3*u; w=23-6*u+7*np.exp(-u*9)+5*np.exp(-(1-u)*14); S=[(-1.3,-34),(-1.08,-7),(-.86,-1.4),(-.6,0),(.6,0),(.86,-1.4),(1.08,-7),(1.3,-34)]
        e=np.stack([np.cos(a),np.sin(a)],1); t=np.gradient(e*r[:,None],axis=0); t/=np.linalg.norm(t,axis=1,keepdims=True); n=np.stack([-t[:,1],t[:,0]],1); P=np.stack([np.concatenate([e*r[:,None]+n*(w*b)[:,None]*.62,(depth+h)[:,None]],1) for b,h in S],1); L.append(shaded(P))
    return join(*L)
def shaded(P,wrap=True):
    """A closed tube of points (rows, around) as a mesh with caps; smooth_angle shades it later."""
    n,m,_=P.shape; i=np.arange(n-1)[:,None]*m+np.arange(m)[None]; j=np.arange(n-1)[:,None]*m+(np.arange(m)[None]+1)%m; T=np.concatenate([np.stack([i,j,j+m],-1).reshape(-1,3),np.stack([i,j+m,i+m],-1).reshape(-1,3),[[0,k+1,k] for k in range(1,m-1)],[[(n-1)*m,(n-1)*m+k,(n-1)*m+k+1] for k in range(1,m-1)]]); Q=P.reshape(-1,3)
    if np.einsum("ij,ij->i",Q[T[:,0]],np.cross(Q[T[:,1]],Q[T[:,2]])).sum()<0: T=T[:,::-1]
    N=np.zeros_like(Q); c=np.cross(Q[T[:,1]]-Q[T[:,0]],Q[T[:,2]]-Q[T[:,0]]); [np.add.at(N,T[:,k],c) for k in range(3)]; return Q,N/(np.linalg.norm(N,axis=1,keepdims=True)+1e-9),T
def spoiler():
    """The lip that carries the roof past the rear window and ends in a sharp edge."""
    rows=[]
    for y in np.linspace(-655,655,61):
        k=(1-abs(y/655)**7)**.6*.97+.03; x0=float(Xr(np.array(y),np.array(1440.))); z=lambda x:float(Zt(np.array(x),np.array(y))); a=x0-120*k; b=x0+72*k; c=x0-20*k; rows.append([(a,y,z(a)-2),(c,y,z(c)+3),(b,y,z(b)+1),(b+3,y,z(b)-4),(b-4,y,z(b)-13),(c,y,z(c)-13-19*k),(a,y,z(a)-12-20*k)])
    return shaded(np.array(rows,float))
def wheels():
    SP=spokes()
    w=5
    for i,x in enumerate(AX):
        for q in(1,-1):
            n=f"{('front','back')[i]} {('right','left')[q<0]}"; at=(x,q*(916+APART[0]),RW); y0=-228
            tread=[(369,y0+22),(374,y0+45)]
            for g in(-172,-132,-92,-52): tread+=[(374,g-w),(366,g-w+1),(366,g+w-1),(374,g+w)]
            turned("Tire "+n,[(275,y0+8),(300,y0),(345,y0+2)]+tread+[(374,-32),(369,-13),(357,-3),(343,.5),(341,2.5),(334,2.5),(332,.5),(300,1),(286,0),(284,2),(277,2),(275.5,-3),(275,-10),(275,y0+8)],RUBBER,at,q,160)
            turned("Rim barrel "+n,[(252,-10),(268,-6),(273,-10),(271,-20),(250,-36),(243,-62),(240,-200),(262,-215),(262,-222),(234,-210),(234,-50),(252,-10)],ALLOY,at,q)
            K=np.array([[1,0,0],[0,0,q],[0,1,0]],float); P,N,T=SP; mesh("Spokes "+n,(np.stack([P[:,0],q*P[:,2],P[:,1]],1)+np.array([x,q*(916+APART[0]),RW]),np.stack([N[:,0],q*N[:,2],N[:,1]],1),T if q<0 else T[:,::-1]),{**ALLOY,"smooth_angle":32})
            turned("Hub cap "+n,[(0,-10),(27,-11),(31,-15),(32,-24),(0,-24)],GLOSS,at,q,64)
            for k in range(5): t=2*math.pi*k/5+.31; turned(f"Wheel nut {n} {k}",[(0,-14),(8,-14),(9,-20),(0,-20)],STEEL,(x+52*math.cos(t),q*(916+APART[0]),RW+52*math.sin(t)),q,6)
            turned("Brake disc "+n,[(80,-96),(168,-96),(168,-120),(80,-120),(80,-96)],STEEL,at,q); turned("Brake bell "+n,[(0,-70),(78,-72),(82,-120),(0,-120)],DARK,at,q); box("Caliper "+n,(92,62,150),{"color":"#a9abad","roughness":.35,"metallic":.5},(x+(125 if i==0 else -125),q*(916+APART[0]-108),RW+38),(0,(18 if i==0 else -18),0),14)
            t=np.radians(np.linspace(-14,194,70)); a=[[(ARCH+5)*math.cos(k)/1000,(ARCH+5)*math.sin(k)/1000] for k in t]+[[(ARCH-1)*math.cos(k)/1000,(ARCH-1)*math.sin(k)/1000] for k in t[::-1]]; add("Arch liner "+n,{"extrusion":[[round(u,5),round(v,5)] for u,v in a],"height":.36},DARK,(x,q*735,CZ),(90,0,0)); a=[[(ARCH)*math.cos(k)/1000,(ARCH)*math.sin(k)/1000] for k in t]; add("Arch wall "+n,{"extrusion":[[round(u,5),round(v,5)] for u,v in a],"height":.01},DARK,(x,q*556,CZ),(90,0,0))
def grass():
    """Patches of our own meadow: single blades, bent by the wind, and a few taller stalks with seed heads."""
    r=np.random.default_rng(11); names=[]
    for k,(n,lo,hi,wide,cols) in enumerate(((3000,70,190,5.5,("#4d5a22","#6f7431","#8f8745")),(3000,90,240,5.,("#6a6a2e","#93864a","#b09c60")),(2600,60,170,6.,("#3f4f1f","#5f6a2c","#857d3e")),(520,300,560,3.2,("#8d7a47","#ad9660","#c5ae78")))):
        a=r.uniform(0,2*math.pi,n); rad=1350*np.sqrt(r.uniform(0,1,n)); c=r.normal(0,1,(n,2))*60; x=rad*np.cos(a)+c[:,0]; y=rad*np.sin(a)+c[:,1]
        h=r.uniform(lo,hi,n); f=r.uniform(0,2*math.pi,n); lean=h*r.uniform(.1,.75,n); w=wide*r.uniform(.7,1.3,n)/2; t=np.array([0,.4,.75,1]); P=[];N=[]
        for i,s in enumerate(t):
            b=w*(1,.9,.6,.08)[i] if k<3 else w*(.5,.45,1.9,.3)[i]; cx=x+np.cos(f)*lean*s**2+18*s**2; cy=y+np.sin(f)*lean*s**2; cz=h*(s-.18*s**2)
            for q in(-1,1): P.append(np.stack([cx-np.sin(f)*b*q,cy+np.cos(f)*b*q,cz],-1)); N.append(np.stack([.45*np.cos(f)-.3*q*np.sin(f),.45*np.sin(f)+.3*q*np.cos(f),0*f+.8],-1))
        P=np.stack(P,1).reshape(-1,3); N=np.stack(N,1).reshape(-1,3); N/=np.linalg.norm(N,axis=1,keepdims=True); o=np.arange(n)[:,None]*8; T=np.concatenate([o+np.array(q) for i in range(3) for q in((2*i,2*i+1,2*i+3),(2*i,2*i+3,2*i+2))])
        mesh(f"Meadow {k}",(P+np.array([0,0,-60000.]),N,T),{"graph":{"coordinates":"world","nodes":{"n":{"type":"noise","scale":.35,"detail":4},"c":{"type":"color_ramp","fac":"n","stops":[[.32,cols[0]],[.5,cols[1]],[.68,cols[2]]]}},"output":{"base_color":"c","roughness":.75}}}); names.append(f"Meadow_{k}")
    return names
def panorama():
    """The surroundings: evening sky with long clouds and a low sun, fields, and a spruce forest far off."""
    f=OUT/"car/evening.hdr"; me=Path(__file__).read_text(encoding="utf-8").split("def panorama")[1].split("VIEWS=")[0]; key=OUT/"car/evening.key"
    if f.exists() and key.exists() and key.read_text(encoding="utf-8")==me: return f.as_posix()
    w,h=6144,3072; r=np.random.default_rng(5); el=(.5-(np.arange(h)+.5)/h)[:,None]*180; az=((np.arange(w)+.5)/w*360)[None]
    n=lambda sx,sy:(lambda q:q/q.std())(gaussian_filter(r.standard_normal((h,w)).astype("f4"),(sy*1.5,sx*1.5),mode=("nearest","wrap"))); e=np.clip(el/90,0,1)[...,None]; a=(1-e)**5
    sky=np.array([1.25,1.02,.80])*a*1.25+np.array([.20,.33,.58])*(1-a); sky=np.broadcast_to(sky,(h,w,3)).copy(); d=np.hypot((az-140)*.8,el-12); glow=np.exp(-(d/28)**2)[...,None]
    c=(.62*n(190,9)+.36*n(60,5)+.2*n(18,3)); c=np.clip((c-.05)/1.1,0,1)*np.clip((el-3)/8,0,1)*np.exp(-np.clip(el-14,0,99)/42); c=c[...,None]; sky=sky*(1-.8*c)+(np.array([1.35,1.18,1.05])*(1+1.3*glow)-.35*np.clip(n(60,6),0,1.5)[...,None])*.8*c
    sky+=np.array([1.,.70,.38])*(11*np.exp(-(d/5.5)**2)[...,None]+1.7*glow)
    x=np.arange(w); H=np.zeros(w); base=1.5+.55*(lambda q:q/q.std())(gaussian_filter1d(r.standard_normal(w),225,mode="wrap"))
    for k in range(1500):   # one spruce after another
        c0=r.uniform(0,w); t=r.uniform(.55,1.25); d_=np.abs((x-c0+w/2)%w-w/2); H=np.maximum(H,(np.clip(base,.7,3)*t*1.35)*(1-d_/r.uniform(7,16)))
    H=np.maximum(H,np.clip(base,.6,3)*.72); tree=gaussian_filter(np.clip((H[None]-el)/.06,0,1),(.9,.9))[...,None]; col=np.array([.060,.072,.052])*(1+.35*np.clip(n(1.6,5),-1.5,2))[...,None]+np.array([.10,.085,.070])*glow+np.array([.035,.04,.045]); im=sky*(1-tree)+col*tree
    g=np.clip(-el/.12,0,1)[...,None]; fld=np.array([.30,.255,.12])*(1+.16*n(70,1.2))[...,None]*(1+.6*glow); road=np.array([.10,.10,.10]); q=np.clip((-el-9)/8,0,1)[...,None]; im=im*(1-g)+(fld*(1-q)+road*q)*g; im=np.maximum(im,1e-4); m=im.max(-1); k=np.floor(np.log2(m))+1; b=np.concatenate([np.clip(im*(256/2**k)[...,None],0,255),(k+128)[...,None]],-1).astype("uint8")
    f=OUT/"car/evening.hdr"; f.write_bytes(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n"+f"-Y {h} +X {w}\n".encode()+b.tobytes()); key.write_text(me,encoding="utf-8"); return f.as_posix()
VIEWS={"front":((-6.0,-5.1,1.35),(-.15,.0,.70),62),"side":((0,-12.5,1.15),(0,0,.76),92),"back":((6.1,-5.0,1.55),(.12,0,.72),62),"nose":((-4.3,-2.3,1.0),(-1.7,-.35,.68),70)}
def main():
    turn=next((float(v[4:]) for v in sys.argv if v.startswith("turn")),None); a=[int(v) for v in sys.argv[1:] if v.isdigit()] or [960,540,24,18]; views=[v for v in sys.argv[1:] if v in VIEWS] or ["front","side","back"]
    grass(); outside(); details(); wheels(); box("Cabin floor",(2700,1500,30),FABRIC2,(520,0,345),b=4); box("Bulkhead",(30,1500,560),DARK,(-860,0,640),b=4); from car_inside import interior; interior(); [O.pop(f"Curtain airbag {s}") for s in("left","right")]; mesh("Spoiler",spoiler(),{**WHITE,"smooth_angle":35})   # the side airbags lie hidden behind the roof lining
    asphalt={"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":160,"detail":3},"b":{"type":"noise","scale":1.3,"detail":4},"c":{"type":"color_ramp","fac":"n","stops":[[.3,"#1d1d1e"],[.6,"#3b3a39"],[.8,"#6a6763"]]},"r":{"type":"map_range","value":"b","from_min":.35,"from_max":.65,"to_min":.35,"to_max":.8}},"output":{"base_color":"c","roughness":"r","bump":"n","bump_depth":.003}}}
    O["Road"]={"make":{"shape":"box","dimensions":[90,9,.1]},"material":asphalt,"location":[0,0,-.05]}; O["Verge"]={"make":{"shape":"box","dimensions":[160,160,.1]},"material":{"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":2.2,"detail":6},"c":{"type":"color_ramp","fac":"n","stops":[[.3,"#6b5f30"],[.5,"#8f7f45"],[.7,"#b39a5c"]]}},"output":{"base_color":"c","roughness":1,"bump":"n","bump_depth":.05}}},"location":[0,0,-.09]}
    for q in(1,): O[f"Road line {q}"]={"make":{"shape":"box","dimensions":[90,.12,.004]},"material":{"color":"#c9c6bd","roughness":.7},"location":[0,q*3.7,.002]}
    st=[{"tool":"apply_scene","arguments":{"objects":{},"mode":"replace","capture":False}}]+[{"tool":"import_mesh","arguments":{"path":(OUT/f"car/{f}.ply").as_posix()}} for f,_ in MESH]
    O["Field"]={"make":{"shape":"box","dimensions":[170,64,.06]},"material":{"color":"#4a4424","roughness":1},"location":[0,5.4+32,-.045]}
    st+=[{"tool":"apply_scene","arguments":{"objects":{**O,**{f:{"material":m} for f,m in MESH}},"environment":{"sky":"image","image":panorama(),"show_sky":True,"ambient":1.0,"sun_strength":0,"view_transform":"agx","exposure":.9,"sky_rotation":ROT},"capture":False}},{"tool":"scatter_objects","arguments":{"source":["Meadow_0","Meadow_1","Meadow_2"],"target":"Field","count":4200,"keep_apart":False,"avoid_objects":False,"uncovered_only":False,"scale_range":[.8,1.25],"group":"Meadow"}},{"tool":"scatter_objects","arguments":{"source":"Meadow_3","target":"Field","count":640,"keep_apart":False,"avoid_objects":False,"uncovered_only":False,"scale_range":[.7,1.2],"seed":4,"group":"Stalks"}},{"tool":"save_scene","arguments":{"path":(OUT/"car.shapeword").as_posix(),"overwrite":True}}]
    for v in views:
        at,look,lens=VIEWS[v]; st+=[{"tool":"apply_scene","arguments":{"environment":{"sky_rotation":turn if turn is not None else {"back":120,"side":180}.get(v,0)},"objects":{"Camera":{"camera":{"lens":lens,"fstop":5.6,"focus_distance":round(math.dist(at,look)-.9,2)},"location":list(at),"look_at":list(look)}},"capture":False}},{"tool":"render_image","arguments":{"camera":"Camera","width":a[0],"height":a[1],"samples":a[2],"max_seconds":a[3],"denoise":"raw" not in sys.argv,"path":f"car_{v}.png","overwrite":True}}]
    f=OUT/"car/steps.json"; f.write_text(json.dumps({"steps":st})); p=subprocess.run([str(EXE),"--run",str(f),"--out",str(OUT)],capture_output=True,text=True,encoding="utf-8",errors="replace"); print(p.returncode,len(MESH)+len(O),"parts"); print("\n".join(l[:330] for l in (p.stdout+p.stderr).splitlines() if "import_mesh: ok" not in l))
if __name__=="__main__": import car; car.main()     # the module itself, so that car_inside shares its lists
