"""The tiled stove and the electric car, light enough for the browser demo; demo.py puts them there.  python own_demo.py  prints their sizes

Both go together in the order a workshop would build them. The stove's computed materials become small pictures. The car's
meshes get fewer faces and travel as one file for each step, with every part still under its own name."""
import json,struct,sys
import numpy as np
from PIL import Image
sys.argv=sys.argv[:1]
from kit import OUT
D=OUT/"own_demo"
step=lambda t,**k:{"tool":t,"arguments":k}
rgb=lambda h:[int(h[i:i+2],16) for i in(1,3,5)]
def order(o,groups):
    """The parts in groups, by how their names start; the first group that fits a part gets it, and the last one takes the rest."""
    G=[{} for _ in groups]
    for k,v in o.items(): G[next((i for i,g in enumerate(groups) if k.startswith(g)),len(groups)-1)][k]=v
    return G
def setting(o,more): return {k:v for k,v in o.items() if "light" in v or "camera" in v or k.startswith(more)}
# ---- the stove
def noise(seed,sx=1.,sy=1.,rough=1.6,n=256):
    """Noise from 0 to 1, evenly spread, that repeats without seams; sx and sy above 1 make it finer that way."""
    r=np.random.default_rng(seed); k=np.fft.fftfreq(n)*n; q=np.hypot(k[None]/sx,k[:,None]/sy); q[0,0]=1; f=np.minimum(q,3)/3/q**rough; f[0,0]=0
    a=np.fft.ifft2(np.fft.fft2(r.standard_normal((n,n)))*f).real; return np.argsort(np.argsort(a.ravel())).reshape(n,n)/n**2
def picture(name,a,stops): Image.fromarray(np.stack([np.interp(a,[p for p,_ in stops],[rgb(c)[i] for _,c in stops]) for i in range(3)],-1).astype("uint8")).save(D/name,quality=88); return name
def stove():
    import stove as S; from stove_views import dress
    dress(S.s,"room"); o=json.loads(json.dumps(S.s.o)); files=set()
    stone={"image":picture("stove_stone.jpg",noise(3,rough=1.3),[[.05,"#5d666a"],[.5,"#79837f"],[.95,"#a3aaa2"]]),"image_mapping":"tile","image_scale":.16,"roughness":.55}
    bark={"image":picture("stove_bark.jpg",noise(5,.7,5,1.5),[[.05,"#2a211b"],[.13,"#cfc6b6"],[.8,"#ebe6da"]]),"image_mapping":"tile","image_scale":.12,"roughness":.85}
    a=noise(8,rough=1.3); g=np.abs(noise(9,rough=1.2)-.5); picture("stove_glow.jpg",g,[[0,"#ff4a0c"],[.035,"#5a1002"],[.08,"#120200"],[.5,"#0a0100"]])
    char={"image":picture("stove_char.jpg",a,[[.2,"#0b0908"],[.7,"#2b2320"],[.95,"#6b625b"]]),"emission":"#ffffff","emission_map":"stove_glow.jpg","emission_strength":1.1,"image_mapping":"tile","image_scale":.09,"roughness":.95}
    n=0
    for k in list(o):
        v=o[k]; m=v.get("make",{}); t=v.get("material",{})
        if k.startswith("Ember"):
            n+=1
            if n%3: del o[k]; continue
        if "lathe" in m: m["segments"]=min(m["segments"],64)
        if "sides" in m: m["sides"]=min(m["sides"],10)
        if m.get("bevel") and "extrusion" in m: m["bevel_segments"]=1
        if "graph" in t: t.pop("graph"); t.update(char if k.startswith("Fire log") else bark if k.startswith("Store log") else stone)
        if t.get("transmission"): v["material"]={"color":"#dfe8e6","opacity":.1,"alpha_mode":"blend","roughness":.02}   # a preview does not draw flames behind real glass
        if k.startswith("Flames"): t["emission_strength"]=1.25   # the preview would bleach them
        for f in("image","emission_map"):
            if f in t and ":" in t[f]:
                q="stove_"+t[f].split("/")[-1]; im=Image.open(t[f]); im.resize((im.width//2,im.height//2),Image.LANCZOS).save(D/q,optimize=True); t[f]=q
            if f in t: files.add(t[f])
    first=setting(o,("Wall","Skirting","Floor board")); o["Camera"]["camera"]["lens"]*=.56
    G=order({k:v for k,v in o.items() if k not in first},[
        ("Hearth","Base","Foot ring","Wood store","Outdoor","Lower band"),("Air valve","Air box","Air lever","Air knob","Cast grate","Ash","Firebox floor","Firebox lower","Firebox sill"),
        ("Firebox","Second air","Air wash"),("Lining","Back lining","Baffle","Deflector"),("Core","Riser"),("Tile",),("Cap","Sweeping","Flue","Starting","Damper","Hot","Cornice"),("Fire log","Ember"),("Flames",),("Store log",),("Door","Glass","Hinge","Handle")])
    st=[step("apply_scene",objects=first,environment=S.s.env,capture=False)]+[step("apply_scene",objects=g,capture=False) for g in G if g]
    return {"steps":st,"files":sorted(files),"view":{"sun":{"direction":[-.55,-.65,.6],"color":"#fff1de","intensity":1.5},"lamps":[{"at":[0,-.05,.62],"color":"#ff8a3a","intensity":.16,"distance":1.1}],"sky":.45,"lowest":89,"together":[["Store log"],["Fire log","Ember","Flames"]]}},OUT.parent/"renders/stove.jpg"
# ---- the car
def glb(path,parts):
    """Named meshes (name, (points in mm, normals, triangles), material) as one binary glTF file, whose y points up."""
    B=[]; A=[]; V=[]; at=0; mats=[]; J=[]
    def put(a,kind,target,**k):
        nonlocal at
        b=a.tobytes(); b+=bytes(-len(b)%4); V.append({"buffer":0,"byteOffset":at,"byteLength":len(b),"target":target}); A.append({"bufferView":len(V)-1,"componentType":{"f":5126,"u":5123,"I":5125}[k.pop("t")],"count":a.size//(3 if kind=="VEC3" else 1),"type":kind,**k}); B.append(b); at+=len(b); return len(A)-1
    turn=lambda P:np.stack([P[:,0],P[:,2],-P[:,1]],1).astype("<f4"); lin=lambda c:round(c/12.92 if c<=.04045 else ((c+.055)/1.055)**2.4,5)
    for n,(P,N,T),m in parts:
        q={"pbrMetallicRoughness":{"baseColorFactor":[lin(c/255) for c in rgb(m["color"])]+[1],"metallicFactor":m.get("metallic",0),"roughnessFactor":m.get("roughness",.5)}}
        if q not in mats: mats.append(q)
        p=turn(np.asarray(P)/1000); small=len(p)<65536; i=np.asarray(T).ravel().astype("<u2" if small else "<u4")
        J.append((n,{"attributes":{"POSITION":put(p,"VEC3",34962,t="f",min=p.min(0).tolist(),max=p.max(0).tolist()),"NORMAL":put(turn(np.asarray(N)),"VEC3",34962,t="f")},"indices":put(i,"SCALAR",34963,t="u" if small else "I"),"material":mats.index(q)}))
    j=json.dumps({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":list(range(len(J)))}],"nodes":[{"name":n,"mesh":i} for i,(n,_) in enumerate(J)],"meshes":[{"name":n,"primitives":[p]} for n,p in J],"materials":mats,"accessors":A,"bufferViews":V,"buffers":[{"byteLength":at}]},separators=(",",":")).encode(); j+=b" "*(-len(j)%4); b=b"".join(B)
    path.write_bytes(struct.pack("<4sII",b"glTF",2,28+len(j)+len(b))+struct.pack("<I4s",len(j),b"JSON")+j+struct.pack("<I4s",len(b),b"BIN\0")+b)
def creased(M,angle):
    """A mesh shaded smooth except across edges sharper than an angle."""
    P,_,T=M; P=np.asarray(P,float); T=np.asarray(T); c=np.cross(P[T[:,1]]-P[T[:,0]],P[T[:,2]]-P[T[:,0]]); n=c/(np.linalg.norm(c,axis=1,keepdims=True)+1e-12); at=[[] for _ in P]
    for f,t in enumerate(T):
        for i in t: at[i].append(f)
    lim=np.cos(np.radians(angle)); N=np.array([[c[[g for g in at[i] if n[g]@n[f]>=lim]].sum(0) for i in t] for f,t in enumerate(T)]).reshape(-1,3); N/=np.linalg.norm(N,axis=1,keepdims=True)+1e-12
    Q=np.concatenate([P[T.ravel()],N],1).round(4); u,i=np.unique(Q,axis=0,return_inverse=True); return u[:,:3],u[:,3:],i.reshape(-1,3)
def blocks(L):
    """Many plain boxes (size, middle), both in mm, as one mesh."""
    P=[];N=[];T=[]
    for d,at in L:
        for ax in range(3):
            for s in(-1,1):
                a=np.zeros((4,3)); a[:,ax]=s; a[:,(ax+1)%3]=(-1,1,1,-1); a[:,(ax+2)%3]=(-1,-1,1,1); m=np.zeros(3); m[ax]=s; T+=[[4*len(P)+k for k in t] for t in(((0,1,2),(0,2,3)) if s>0 else ((0,2,1),(0,3,2)))]; P.append(a*np.array(d)/2+at); N.append(np.tile(m,(4,1)))
    return np.concatenate(P),np.concatenate(N),np.array(T)
def car():
    import car as C,car_inside as I
    M=[]; keep=(C.mesh,I.mesh,C.BLOB[:]); C.BLOB[:]=(20,40)
    C.mesh=I.mesh=lambda n,m,mat:(M.append((n,m,mat)),C.MESH.append((n.replace(" ","_"),mat)))   # keeps the mesh here, writes no file
    try: I.scene("whole")
    finally: C.mesh,I.mesh=keep[:2]; C.BLOB[:]=keep[2]
    left={n for n,_ in C.MESH}; M=[(n,creased(m,q["smooth_angle"]) if "smooth_angle" in q else m,q) for n,m,q in M if n.replace(" ","_") in left]; o=json.loads(json.dumps(C.O)); mm=lambda v:np.array(v)*1000
    for name,start,pick in(("Cells","Cell ",None),("Terminals plus","Terminal ",True),("Terminals minus","Terminal ",False),("Copper bars","Busbar ",None)):
        K=[k for k in o if k.startswith(start) and pick in(None,o[k]["material"]==I.COPPER)]; mat=o[K[0]]["material"]; M.append((name,blocks([(mm(o[k]["make"]["dimensions"]),mm(o[k]["location"])) for k in K]),mat)); C.O; [o.pop(k) for k in K]
    for k,v in o.items():
        m=v.get("make",{})
        if "lathe" in m: m["segments"]=min(m["segments"],72 if k.startswith(("Tire","Rim")) else 32)
        if "tube" in m:
            m["sides"]=8; p=m["tube"]
            if len(p)>60: m["tube"]=p[:-1:2]+[p[-1]]
        if m.get("shape")=="uv_sphere": m["segments"]=16; m["rings"]=8
    first=setting(o,("Backdrop",)); o["Camera"]["camera"]["lens"]*=.82; parts={**{k:v for k,v in o.items() if k not in first},**{n:(m,q) for n,m,q in M}}
    G=order(parts,[("Battery tray","Cooling plate","Battery side","Battery end","Battery cross"),("Cell","Terminals","Copper bars"),("Battery lid",),("Tire","Rim","Spokes","Hub","Wheel nut"),
        ("Windscreen","Roof","Centre pillar","Rear pillar","Front hinge","Upper rail","Curtain","Boot floor"),
        ("Seat","Cushion","Back s","Belt","Dashboard airbag","Dash","Screen","Driver","Steering wheel","Wheel spoke","Passenger","Console","Centre console","Headrest","Floor panel","Cabin"),
        ("Sill","Front rail","Rear rail","Crash","Front bumper","Rear bumper","Rear crash","Front seat beam","Rear seat beam","Bulkhead","Strut tower","Front subframe","Rear subframe"),
        ("Motor","Winding","Rotor","Stator","Gear","Drive","Inverter","Shaft","Joint","Diff","Output"),
        ("Front","Rear","Steering","Brake","Caliper","Power pedal"),("",)])
    G=[G[i] for i in(0,1,2,6,7,8,9,3,5,4)]; st=[step("apply_scene",objects=first,environment={"sky":"studio","ambient":.5,"background":"#cfcbc3","show_sky":False,"sun_strength":0},capture=False)]; files=[]
    for i,g in enumerate(G,1):
        a=[(n,*v) for n,v in g.items() if isinstance(v,tuple)]; b={n:v for n,v in g.items() if isinstance(v,dict)}
        if a: files.append(f"car_{i}.glb"); glb(D/files[-1],a); st.append(step("import_gltf",path=files[-1]))
        if b: st.append(step("apply_scene",objects=b,capture=False))
    return {"steps":st,"files":files,"view":{"sun":{"direction":[-.5,-.6,.75],"color":"#fffaf2","intensity":2.4},"sky":.75,"lowest":89}},OUT/"car_in_whole.png"   # python car_inside.py whole 1920 1400 first
def demo(n,folder=None):
    """A model as build steps, and its picture; the files the steps read go into folder."""
    D.mkdir(parents=True,exist_ok=True); d,picture=globals()[n]()
    for f in d["files"] if folder else (): (folder/f).write_bytes((D/f).read_bytes())
    return d,picture
if __name__=="__main__":
    for n in("stove","car"):
        d,_=demo(n); print(n,len(d["steps"]),"steps",sum(len(s["arguments"].get("objects",())) for s in d["steps"]),"objects",len(json.dumps(d))//1000,"kB and files",{f:(D/f).stat().st_size//1000 for f in d["files"]}); print([(s["arguments"].get("path") or list(s["arguments"]["objects"])[:60]) for s in d["steps"]])
