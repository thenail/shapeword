"""The robot monk, light enough for the browser demo. python monk_demo.py [sky cloth]   (run monk.py first; demo.py puts it in the demo)

Trees, stupas and hills become a blurred panorama; bricks keep their shapes with few faces and a painted sheet of
brick textures; the cloth keeps a twentieth of its faces; the metal is two small pictures. Writes its files to out/monk/demo."""
import json,math,subprocess,sys
from pathlib import Path
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter,map_coordinates
ARGS=sys.argv[1:]; sys.argv=sys.argv[:1]
from kit import EXE,OUT,r5
import monk,monk_robe as robe,monk_ruin as ruin,monk_trees as wood
from monk_robe import DIR,EDGE,ply
D=DIR/"demo"; EYE=np.array(monk.VIEWS[""][0]); step=lambda t,**k:{"tool":t,"arguments":k}
FAR=("Stupa","Hill","Meadow","Tree"); far=lambda k:k.startswith(FAR)
def shapeword(steps,name):
    f=D/f"{name}.json"; f.write_text(json.dumps({"steps":steps})); p=subprocess.run([str(EXE),"--run",str(f),"--out",str(D)],capture_output=True,text=True,encoding="utf-8",errors="replace"); bad=[l[:300] for l in (p.stdout+p.stderr).splitlines() if "FAILED" in l or "error" in l]; print(name,p.returncode,*bad,flush=True)
# ---- what is far away, as a panorama seen from the camera
FACES={"xp":(1,0,0),"xm":(-1,0,0),"yp":(0,1,0),"ym":(0,-1,0),"zp":(0,0,1),"zm":(0,0,-1)}
def sky(size=1024,samples=48,seconds=26,faces=FACES):
    wood.trees(); forest,first=monk.forest(); o=json.loads(json.dumps({k:v for k,v in monk.s.o.items() if far(k)})); o["Meadow"]["make"]["dimensions"]=[1800,1800,.1];   # all around, as the panorama looks back too
    st=[step("apply_scene",objects=o,environment=monk.s.env,mode="replace",capture=False)]
    for f,n in first.items(): st+=[step("import_mesh",path=(DIR/f"{f}.ply").as_posix()),step("rename_object",name=f,new_name=n)]
    st+=[step("apply_scene",objects={n:e for n,e in forest.items() if "make" not in e},capture=False)]+[step("duplicate_object",name=e["make"]["copy"],new_name=n,**{k:e[k] for k in("location","rotation","scale")}) for n,e in forest.items() if "make" in e]
    for f,d in faces.items():
        flat=abs(d[2])<.5; rot=[90,0,math.degrees(math.atan2(-d[0],d[1]))] if flat else ([180,0,0] if d[2]>0 else [0,0,0])
        st+=[step("apply_scene",objects={"Camera":{"camera":{"lens":18},"location":EYE.tolist(),"rotation":rot}},capture=False),step("render_image",camera="Camera",width=size if flat else size//2,height=size if flat else size//2,samples=samples,max_seconds=seconds if flat else seconds//3,device="gpu",path=f"sky_{f}.png",overwrite=True)]
    shapeword(st,"sky")
def panorama(W=3072):
    H=W//2; az=(.5-(np.arange(W)+.5)/W)*2*np.pi; el=(.5-(np.arange(H)+.5)/H)*np.pi; A,E=np.meshgrid(az,el); d=np.stack([np.cos(E)*np.cos(A),np.cos(E)*np.sin(A),np.sin(E)],-1); out=np.zeros((H,W,3)); k=np.abs(d).argmax(-1)
    for f,n in FACES.items():
        im=np.asarray(Image.open(D/f"sky_{f}.png").convert("RGB")).astype(float); s=len(im); ax=int(np.argmax(np.abs(n))); m=(k==ax)&(d[...,ax]*n[ax]>0); q=d[m]/np.abs(d[m][:,ax:ax+1])
        if ax<2: right=np.cross(n,(0,0,1)); up=np.array((0,0,1))
        else: right=np.array((1,0,0)); up=np.array((0,1,0))*(-1 if n[2]>0 else 1)
        x=(q@right+1)/2*s-.5; y=(1-q@up)/2*s-.5; out[m]=np.stack([map_coordinates(im[...,c],[y,x],order=1,mode="nearest") for c in range(3)],-1)
    b=W/360*.24; out=np.stack([gaussian_filter(out[...,c],b,mode=("nearest","wrap")) for c in range(3)],-1); return Image.fromarray(np.clip(out,0,255).astype(np.uint8))
# ---- pictures: noise that tiles, bronze, bricks, ground
def tiled(n,rough,seed,low=2):
    f=np.random.default_rng(seed).normal(size=(n,n)); k=np.hypot(*np.meshgrid(np.fft.fftfreq(n)*n,np.fft.fftfreq(n)*n)); h=np.fft.ifft2(np.fft.fft2(f)*np.where(k>=low,1/np.maximum(k,1)**rough,0)).real; return np.argsort(np.argsort(h.ravel())).reshape(n,n)/n/n
rgb=lambda h:np.array([int(h[i:i+2],16) for i in(1,3,5)],float); sm=lambda a,b,x:(lambda t:t*t*(3-2*t))(np.clip((x-a)/(b-a),0,1))
ramp=lambda t,stops:np.stack([np.interp(t,[a for a,_ in stops],[rgb(c)[j] for _,c in stops]) for j in range(3)],-1)
save=lambda a,f,q=84:Image.fromarray(np.clip(a,0,255).astype(np.uint8)).save(D/f,quality=q)
def normal(h,depth):
    gx,gy=np.roll(h,-1,1)-np.roll(h,1,1),np.roll(h,-1,0)-np.roll(h,1,0); v=np.dstack([-gx*depth,gy*depth,np.ones_like(h)]); return (v/np.linalg.norm(v,axis=-1,keepdims=True)*.5+.5)*255
def bronze(n=512):
    a,f,p=tiled(n,1.5,1),tiled(n,.9,2),tiled(n,1.45,3,3)
    for name,cover,dark,mid,light,g0,g1 in(("bronze",.88,"#6b4630","#a5744a","#cf9a64","#4d8274","#8fbfae"),("bell",.84,"#5d3f2c","#96684a","#c48f5e","#4a7f73","#9ac8b6")):
        m=sm(cover,cover+.05,.75*p+.25*f); save(ramp(.25+.5*(a*.6+f*.4),[[.2,dark],[.5,mid],[.85,light]])*(1-m[...,None])+ramp(f,[[.2,g0],[.8,g1]])*m[...,None],f"monk_{name}.jpg"); save((1-.9*m)*255,f"monk_{name}_metal.jpg",75); save(((.27+.3*f)*(1-m)+.85*m)*255,f"monk_{name}_rough.jpg",75)
N=8                                                       # the brick sheet: N x N bricks of 24 cm
def sheet(n=1024):
    a,f,l=tiled(n,1.3,4,12),tiled(n,.8,5,20),tiled(n,1.6,6,5); r=np.random.default_rng(7); tone=ramp(r.random((N,N)),[[0,"#6a3828"],[.25,"#96503a"],[.5,"#ad6244"],[.75,"#874534"],[1,"#bd7854"]]); c=np.kron(tone.transpose(2,0,1),np.ones((n//N,n//N))).transpose(1,2,0)*(.74+.52*(.45*a+.55*f))[...,None]
    m=sm(.80,1.,l*.8+a*.2)[...,None]*.6; c=c*(1-m)+rgb("#332d28")*m; w=(sm(.86,.97,1-l*.6-a*.4))[...,None]*.6; c=c*(1-w)+rgb("#9a9281")*w; c[:n//N,:n//N]=rgb("#6b6052")*(.7+.6*f[:n//N,:n//N,None]); c=c[::-1]; a,f=a[::-1],f[::-1]; save(c,"monk_bricks.jpg",80);   # the first place holds mortar; v counts from below
    b=normal(.6*a+.4*f,3.); Image.fromarray(b.astype(np.uint8)).resize((640,640),Image.LANCZOS).save(D/"monk_bricks_bumps.jpg",quality=72)
def ground(n=768):
    a,f=tiled(n,1.6,8),tiled(n,1.,9); y,x=np.mgrid[-1:1:n*1j,-1:1:n*1j]; r=np.hypot(x,y); far_=np.asarray(Image.open(D/"monk_sky.jpg")).astype(float); H=len(far_); tone=far_[int(H*.62):int(H*.8)].mean((0,1)); c=tone*(.72+.56*(.5*a+.5*f))[...,None]; al=(1-sm(.45,.98,r))*255; Image.fromarray(np.dstack([np.clip(c,0,255),al]).astype(np.uint8)).quantize(128,method=Image.Quantize.FASTOCTREE).save(D/"monk_ground.png",optimize=True)
# ---- meshes
def light_bricks(boxes,name,seed,n=4,hide=None,mortar=()):
    """Few faces, each with its own place on the brick sheet; faces that can never be seen are left out."""
    t=np.linspace(-1,1,n+1); t=np.sign(t)*(1-(1-np.abs(t))**1.9); a,b=[q.ravel() for q in np.meshgrid(t,t,indexing="ij")]; i,j=np.meshgrid(np.arange(n),np.arange(n),indexing="ij"); q=(i*(n+1)+j).ravel(); T=np.concatenate([np.stack([q,q+n+1,q+n+2],1),np.stack([q,q+n+2,q+1],1)]); r=np.random.default_rng(seed); V=[];F=[];U=[];o=0
    for c,h,turn in boxes:
        c=np.array(c); h=np.array(h)*r.uniform(.965,1.,3); cell=np.array(divmod(int(r.integers(1,N*N)),N)); ofs=r.uniform(0,9,3); w=np.radians(turn+r.normal(0,.7)); R=np.array([[np.cos(w),-np.sin(w),0],[np.sin(w),np.cos(w),0],[0,0,1]])
        for ax in range(3):
            for s in(-1,1):
                if hide and hide(c,ax,s): continue
                Q=np.empty((len(a),3)); Q[:,ax]=s; Q[:,(ax+1)%3]=a; Q[:,(ax+2)%3]=b; p=Q*h; rad=.007; inner=np.clip(p,-(h-rad),h-rad); d=p-inner; d/=np.linalg.norm(d,axis=1,keepdims=True)+1e-9; p=inner+d*rad; w3=p+c*9.7+ofs; e=np.clip((np.sort(np.abs(p)/h,axis=1)[:,1]-.72)/.28,0,1)
                p=p-d*(np.maximum(ruin.noise(w3,16)*.0032,-.002)+np.clip(ruin.noise(w3,22,5)-.35,0,1)*.022*e+.002)[:,None]; long=0 if h[0]>h[1] else 1; u=Q[:,long] if ax!=long else Q[:,1-long]; v=Q[:,2] if ax!=2 else Q[:,1-long]; hu=h[long] if ax!=long else h[1-long]; hv=h[2] if ax!=2 else h[1-long]
                uv=np.stack([.5+u*hu/.26,.5+v*hv/.26+(.0 if ax==2 else .2*s)*0],1)*.96+.02; V.append(p@R.T+c); U.append((uv+cell)/N); F.append((T if s>0 else T[:,::-1])+o); o+=len(p)
    for c,h,_ in mortar:
        for ax in range(3):
            for s in(-1,1): q=np.array([[-1,-1],[1,-1],[1,1],[-1,1]]); Q=np.empty((4,3)); Q[:,ax]=s; Q[:,(ax+1)%3]=q[:,0]; Q[:,(ax+2)%3]=q[:,1]; V.append(Q*np.array(h)+np.array(c)); U.append((q*.3+.5)/N); F.append(np.array([[0,1,2],[0,2,3]] if s>0 else [[0,2,1],[0,3,2]])+o); o+=4
    ply(D/f"monk_{name}.ply",np.concatenate(V),np.concatenate(F),np.concatenate(U)); print(name,len(boxes),"bricks",sum(map(len,F)),"faces")
def joints(B,M):
    """Only the mortar that has a brick on its far side; each brick brings a joint below, one beside and one behind it."""
    C=np.array([c for c,_,_ in B]); H=np.array([ruin.L/2,ruin.W/2,ruin.T/2]); on=lambda p:(np.abs(C-p)<H).all(1).any(); return [m for i,m in enumerate(M) if i%3==0 or on(np.array(m[0])+((.03,0,0) if i%3==1 else (0,.03,0)))]
def walls():
    keep=ruin.bricks; got={}; ruin.bricks=lambda B,name,*a,**k:got.__setitem__(name,B); ruin.ledge(); ruin.stump("pillar",1.55,.35,3,4,9,4); ruin.stump("wall",-1.95,.62,6,2,7,9); ruin.bricks=keep; L=got["ledge"]; B,H,T=ruin.L/2,ruin.W/2,ruin.T/2; back=max(c[1]+h[1] for c,h,_ in L); ends=(min(c[0]-h[0] for c,h,_ in L)+.10,max(c[0]+h[0] for c,h,_ in L)-.10); rest=[]
    for k in range(6):      # the picture never shows the back and the ends; here the view can turn
        z=-(ruin.T+ruin.G)*(k+1)-T
        rest+=[((x+(k%2)*B,back-H-.012,z),(B,H,T),0) for x in np.arange(ends[0]+.1,ends[1]-.1,ruin.L+ruin.G)]+[((x,y+(k%2)*B,z),(H,B,T),0) for x in ends for y in np.arange(EDGE+.25,back-.2,ruin.L+ruin.G)]
    L=L+rest; edge=lambda c:c[1]>back-.1
    light_bricks(L,"ledge",2,4,lambda c,ax,s:(ax==2 and (s<0 or c[2]<-.05)) or (ax==1 and not(s<0 and c[1]<EDGE+.2 or s>0 and edge(c))) or (ax==0 and not(c[1]<EDGE+.2 or s<0 and c[0]<ends[0]+.12 or s>0 and c[0]>ends[1]-.12))); light_bricks(got["pillar"]+got["wall"],"walls",4,4,lambda c,ax,s:ax==2 and s<0 and c[2]<.05,joints(got["pillar"],got["pillar_mortar"])+joints(got["wall"],got["wall_mortar"]))
def cloth(share=.05):
    st=[step("clear_scene")]; X=robe.robe()
    for n,x in X.items(): robe.ply(D/f"{n}_all.ply",*robe.shell(robe.fine(x,n!="shawl"),n!="shawl")); st+=[step("import_mesh",path=(D/f"{n}_all.ply").as_posix()),step("add_modifier",name=f"{n}_all",type="decimate",ratio=share*(.8 if n=="wrap" else 1)),step("export_mesh",names=[f"{n}_all"],path=f"{n}.obj",units="m",overwrite=True)]
    shapeword(st,"cloth")
def obj(n):
    """Points and faces of an OBJ file, each point once."""
    v=[];f=[]
    for l in (D/f"{n}.obj").read_text().splitlines():
        if l.startswith("v "): x,y,z=map(float,l.split()[1:4]); v.append((x,-z,y))
        elif l.startswith("f "): q=[int(t.split("/")[0])-1 for t in l.split()[1:]]; f+=[(q[0],a,b) for a,b in zip(q[1:],q[2:])]
    v,f=np.array(v),np.array(f); _,i,k=np.unique(v.round(5),axis=0,return_index=True,return_inverse=True); f=k.ravel()[f]; return v[i],f[(f[:,0]!=f[:,1])&(f[:,1]!=f[:,2])&(f[:,0]!=f[:,2])]
def bare(path,v,f):
    """A PLY file with nothing but points and faces."""
    q=np.empty(len(f),[("n","u1"),("i","<i4",(3,))]); q["n"]=3; q["i"]=f; path.write_bytes(("ply\nformat binary_little_endian 1.0\nelement vertex %d\nproperty float x\nproperty float y\nproperty float z\nelement face %d\nproperty list uchar int vertex_indices\nend_header\n"%(len(v),len(f))).encode()+v.astype("<f4").tobytes()+q.tobytes())
def points(f): b=(DIR/f"{f}.ply").read_bytes(); e=b.index(b"end_header\n")+11; n=int(b[:e].split(b"element vertex ")[1].split()[0]); return np.frombuffer(b[e:e+n*20],"<f4").reshape(-1,5)[:,:3]
def meshes():
    for n in("skirt","wrap","shawl"): v,f=obj(n); print(n,len(f),"faces",v.min(0).round(2),v.max(0).round(2)); bare(D/f"monk_{n}.ply",v,f)
    v=points("Sash").reshape(2,56,360,3)[0,::3,::3]; bare(D/"monk_sash.ply",*robe.shell(v,True,.003)[:2])
    v=points("Face").reshape(2,33,33,3)[0,::2,::2]; bare(D/"monk_face.ply",*robe.shell(v,False,.004)[:2])
    P=[];F=[];o=0
    for v in points("leaves").reshape(-1,2,15,9,3)[:,0,::2,::2]: a,f,_=robe.shell(v,False,.0008); P.append(a); F.append(f+o); o+=len(a)
    bare(D/"monk_leaves.ply",np.concatenate(P),np.concatenate(F))
# ---- the scene
pic=lambda n,scale:{"image":f"monk_{n}.jpg","metallic_map":f"monk_{n}_metal.jpg","roughness_map":f"monk_{n}_rough.jpg","image_mapping":"tile","image_scale":scale}
PLAIN=((monk.BRONZE,pic("bronze",.3)),(monk.BELL,pic("bell",.34)),(monk.BRASS,{"color":"#d2a050","metallic":1,"roughness":.3}),(monk.IRON,{"color":"#45403c","metallic":1,"roughness":.45}),(monk.CLAY,{"color":"#8a432a","roughness":.6}),(monk.MORTAR,{"color":"#6b6052","roughness":.97}))
def scene():
    o=json.loads(json.dumps({k:v for k,v in monk.s.o.items() if not far(k)}))
    del o["Flame light 6"]   # the lamp behind the wall; eight lights are the most a preview shows
    for k,v in o.items():
        m=v.get("material"); mk=v.get("make",{})
        if m:
            new=next((q for p,q in PLAIN if all(m.get(a)==b for a,b in p.items())),None)
            if new: v["material"]={**{a:b for a,b in m.items() if a!="graph"},**new}
            elif k.startswith("Flame"): v["material"]={"color":"#000000","emission":"#ffb45a","emission_strength":3}
            assert "graph" not in v["material"],k
        small=k.startswith(("Bowl","Flame","Wax")) and v["location"][1]>-.28 or k.split(" ")[0] in("Bowl","Flame","Wax") and abs(v["location"][0])>.3
        for a,lo in(("segments",10),("sides",6)):
            if a in mk: mk[a]=max(lo,int(mk[a]*(.4 if small else .55)//2*2))
        if "rings" in mk: mk["rings"]=max(6,int(mk["rings"]*.55))
    o["Mortar"]["location"][2]-=.006; tex=lambda n,**k:{"material":{"image":f"monk_{n}.jpg","normal_map":f"monk_{n}_bumps.jpg","image_mapping":"uv","roughness":.93,**k}}
    kind=lambda *w:[k for k in o if k.startswith(w)]; lamps=[k for k in kind("Bowl","Wax","Wick","Flame")]; hands=kind("Palm","Finger","Knuckle","Thumb","Wrist","Hand"); head=kind("Bell","Crown","Neck","Ear","Forehead","Closed","Voice","Face rim"); light=[k for k in o if "light" in o[k]]; first=light+["Mortar"]
    used={*lamps,*hands,*head,*first}; rest=[k for k in o if k not in used]; body=[k for k in rest if k.startswith(("Chest","Collar"))]; arms=[k for k in rest if k not in body]; pick=lambda k:{x:o[x] for x in k}; do=lambda ob:step("apply_scene",objects=ob,capture=False)
    def mesh(n,name,mat): return [step("import_mesh",path=f"monk_{n}.ply"),step("rename_object",name=f"monk_{n}",new_name=name),do({name:mat})]
    at,look,lens,_=monk.VIEWS[""]; env={"sky":"image","image":"monk_sky.jpg","sun_direction":[.80,.60,.225],"sun_color":"#ffa860","sun_strength":5,"ambient":.9,"show_sky":True,"view_transform":"standard","exposure":0}
    cam={"Camera":{"camera":{"lens":lens*.9},"location":list(at),"look_at":list(look)}}; field={"Ground":{"make":{"shape":"plane","size":9},"material":{"image":"monk_ground.png","image_mapping":"fit","alpha_mode":"blend","roughness":1},"location":[.6,-.6,-.6]}}
    orange=lambda c:{"material":{"color":c,"roughness":.9,"smooth_angle":180}}
    st=[step("apply_scene",objects={**pick(first),**field,**cam},environment=env,capture=False)]+mesh("ledge","Brick ledge",tex("bricks"))+mesh("walls","Broken walls",tex("bricks"))+[do(pick(body))]+[do(pick(arms))]+mesh("face","Face",{"material":{**monk.VISOR,"smooth_angle":50}})+[do(pick(head))]
    st+=mesh("skirt","Robe skirt",orange("#c9741c"))+mesh("wrap","Robe wrap",orange("#c9741c"))+mesh("sash","Sash",orange("#9a3e18"))+mesh("shawl","Shawl",orange("#a5451c"))+[do(pick([k for k in hands]+[k for k in lamps if "light" not in o[k]]))]+mesh("leaves","Bodhi leaves",{"material":{"color":"#946726","roughness":.7,"smooth_angle":80}})
    files=sorted(f.name for f in D.glob("monk_*") if f.suffix in(".jpg",".png",".ply")); flames=[o[k]["location"] for k in light if k.startswith("Flame")]
    look_={"sun":{"direction":[.80,.60,.32],"color":"#ffb070","intensity":4.2},"lamps":[{"at":p,"color":"#ffb066","intensity":.2 if i==0 else .05,"distance":1.6 if i==0 else .7} for i,p in enumerate(flames)],"sky":1.7,"lowest":94}
    d={"steps":st,"files":files,"sky":"monk_sky.jpg","view":look_}; total=sum((D/f).stat().st_size for f in files); print(len(st),"steps",len(o),"objects",round(total/1e6,2),"MB"); return d
def make():
    D.mkdir(parents=True,exist_ok=True)
    if "back" in ARGS: sky(faces={k:FACES[k] for k in("xp","xm","ym")})   # only what looks sideways and back
    elif "sky" in ARGS or not (D/"sky_zm.png").exists(): sky()
    if "cloth" in ARGS or not (D/"shawl.obj").exists(): cloth()
    panorama().save(D/"monk_sky.jpg",quality=86); bronze(); sheet(); ground(); walls(); meshes(); return scene()
def demo(folder):
    """The scene as build steps for the browser demo, with the files they read."""
    d=make()
    for f in d["files"]: (folder/f).write_bytes((D/f).read_bytes())
    return d
if __name__=="__main__": make()
