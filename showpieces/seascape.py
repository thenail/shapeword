"""Rocky islands in the sea under cumulus clouds. python seascape.py [width height samples seconds]

Everything is computed: the islands are ridges roughened by noise and worn by running water, grass
and rock follow the slope, foam follows the shoreline, the clouds are marched through 3D noise.
Meters here are the scene's own. Stages are cached in out/seascape; delete the folder, or name
stages (terrain, sky), to make them again: python seascape.py sky 960 540 64 60"""
import json,subprocess,sys,time
from multiprocessing import Pool
import numpy as np
from scipy.ndimage import distance_transform_edt,gaussian_filter,map_coordinates,zoom
from kit import EXE,OUT
DIR=OUT/"seascape"; GPU="gpu" in sys.argv; F=35/36*1920                                     # focal length in pixels of a 1920x1080 picture
CAM_Z,HORIZON=3.0,778; SUN=np.array([.86,-.34,.40]); SUN=SUN/np.linalg.norm(SUN)
sm=lambda a,b,x:(lambda t:t*t*(3-2*t))(np.clip((x-a)/(b-a),0,1))
def P(px,py,d): return ((px-960)/F*d,d,CAM_Z+(HORIZON-py)/F*d)       # a pixel of the picture, d meters away

# ---- noise
def perlin(x,y,seed):
    g=np.random.default_rng(seed).random((256,256),dtype=np.float32)*2*np.pi; gx,gy=np.cos(g),np.sin(g)
    i,j=np.floor(x).astype(np.int32),np.floor(y).astype(np.int32); u,v=(x-i).astype(np.float32),(y-j).astype(np.float32); i&=255; j&=255; k,l=(i+1)&255,(j+1)&255
    a=gx[j,i]*u+gy[j,i]*v; b=gx[j,k]*(u-1)+gy[j,k]*v; c=gx[l,i]*u+gy[l,i]*(v-1); d=gx[l,k]*(u-1)+gy[l,k]*(v-1)
    s,t=u*u*u*(u*(u*6-15)+10),v*v*v*(v*(v*6-15)+10); return 1.5*((a+(b-a)*s)*(1-t)+(c+(d-c)*s)*t)
def fbm(x,y,seed,n=5,gain=.5): return sum(gain**k*perlin(x*2**k,y*2**k,seed+k) for k in range(n))
def ridged(x,y,seed,n=5,gain=.5):
    out,w=0,1.
    for k in range(n): r=(1-np.abs(perlin(x*2**k,y*2**k,seed+k)))**2*w; out=out+gain**k*r; w=np.clip(r*1.6,0,1)
    return out/(1.35)

# ---- islands: crest lines as (pixel x, pixel y, distance), and how far their slopes reach
CRESTS=[
 (17,[(822,640,137),(905,520,137),(950,492,137),(1010,488,136),(1040,540,132)]),                    # the peak behind
 (18,[(1000,585,117),(1035,514,118),(1080,545,119),(1120,531,120),(1165,562,121),(1225,612,122),(1290,634,124),(1370,710,125),(1470,775,122)]),
 (11,[(1035,530,118),(985,640,112),(950,690,109),(840,765,108),(690,790,107),(610,822,106)]),       # spurs toward the viewer
 (9,[(1120,535,119),(1130,660,112),(1160,770,107)]),
 (10,[(990,620,116),(850,655,117),(790,690,117),(700,770,116)]),
 (13,[(820,640,137),(740,650,136),(660,632,136),(590,680,137),(525,680,138),(455,720,140),(390,772,141)]),
 (12,[(1290,634,142),(1345,657,146),(1395,672,150),(1460,715,152),(1540,755,154)]),
 (7,[(1470,775,122),(1560,752,122),(1650,718,124),(1710,745,123),(1760,772,119),(1860,798,116)]),   # low land on the right
 (5,[(1600,780,112),(1700,755,113),(1790,775,112),(1880,800,111)]),
 (3.2,[(300,822,112),(400,819,108),(520,816,106),(620,815,106)]),(2.4,[(1540,836,95),(1660,828,96),(1800,826,97),(1930,826,98)]),   # reefs
 (12,[(1660,745,190),(1770,716,190),(1830,750,188)]),(16,[(1790,718,240),(1850,722,240),(1885,724,240),(1910,752,238)]),
 (9,[(-60,740,64),(20,712,62),(55,700,62),(100,735,61),(190,795,60),(270,816,58)]),                 # the shore on the left
 (6.5,[(-200,690,30),(-60,700,30),(0,738,31),(60,800,32),(120,850,33)]),(4.5,[(60,850,29),(170,862,30),(250,890,31),(330,905,33)]),
 (5.5,[(-300,800,22),(-60,850,23),(60,872,24),(200,905,26),(300,935,27.5),(395,962,28.5)])]
def crest(x,y,reach,line,k):
    """Height under one crest line: steep at the top, running out toward the water."""
    pts=np.array([P(*p) for p in line]); best=np.full(x.shape,-3.,np.float32)
    for (ax,ay,az),(bx,by,bz) in zip(pts,pts[1:]):
        t=np.clip(((x-ax)*(bx-ax)+(y-ay)*(by-ay))/((bx-ax)**2+(by-ay)**2),0,1); d=np.hypot(x-ax-t*(bx-ax),y-ay-t*(by-ay)); z=az+t*(bz-az)
        q=np.sqrt(d*d+(.03*reach)**2)-.03*reach; best=np.maximum(best,(z+1.6)*(1-np.clip(q/(1.3*reach),0,1))**1.6-1.6)
    return best
def erode(h,cell,drops,seed,batches=7,steps=45):
    """Drops of water run downhill, take rock along where they are fast and leave it where they slow down."""
    rng=np.random.default_rng(seed); H,W=h.shape; h=h.astype(np.float64)/cell; wet=np.argwhere(h>0)
    for _ in range(batches):
        s=wet[rng.integers(0,len(wet),drops)]+rng.random((drops,2)); y,x=s[:,0],s[:,1]; vx=np.zeros(drops); vy=vx.copy(); sp=vx+1.; water=vx+1.; load=vx.copy()
        for _ in range(steps):
            y=np.clip(y,1,H-3); x=np.clip(x,1,W-3); i,j=y.astype(int),x.astype(int); v,u=y-i,x-j; at=i*W+j; f=h.ravel()
            a,b,c,d=f[at],f[at+1],f[at+W],f[at+W+1]; gx=(b-a)*(1-v)+(d-c)*v; gy=(c-a)*(1-u)+(d-b)*u; z=a*(1-u)*(1-v)+b*u*(1-v)+c*(1-u)*v+d*u*v
            vx=vx*.15-gx*.85; vy=vy*.15-gy*.85; l=np.hypot(vx,vy)+1e-9; vx/=l; vy/=l; X,Y=np.clip(x+vx,1,W-3),np.clip(y+vy,1,H-3)
            I,J=Y.astype(int),X.astype(int); V,U=Y-I,X-J; A=I*W+J; drop=z-(f[A]*(1-U)*(1-V)+f[A+1]*U*(1-V)+f[A+W]*(1-U)*V+f[A+W+1]*U*V)
            cap=np.clip(drop,.02,2)*sp*water*3; more=load>cap; dz=np.where(drop<0,np.minimum(-drop,load),np.where(more,(load-cap)*.25,-np.minimum((cap-load)*.25,np.maximum(drop,0)*.5)))
            dz=np.where(z<-1,0,dz); load-=dz; dz=np.clip(dz,-.25,.25)
            h+=np.bincount(np.concatenate([at,at+1,at+W,at+W+1]),np.concatenate([dz*(1-u)*(1-v),dz*u*(1-v),dz*(1-u)*v,dz*u*v]),H*W).reshape(H,W)
            sp=np.sqrt(np.clip(sp*sp+drop*.6,.01,16)); water*=.97; x,y=X,Y
    return (h*cell).astype(np.float32)
def ply(path,pos,faces,uv=None):
    cols=[("x","<f4"),("y","<f4"),("z","<f4")]+([("s","<f4"),("t","<f4")] if uv is not None else []); v=np.empty(len(pos),cols)
    for k,c in enumerate("xyz"): v[c]=pos[:,k]
    if uv is not None: v["s"],v["t"]=uv[:,0],uv[:,1]
    f=np.empty(len(faces),[("n","u1"),("i","<i4",(3,))]); f["n"]=3; f["i"]=faces
    head="ply\nformat binary_little_endian 1.0\nelement vertex %d\n%selement face %d\nproperty list uchar int vertex_indices\nend_header\n"%(len(v),"".join(f"property float {c}\n" for c,_ in cols),len(f))
    path.write_bytes(head.encode()+v.tobytes()+f.tobytes())
# name: x and y range, cell size, size of the crags, foam width
PATCHES={"Main islands":((-60,63),(86,172),.08,1.,1.7),"Far islands":((63.2,140),(135,262),.2,1.6,2.5),"Near shore":((-46,-3),(12,80),.045,.42,.95)}
def terrain(name):
    (x0,x1),(y0,y1),cell,big,foam=PATCHES[name]; t=time.time(); seed=sorted(PATCHES).index(name)*100+7
    def grid(c): return np.meshgrid(np.arange(x0,x1,c,dtype=np.float32),np.arange(y0,y1,c,dtype=np.float32))
    c2=cell*2; x,y=grid(c2); q=6*big; wx,wy=x+1.7*big*fbm(x/q,y/q,seed,4),y+1.7*big*fbm(x/q,y/q,seed+20,4); h=np.full(x.shape,-3.,np.float32)
    for k,(reach,line) in enumerate(CRESTS):
        g=crest(wx,wy,reach,line,k); s=.5*big; m=np.clip(.5+.5*(g-h)/s,0,1); h=h+(g-h)*m+s*m*(1-m)*.5                                     # soft union
    up=.07+.93*sm(-.3,9*big,h); h=h+up*big*(2.7*(ridged(wx/(9*big),wy/(9*big),seed+40,5,.42)-.5)+.45*fbm(x/(3*big),y/(3*big),seed+50,4))
    h=h+.5*big*fbm(x/(5*big),y/(5*big),seed+60,5)*sm(-2,0,h); h=erode(h,c2,min(40000,h.size//12),seed)
    X,Y=grid(cell); H=map_coordinates(h,[(Y-y0)/c2,(X-x0)/c2],order=1,mode="nearest"); a=sm(-.3,1.2*big,H)
    H=H+a*big*(.30*(ridged(X/(1.9*big),Y/(1.9*big),seed+70,5,.48)-.5)+.045*fbm(X/(.4*big),Y/(.4*big),seed+80,3,.5))+(1-a)*.05*big*fbm(X/(.6*big),Y/(.6*big),seed+90,4)
    # the mesh, without what lies deep under water
    keep=H>-.5; q=keep[:-1,:-1]|keep[1:,:-1]|keep[:-1,1:]|keep[1:,1:]; W=H.shape[1]; i=np.flatnonzero(np.pad(q,((0,1),(0,1))))
    f=np.concatenate([np.stack([i,i+1,i+W+1],1),np.stack([i,i+W+1,i+W],1)]); used,f=np.unique(f,return_inverse=True)
    ply(DIR/f"{name}.ply",np.stack([X.ravel()[used],Y.ravel()[used],H.ravel()[used]],1),f.reshape(-1,3))
    # foam: white where the water meets rock, in torn streaks farther out
    from PIL import Image
    away=distance_transform_edt(H<0).astype(np.float32)*cell; n=.5+.5*fbm(X/(2.4*big),Y/(1.3*big),seed+95,5,.6); w=foam*(.25+2.2*np.clip(n-.3,0,1)); lace=np.abs(fbm(X/(2.6*big),Y/(1.1*big),seed+97,3,.4))
    alpha=np.maximum(1-sm(.25,1,away/w),.55*(1-sm(.02,.13,lace))*(1-sm(.7,2.0,away/w)))*(away>0)
    e=6; edge=np.ones_like(alpha); edge[:e]=edge[-e:]=0; edge[:,:e]=edge[:,-e:]=0; alpha=gaussian_filter(alpha,.7)*edge
    im=np.full((*alpha.shape,4),246,np.uint8); im[...,3]=np.clip(alpha*255,0,255); im=Image.fromarray(im[::-1]); im.thumbnail((4000,4000)); im.save(DIR/f"{name} foam.png")
    ply(DIR/f"{name} foam.ply",np.array([[x0,y0,.02],[x1,y0,.02],[x1,y1,.02],[x0,y1,.02]]),np.array([[0,1,2],[0,2,3]]),np.array([[0,0],[1,0],[1,1],[0,1]]))
    return f"{name}: {len(used)} points, top {H.max():.1f} m, {time.time()-t:.0f} s"

# ---- sky: clouds in a box of air 32 x 30 km, lit from the sun, in kilometers
AZ,EL,SKY_W=54,34,8192
VX,VY,VZ,VC=(-16,16),(1.5,31.5),(1.0,4.2),.08
def tile3(n,freqs,seed):
    """Tiling 3D noise."""
    rng=np.random.default_rng(seed); out=np.zeros((n,n,n),np.float32)
    for f,a in freqs: g=rng.random((f,f,f),dtype=np.float32); out+=a*zoom(np.pad(g,2,mode="wrap"),n/f,order=3,mode="grid-wrap",grid_mode=True)[2*n//f:2*n//f+n,2*n//f:2*n//f+n,2*n//f:2*n//f+n]
    return (out-out.mean())/out.std()
def wrap(t,z,y,x): n=t.shape[0]; return map_coordinates(t,[z%n,y%n,x%n],order=1,mode="grid-wrap")
def clouds():
    x=np.arange(*VX,VC,dtype=np.float32); y=np.arange(*VY,VC,dtype=np.float32); z=np.arange(*VZ,VC,dtype=np.float32)
    Yg,Xg=np.meshgrid(y,x,indexing="ij"); cover=.42*fbm(Xg/4,Yg/5,11,5)-.02
    # the great cloud behind the mountain, a bank on the right, one low on the left: azimuth, distance, half width, half depth, how much, how tall
    tall=np.full(Xg.shape,.55,np.float32); az=np.degrees(np.arctan2(Xg,Yg)); r=np.hypot(Xg,Yg)
    for a,d,wa,wd,k,top in((-2,7.0,17,2.1,.80,1.75),(5,5.2,9,1.0,.75,1.1),(19,13,10,2.6,.85,1.9),(-24,17,9,3,.8,1.9),(-6,21,7,3,.6,2.0),(-25,6.5,5,.7,.42,.4)):
        b=np.exp(-((az-a)/wa)**4-((r-d)/wd)**2); cover=cover+k*b; tall=np.maximum(tall,top*np.sqrt(b))
    t=tile3(128,((4,1.),(8,.62),(16,.4),(32,.24)),5); Z,Y,X=np.meshgrid(z,y,x,indexing="ij"); n=wrap(t,Z*26,Y*26,X*26)
    up=(Z-VZ[0])/tall[None]; shape=sm(0,.10,up)*(1-np.clip(up,0,2)**2.2); d=cover[None]*1.25+.20*n-.30-(1-shape)*.75
    d=np.clip(d*2.2,0,1).astype(np.float32); dark=np.zeros_like(d); step=.16                                                                 # light that reaches each place
    s=[SUN[2],SUN[1],SUN[0]]; g=np.indices(d.shape,dtype=np.float32)
    for k in range(1,11): dark+=step*map_coordinates(d,[g[a]+s[a]*k*step/VC for a in range(3)],order=1,cval=0)
    return d,dark,tile3(128,((8,1.),(16,.7),(32,.5),(64,.35)),9)
def strip(job):
    rows,w=job; d,dark,t=(np.load(DIR/f"sky_{k}.npy",mmap_mode="r") for k in("d","dark","t")); el=np.radians(90-(rows+.5)*360/SKY_W); az=np.radians((np.arange(w)+.5)*360/SKY_W-AZ)
    E,A=np.meshgrid(el,az,indexing="ij"); E,A=E.ravel(),A.ravel(); rx,ry,rz=np.cos(E)*np.sin(A),np.cos(E)*np.cos(A),np.sin(E); near,far=VZ[0]/rz,np.minimum(VZ[1]/rz,31/np.cos(E)); n=80
    col=np.zeros((len(E),3),np.float32); T=np.ones(len(E),np.float32); live=np.flatnonzero(near<far); near=np.maximum(near,2); step=(far-near)/n; jit=np.random.default_rng(int(rows[0])).random(len(E))
    mu=rx*SUN[0]+ry*SUN[1]+rz*SUN[2]; phase=.8+.35*mu*mu; sun=np.array([1.,.93,.83])*1.18; amb=np.array([.36,.45,.56])
    for k in range(n):
        live=live[T[live]>.01]
        if not len(live): break
        s=near[live]+(k+jit[live])*step[live]; x,y,z=rx[live]*s,ry[live]*s,rz[live]*s; c=[(z-VZ[0])/VC,(y-VY[0])/VC,(x-VX[0])/VC]; q=map_coordinates(d,c,order=1,cval=0); m=q>.004
        if not m.any(): continue
        L,x,y,z,q,s=live[m],x[m],y[m],z[m],q[m],s[m]; c=[v[m] for v in c]
        q=np.clip(q-.13*(1-q)*(1.1+wrap(t,z*52,y*52,x*52))-.05*(1.1+wrap(t,z*170,y*170,x*170)),0,1); m=q>0; L,z,q,s=L[m],z[m],q[m],s[m]; c=[v[m] for v in c]
        o=map_coordinates(dark,c,order=1,cval=0)*9; lit=(.62*np.exp(-o)+.38*np.exp(-.22*o))*phase[L]; up=np.clip((z-VZ[0])/1.6,0,1); a=1-np.exp(-q*step[L]*16)
        c3=lit[:,None]*sun+(.62+.5*up)[:,None]*amb; haze=(1-np.exp(-s/34))[:,None]; c3=c3*(1-haze)+haze*np.array([.50,.70,.80]); col[L]+=(T[L]*a)[:,None]*c3; T[L]*=1-a
    return col.reshape(len(rows),w,3),T.reshape(len(rows),w)
def rgbe(path,im):
    m=np.maximum(im.max(-1),1e-9); f,e=np.frexp(m); out=np.empty((*m.shape,4),np.uint8); out[...,:3]=np.clip(im*(f*256/m)[...,None],0,255); out[...,3]=e+128
    path.write_bytes(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n"%m.shape+out.tobytes())
def sky(pool):
    t=time.time()
    for k,v in zip(("d","dark","t"),clouds()): np.save(DIR/f"sky_{k}.npy",v)
    W,H=SKY_W,SKY_W//2; per=W/360; w=int(2*AZ*per); r0,r1=int((90-EL)*per),H//2; parts=pool.map(strip,[(np.arange(a,min(a+24,r1)),w) for a in range(r0,r1,24)],1)
    col=np.concatenate([p[0] for p in parts]); T=np.concatenate([p[1] for p in parts])
    el=np.radians(90-(np.arange(H)+.5)/per); u=np.clip(np.sin(el),0,1)[:,None]; blue=np.array([.028,.20,.46])+(np.array([.27,.61,.76])-np.array([.028,.20,.46]))*np.exp(-u/.19)
    blue[H//2:]=blue[H//2-1]*np.array([.55,.6,.65]); im=np.repeat(blue[:,None],W,1).astype(np.float32)
    e=np.ones_like(T); k=int(5*per); e*=sm(0,1,np.arange(len(T))/k)[:,None]; q=np.arange(w); e*=sm(0,1,np.minimum(q,w-1-q)/k)[None]
    # +y is a quarter of the way in: u = 1/2 - azimuth/360, counted from +x toward +y
    a=W//4-w//2; win=im[r0:r1,a:a+w]; im[r0:r1,a:a+w]=win*(1-e*(1-T))[...,None]+col*e[...,None]; rgbe(DIR/"sky.hdr",im)
    from PIL import Image
    Image.fromarray((np.clip(im[r0:r1,a:a+w],0,1)**(1/2.2)*255).astype(np.uint8)).save(DIR/"sky.png"); return f"sky {time.time()-t:.0f} s"

# ---- materials
def land(big):
    n=lambda s,d,seed,**k:{"type":"noise","vector":"at.world","scale":s/big,"detail":d,"seed":seed,**k}; m=lambda op,a,b=0,c=0:{"type":"math","operation":op,"a":a,"b":b,"c":c}; mix=lambda f,a,b,blend="mix":{"type":"mix","fac":f,"a":a,"b":b,"blend":blend}
    return {"graph":{"coordinates":"object","nodes":{"at":{"type":"coordinates"},"up":{"type":"separate","vector":"at.normal"},"pos":{"type":"separate","vector":"at.world"},
        "wide":n(.22,4,1),"fine":n(2.6,7,2,roughness=.65),"grit":n(9,5,3,roughness=.7),"patch":n(.8,6,4,roughness=.62),
        "rock":{"type":"color_ramp","fac":"fine","stops":[[.30,"#2e2621"],[.47,"#6d5a4b"],[.60,"#94816f"],[.75,"#b8a592"]]},
        "moss":{"type":"color_ramp","fac":"patch","stops":[[.32,"#3f240c"],[.45,"#704516"],[.56,"#80611f"],[.70,"#666322"]]},
        "mossy":mix(.55,"moss","speck","overlay"),"speck":{"type":"color_ramp","fac":"grit","stops":[[.3,"#202020"],[.7,"#e0e0e0"]]},
        # moss lies where the ground is not too steep, in patches, and not down at the water
        "s1":m("multiply_add","patch",.75,"up.z"),"s2":m("multiply_add","wide",.45,"s1"),"flat":m("smoothstep","s2",.92,1.22),
        "z1":m("multiply_add","wide",3.0*big,"pos.z"),"dry":m("smoothstep","z1",1.9*big,3.6*big),"cover":m("multiply","flat","dry"),
        "land":mix("cover","rock","mossy"),"z2":m("multiply_add","fine",.5*big,"pos.z"),"above":m("smoothstep","z2",.30*big,.75*big),"wet":mix(.75,"rock","#2b2521","multiply"),"all":mix("above","wet","land"),
        "rough":{"type":"map_range","value":"above","to_min":.35,"to_max":.92},"b":mix(.4,"fine","grit"),
        # air between here and there, as a glow: fog in the render would need far more samples
        "air":{"type":"map_range","value":"pos.y","from_min":100,"from_max":260,"to_min":0,"to_max":.42},"kept":mix("air","all","#000000"),"glow":mix("air","#000000","#7fb4cc")},
      "output":{"base_color":"kept","emission":"glow","roughness":"rough","bump":"b","bump_depth":.10*big}}}
WATER={"graph":{"coordinates":"object","nodes":{"at":{"type":"coordinates"},"m1":{"type":"mapping","vector":"at.world","scale":[.8,2.6,1]},"a":{"type":"noise","vector":"m1","scale":1.1,"detail":5,"roughness":.6},
      "m2":{"type":"mapping","vector":"at.world","scale":[.03,.11,1]},"b":{"type":"noise","vector":"m2","scale":1,"detail":3},"c":{"type":"color_ramp","fac":"b","stops":[[.35,"#0a4664"],[.65,"#0f5273"]]}},
      "output":{"base_color":"c","roughness":.12,"bump":"a","bump_depth":.34}}}
step=lambda tool,**a:{"tool":tool,"arguments":a}
def objects(foam,sea=5000):
    ob={"Sea":{"make":{"shape":"plane","size":sea},"material":WATER,"location":[0,sea/2-100,0]},"Camera":{"camera":{"lens":35},"location":[0,0,CAM_Z],"look_at":[0,100,CAM_Z+100*(HORIZON-540)/F]}}
    for n,p in PATCHES.items(): ob[n]={"material":land(p[3])}; ob[f"{n} foam"]={"material":{"image":foam(n),"image_mapping":"uv","alpha_mode":"blend","roughness":.8}}
    return ob
def light(image): return {"sky":"image","image":image,"sun_direction":[round(float(v),4) for v in SUN],"sun_color":"#ffcf98","sun_strength":11,"ambient":.85,"view_transform":"standard"}
def scene(w,h,samples,secs):
    st=[]
    for n in PATCHES: st+=[step("import_mesh",path=(DIR/f"{n}.ply").as_posix()),step("import_mesh",path=(DIR/f"{n} foam.ply").as_posix())]
    st+=[step("apply_scene",objects=objects(lambda n:(DIR/f"{n} foam.png").as_posix()),capture=False,environment=light((DIR/"sky.hdr").as_posix())),
        step("save_scene",path=(OUT/"seascape.shapeword").as_posix(),overwrite=True),step("render_image",camera="Camera",width=w,height=h,samples=samples,max_seconds=secs,**({"device":"gpu"} if GPU else {}),path="seascape.png",overwrite=True)]
    f=DIR/"steps.json"; f.write_text(json.dumps({"steps":st})); t=time.time(); p=subprocess.run([str(EXE),"--run",str(f),"--out",str(OUT)],capture_output=True,text=True,encoding="utf-8",errors="replace")
    print(p.returncode,round(time.time()-t),"s"); print("\n".join(l[:600] for l in (p.stdout+p.stderr).splitlines()))
def baked(name,every,mesh,color,bumps):
    """The finished terrain for the browser: every so many'th point, with the rest and the material of land() as pictures seen from above."""
    from PIL import Image
    (x0,x1),(y0,y1),cell,big,_=PATCHES[name]; b=(DIR/f"{name}.ply").read_bytes(); at=b.index(b"end_header\n")+11; n=int(b.split(b"element vertex ")[1].split(b"\n")[0]); p=np.frombuffer(b,"<f4",n*3,at).reshape(-1,3)
    W,H=len(np.arange(x0,x1,cell,dtype=np.float32)),len(np.arange(y0,y1,cell,dtype=np.float32)); i=np.rint((p[:,:2]-[x0,y0])/cell).astype(int); z=np.full((H,W),np.nan,np.float32); z[i[:,1],i[:,0]]=p[:,2]
    c=z[::every,::every]; k=np.where(np.isnan(c),-1,0); m=k==0; k[m]=np.arange(m.sum()); r,q=np.nonzero(m); pos=np.stack([x0+q*every*cell,y0+r*every*cell,c[m]],1); uv=np.stack([(q*every+.5)/W,(r*every+.5)/H],1)
    a,b,c,d=k[:-1,:-1],k[:-1,1:],k[1:,1:],k[1:,:-1]; q=(a>=0)&(b>=0)&(c>=0)&(d>=0); f=np.concatenate([np.stack([a[q],b[q],c[q]],1),np.stack([a[q],c[q],d[q]],1)]); ply(mesh,pos,f,uv)
    z=np.nan_to_num(z,nan=-.5); unit=lambda v:v/np.linalg.norm(v,axis=-1,keepdims=True)
    def normals(h): gy,gx=np.gradient(h,cell); return unit(np.stack([-gx,-gy,np.ones_like(h)],-1))
    X,Y=np.meshgrid(x0+np.arange(W,dtype=np.float32)*cell,y0+np.arange(H,dtype=np.float32)*cell); noise=lambda s,d,seed,gain=.5:.5+.5*fbm(X*s/big+z*.7*s/big,Y*s/big+z*.7*s/big,seed+300,d,gain)
    ramp=lambda t,stops:np.stack([np.interp(t,[v for v,_ in stops],[(lambda u:u/12.92 if u<=.04045 else ((u+.055)/1.055)**2.4)(int(h[1+2*j:3+2*j],16)/255) for _,h in stops]) for j in range(3)],-1); N=land(big)["graph"]["nodes"]
    wide,fine,grit,patch=noise(.22,4,1),noise(2.6,5,2,.65),noise(5,3,3,.7),noise(.8,6,4,.62); rock,moss=ramp(fine,N["rock"]["stops"]),ramp(patch,N["moss"]["stops"])*(.6+.8*grit)[...,None]
    fine_n=normals(z+.05*big*fine); up=normals(z)[...,2]; cover=sm(.92,1.22,up+.75*patch+.45*wide)*sm(1.9*big,3.6*big,z+3*big*wide); col=rock+(moss-rock)*cover[...,None]
    wet=(1-sm(.3*big,.75*big,z+.5*big*fine))[...,None]; col=col*(1-wet*.7); air=(np.clip((Y-100)/160,0,1)*.42)[...,None]; col=col*(1-air)+air*np.array([.21,.46,.60])
    Image.fromarray((np.clip(col,0,1)**(1/2.2)*255).astype(np.uint8)[::-1]).save(color,quality=86)
    e=every; g=np.nan_to_num(z[::e,::e]); rough=map_coordinates(g,[np.minimum(np.arange(H)/e,g.shape[0]-1)[:,None]*np.ones((1,W)),np.minimum(np.arange(W)/e,g.shape[1]-1)[None]*np.ones((H,1))],order=1); B=normals(gaussian_filter(rough,e/2))
    T=unit(np.array([1.,0,0])-B*B[...,:1]); t=np.stack([(fine_n*T).sum(-1),(fine_n*np.cross(B,T)).sum(-1),np.maximum((fine_n*B).sum(-1),.15)],-1); Image.fromarray(((unit(t)*.5+.5)*255+.5).astype(np.uint8)[::-1]).save(bumps,quality=88)
def ripples(path,n=512):
    """Small waves as a normal map that tiles, long from side to side."""
    from PIL import Image
    f=np.random.default_rng(3).normal(size=(n,n)); fy,fx=np.meshgrid(np.fft.fftfreq(n)*n,np.fft.fftfreq(n)*n,indexing="ij"); k=np.hypot(fx*2.6,fy); h=np.fft.ifft2(np.fft.fft2(f)*np.where((k>5)&(k<150),1/np.maximum(k,1)**1.9,0)).real
    d=np.stack([-(np.roll(h,-1,1)-np.roll(h,1,1)),np.roll(h,-1,0)-np.roll(h,1,0)],-1); d*=.16/d.std(); v=np.dstack([d,np.ones((n,n))]); Image.fromarray(((v/np.linalg.norm(v,axis=-1,keepdims=True)*.5+.5)*255+.5).astype(np.uint8)).save(path,quality=88)
def demo(folder):
    """The scene as build steps for the browser demo, with the files they read."""
    from PIL import Image
    files=[]; file=lambda n,e:files.append("seascape_"+n.lower().replace(" ","_")+e) or files[-1]
    ob=objects(lambda n:"seascape_"+n.lower().replace(" ","_")+"_foam.png",800); sky=file("sky",".jpg"); ripples(folder/file("ripples",".jpg")); ob["Sea"]["material"]={"color":"#0d4c6c","roughness":.12,"normal_map":files[-1],"image_mapping":"tile","image_scale":9}
    b=np.frombuffer((DIR/"sky.hdr").read_bytes()[-SKY_W*SKY_W//2*4:],np.uint8).reshape(SKY_W//2,SKY_W,4); im=np.concatenate([(lambda c:np.clip(c[...,:3]*np.exp2(c[...,3:].astype(np.float32)-136),0,1).reshape(len(c)//2,2,SKY_W//2,2,3).mean((1,3)))(b[r:r+256]) for r in range(0,len(b),256)])
    Image.fromarray((np.where(im<=.0031308,im*12.92,1.055*im**(1/2.4)-.055)*255+.5).astype(np.uint8)).save(folder/sky,quality=86)
    st=[step("apply_scene",objects={k:ob[k] for k in("Sea","Camera")},environment=light(sky),capture=False)]
    for n,every in(("Main islands",4),("Near shore",2),("Far islands",3)):
        f=file(n,".ply"); c,b=file(n,".jpg"),file(n+" bumps",".jpg"); baked(n,every,folder/f,folder/c,folder/b); ob[n]={"material":{"image":c,"normal_map":b,"image_mapping":"uv","roughness":.92}}; st+=[step("import_mesh",path=f),step("rename_object",name=f[:-4],new_name=n),step("apply_scene",objects={n:ob[n]},capture=False)]
        g=file(n+" foam",".ply"); (x0,x1),(y0,y1)=PATCHES[n][:2]; ply(folder/g,np.array([[x0,y0,.06],[x1,y0,.06],[x1,y1,.06],[x0,y1,.06]]),np.array([[0,1,2],[0,2,3]]),np.array([[0,0],[1,0],[1,1],[0,1]])); (folder/file(n+" foam",".png")).write_bytes((DIR/f"{n} foam.png").read_bytes())
        st+=[step("import_mesh",path=g),step("rename_object",name=g[:-4],new_name=n+" foam"),step("apply_scene",objects={n+" foam":ob[n+" foam"]},capture=False)]
    return {"steps":st,"files":files,"sky":sky}
if __name__=="__main__":
    a=sys.argv[1:]; size=[int(v) for v in a if v.isdigit()]; DIR.mkdir(parents=True,exist_ok=True)
    with Pool(8) as pool:
        lands=[n for n in PATCHES if "terrain" in a or not (DIR/f"{n} foam.ply").exists()]; jobs=pool.map_async(terrain,lands,1)
        if "sky" in a or not (DIR/"sky.hdr").exists(): print(sky(pool),flush=True)
        for r in jobs.get(): print(r,flush=True)
    if "only" not in a: scene(*(size or [960,540,32,40]))
