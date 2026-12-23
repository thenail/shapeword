"""Small helpers to write Shapeword scene documents. Units here are 10 cm; everything is scaled to meters by S."""
import json,math,os,subprocess,time
from pathlib import Path
HERE=Path(__file__).parent.resolve(); OUT=HERE/"out"; S=0.1
EXE=Path(os.environ.get("SHAPEWORD",HERE.parent/"build/release/app"/("shapeword.exe" if os.name=="nt" else "shapeword")))
def r5(v): return round(v,5)
def rounded(p,r=0.02,n=2):
    """Rounds the corners of a [radius,z] profile, so edges catch the light."""
    out=[p[0]]
    for a,b,c in zip(p,p[1:],p[2:]):
        la,lc=math.dist(a,b),math.dist(b,c)
        if min(la,lc)<1e-6: out.append(b); continue
        ang=abs(math.atan2((b[0]-a[0])*(c[1]-b[1])-(b[1]-a[1])*(c[0]-b[0]),(b[0]-a[0])*(c[0]-b[0])+(b[1]-a[1])*(c[1]-b[1])))
        if ang<0.15: out.append(b); continue
        d=min(r,la*.45,lc*.45); s=[b[i]+(a[i]-b[i])*d/la for i in(0,1)]; e=[b[i]+(c[i]-b[i])*d/lc for i in(0,1)]
        for k in range(n+1):
            t=k/n; out.append([(1-t)**2*s[i]+2*t*(1-t)*b[i]+t*t*e[i] for i in(0,1)])
    return out+[p[-1]]
def euler(X,Y,Z):
    """XYZ Euler degrees of the frame with these axes."""
    b=math.asin(max(-1,min(1,-X[2])))
    return [r5(math.degrees(v)) for v in (math.atan2(Y[2],Z[2]),b,math.atan2(X[1],X[0]))]
def norm(v): l=math.sqrt(sum(x*x for x in v)); return [x/l for x in v]
def cross(a,b): return [a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]]
def frame(z,x=(0,0,1)):
    """Euler for local Z along z, with local X as near x as it can be."""
    z=norm(z); d=sum(a*b for a,b in zip(x,z)); x=[a-d*b for a,b in zip(x,z)]
    if sum(a*a for a in x)<1e-6: x=cross((0,1,0),z)
    x=norm(x); return euler(x,cross(z,x),z)
class Scene:
    def __init__(s,yaw=0): s.o={}; s.env={}; s.yaw=math.radians(yaw); s.n={}
    def name(s,n):
        k=s.n[n]=s.n.get(n,0)+1; return n if k==1 else f"{n} {k}"
    def turn(s,v): c,q=math.cos(s.yaw),math.sin(s.yaw); return [v[0]*c-v[1]*q,v[0]*q+v[1]*c,v[2]]
    def add(s,n,make,mat,at=(0,0,0),rot=(0,0,0),world=False,**k):
        if not world: at=s.turn(at); rot=[rot[0],rot[1],rot[2]+math.degrees(s.yaw)]
        n=s.name(n); s.o[n]={"make":make,"material":mat,"location":[r5(v*S) for v in at],"rotation":[r5(v) for v in rot],**k}; return n
    def lathe(s,n,p,mat,at=(0,0,0),rot=(0,0,0),r=0.02,seg=64,**k):
        p=rounded(p,r) if r else p
        return s.add(n,{"lathe":[[r5(max(0,a)*S),r5(b*S)] for a,b in p],"segments":seg},{"smooth_angle":40,**mat},at,rot,**k)
    def along(s,n,p,mat,at,d,**k):
        """A turned part along direction d. Level directions get a level X: an upright one would lock the Euler angles."""
        d=norm(d); return s.lathe(n,p,mat,at,frame(d,cross((0,0,1),d) if abs(d[2])<.05 else (0,0,1)),**k)
    def ext(s,n,p,h,mat,at=(0,0,0),rot=(0,0,0),bevel=0.02,holes=None,**k):
        m={"extrusion":[[r5(a*S),r5(b*S)] for a,b in p],"height":r5(h*S),"bevel":r5(bevel*S),"bevel_segments":3}
        a,b,_=(math.radians(v) for v in rot); g=math.radians(rot[2])   # extrusions are centered on their height: start them at the given place instead
        z=[math.cos(a)*math.sin(b)*math.cos(g)+math.sin(a)*math.sin(g),math.cos(a)*math.sin(b)*math.sin(g)-math.sin(a)*math.cos(g),math.cos(a)*math.cos(b)]
        at=[p+h/2*q for p,q in zip(at,z)]
        if holes: m["holes"]=[[[r5(a*S),r5(b*S)] for a,b in q] for q in holes]
        return s.add(n,m,{"smooth_angle":40,**mat},at,rot,**k)
    def tube(s,n,pts,rad,mat,at=(0,0,0),rot=(0,0,0),sides=12,smooth=True,closed=False,**k):
        return s.add(n,{"tube":[[r5(v*S) for v in p] for p in pts],"radius":r5(rad*S),"sides":sides,"smooth":smooth,"closed":closed},mat,at,rot,**k)
    def box(s,n,d,mat,at=(0,0,0),rot=(0,0,0),bevel=0.03,**k):
        return s.add(n,{"shape":"box","dimensions":[r5(v*S) for v in d],"bevel":r5(bevel*S)},mat,at,rot,**k)
    def ball(s,n,rad,mat,at=(0,0,0),rot=(0,0,0),seg=32,scale=(1,1,1),**k):
        return s.add(n,{"shape":"uv_sphere","radius":r5(rad*S),"segments":seg,"rings":seg//2},mat,at,rot,scale=list(scale),**k)
    def light(s,n,at,look,power,size,size_y=None,color="#ffffff",kind="area"):
        l={"type":kind,"power":power,"color":color}
        if kind=="area": l.update(size=r5(size*S),size_y=r5((size_y or size)*S))
        s.o[n]={"light":l,"location":[r5(v*S) for v in at],"look_at":[r5(v*S) for v in look]}
    def camera(s,at,look,lens): s.o["Camera"]={"camera":{"lens":lens},"location":[r5(v*S) for v in at],"look_at":[r5(v*S) for v in look]}
    def run(s,out,w=0,h=0,samples=48,secs=90,quick=True,device=None):
        doc={"objects":s.o,"environment":s.env,"mode":"replace","capture":False}
        st=[{"tool":"apply_scene","arguments":doc},{"tool":"save_scene","arguments":{"path":(OUT/f"{out}.shapeword").as_posix(),"overwrite":True}}]
        if quick: st.append({"tool":"capture_view","arguments":{"view":"camera","width":1200,"height":896},"save_image":f"{out}_quick.png"})
        if w: st.append({"tool":"render_image","arguments":{"camera":"Camera","width":w,"height":h,"samples":samples,"max_seconds":secs,"path":f"{out}.png","overwrite":True,**({"device":device} if device else {})}})
        OUT.mkdir(exist_ok=True); f=OUT/f"{out}.json"; f.write_text(json.dumps({"steps":st})); t=time.time()
        p=subprocess.run([str(EXE),"--run",str(f),"--out",str(OUT)],capture_output=True,text=True,encoding="utf-8",errors="replace")
        print(p.returncode,len(s.o),"objects",round(time.time()-t),"s"); print("\n".join(l[:700] for l in (p.stdout+p.stderr).splitlines()))
def ring(r,teeth,depth):
    """The outline of a toothed disc."""
    pts=[]
    for i in range(teeth):
        for f,q in((-.32,r-depth),(-.17,r),(.17,r),(.32,r-depth)): a=2*math.pi*(i+f)/teeth; pts.append([q*math.cos(a),q*math.sin(a)])
    return pts
def disc(r,z0,z1): return [[0,z0],[r,z0],[r,z1],[0,z1]]
class Cam:
    """The camera of a reference picture: turns a pixel of the 1200x896 picture into a place at a given height, and lengths with it."""
    def __init__(c,elev,D,target,px=100,yaw=0):
        e=math.radians(elev); y=math.radians(yaw); c.D=D; c.px=px; c.t=target
        c.back=(math.sin(y)*math.cos(e),-math.cos(y)*math.cos(e),math.sin(e)); c.pos=[t+D*b for t,b in zip(target,c.back)]
        c.right=(math.cos(y),math.sin(y),0); c.up=cross(c.back,c.right); c.lens=36*D/(1200/px)
    def ray(c,x,y):
        a,b=(x-600)/c.px/c.D,(448-y)/c.px/c.D; return [-k+a*r+b*u for k,r,u in zip(c.back,c.right,c.up)]
    def at(c,x,y,z,axis=2):
        r=c.ray(x,y); t=(z-c.pos[axis])/r[axis]; return [p+t*q for p,q in zip(c.pos,r)]
    def size(c,p): return sum((a-b)*k for a,b,k in zip(c.pos,p,c.back))/c.D/c.px   # world units per pixel there
def smooth(P,n=8):
    out=[]
    for i in range(len(P)-1):
        a,b,c,d=P[max(0,i-1)],P[i],P[i+1],P[min(len(P)-1,i+2)]
        for k in range(n):
            t=k/n; out.append([.5*(2*q+(r-p)*t+(2*p-5*q+4*r-s)*t*t+(3*q-p-3*r+s)*t**3) for p,q,r,s in zip(a,b,c,d)])
    return out+[list(P[-1])]
def strip(P,n=8):
    """A band along points (x,y,half width)."""
    q=smooth(P,n); l=[];r=[]
    for i,(x,y,w) in enumerate(q):
        a,b=q[max(0,i-1)],q[min(len(q)-1,i+1)]; d=math.hypot(b[0]-a[0],b[1]-a[1]); nx,ny=-(b[1]-a[1])/d,(b[0]-a[0])/d
        l.append([x+nx*w,y+ny*w]); r.append([x-nx*w,y-ny*w])
    return unloop(r+l[::-1])
def unloop(P):
    """Cuts the small loops out of an outline that crosses itself."""
    P=[list(p) for p in P]; again=True
    while again:
        again=False; n=len(P)
        for i in range(n):
            a,b=P[i],P[(i+1)%n]
            for j in range(i+2,n):
                if (j+1)%n==i: continue
                c,d=P[j],P[(j+1)%n]; D=(b[0]-a[0])*(d[1]-c[1])-(b[1]-a[1])*(d[0]-c[0])
                if abs(D)<1e-12: continue
                t=((c[0]-a[0])*(d[1]-c[1])-(c[1]-a[1])*(d[0]-c[0]))/D; u=((c[0]-a[0])*(b[1]-a[1])-(c[1]-a[1])*(b[0]-a[0]))/D
                if 0<=t<=1 and 0<=u<=1:
                    x=[a[0]+t*(b[0]-a[0]),a[1]+t*(b[1]-a[1])]; P=P[:i+1]+[x]+P[j+1:] if j-i<n/2 else P[i+1:j+1]+[x]; again=True; break
            if again: break
    q=[p for k,p in enumerate(P) if math.dist(p,P[k-1])>.004]
    return q
def gear(r,teeth,depth,spokes=0,hub=.25,rim=.72,w=.1):
    """A gear whose spokes keep the same width (w times the radius) all the way out."""
    pts=ring(r,teeth,depth); holes=[]; n=10
    for i in range(spokes):
        a0,a1=2*math.pi*i/spokes,2*math.pi*(i+1)/spokes; q=[]
        for f,o in((rim,0),(hub,1)):
            d=math.asin(min(.9,w/2/f)); u,v=a0+d,a1-d
            if v<=u: u=v=(a0+a1)/2
            arc=[[r*f*math.cos(u+(v-u)*k/n),r*f*math.sin(u+(v-u)*k/n)] for k in range(n+1)]; q+=arc[::-1] if o else arc
        holes.append([p for k,p in enumerate(q) if math.dist(p,q[k-1])>.004])
    return pts,holes
