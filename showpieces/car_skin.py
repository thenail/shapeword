"""The skin of our car: one smooth shape for body, pillars and glass, then cut into panels, windows and lamps.
Everything is in mm: x along the car (front at -x), y across, z up. Only the half with y>0 is made; it is mirrored when written."""
import math
import numpy as np
from scipy.interpolate import PchipInterpolator as Pchip,CubicSpline
AX=(-1395,1400); RW=374; ARCH=408; CZ=RW+10
def sstep(a,b,v): t=np.clip((v-a)/(b-a),0,1); return t*t*(3-2*t)
def smax(a,b,k): h=np.clip(.5+.5*(a-b)/k,0,1); return b+(a-b)*h+k*h*(1-h)
def smin(a,b,k): return -smax(-a,-b,k)
def rmin(a,b,r,p=2.35):
    """The smaller of two depths, with the corner rounded off over r."""
    u=np.maximum(r-a,0); v=np.maximum(r-b,0); return np.where((u>0)&(v>0),r-(u**p+v**p)**(1/p),np.minimum(a,b))
BON=CubicSpline([-2300,-2140,-1950,-1600,-1140,-700],[700,828,898,958,1006,1035]); CAB=CubicSpline([-1500,-1130,-760,-400,-60,500,1200,1750,2030,2300],[700,990,1246,1431,1513,1549,1536,1501,1468,1430])
def belt(x): return 962+.021*(x+800)+16*sstep(1000,1900,x)
def Y(x,z):
    """Half the width of the car at this place along it and this height."""
    u=(x-60)/2200; w=926-34*u**2-46*np.abs(u)**6; b=belt(x); q=(z-620)/330
    y=w-9*np.clip(q,0,2)**2-15*np.clip(-q,0,2)**2
    y=y-13*np.exp(-((z-455)/70)**2)*sstep(-1000,-600,x)*(1-sstep(700,1050,x))                 # the hollow low on the doors
    sh=b-82; y=y-.62*(smax(z-sh,0*z,16))+.62*smax(z-b-4,0*z,14)                                # over the shoulder, in to the glass
    y=y-.30*smax(z-b,0*z,30)-.00011*np.clip(z-b,0,900)**2
    for a,h in zip(AX,(17,24)): r=np.hypot(x-a,z-CZ); y=y+h*np.exp(-(np.clip(r-ARCH-12,0,999)/95)**2)*sstep(b+20,b-120,z)
    return y+15*np.exp(-((x-1330)/480)**2)*np.exp(-((z-845)/95)**2)
def Zt(x,y):
    v=np.abs(y)/700; bon=BON(np.clip(x+150*v**2.2*sstep(-1500,-2100,x),-2300,-700))-34*v**2+7*sstep(470+.10*(x+1140),395+.10*(x+1140),np.abs(y))*sstep(-2120,-1900,x)
    cab=CAB(np.clip(x-120*v**2*sstep(200,-900,x),-1500,2300))-38*v**2.2; return smax(bon,cab,13)
def Xf(y,z): return -2200+185*(np.abs(y)/860)**2.5+.00042*np.clip(z-600,0,999)**2+.0022*np.clip(480-z,0,999)**2*.6+9*sstep(630,682,z)*sstep(812,760,z)
def Xr(y,z): return 2196-120*(np.abs(y)/860)**2.7-.00016*np.clip(z-560,0,400)**2-14*sstep(572,628,z)-.40*np.clip(z-985,0,999)-.0013*np.clip(470-z,0,999)**2
def F(x,y,z):
    d=rmin(Y(x,z)-y,Zt(x,y)-z,62+16*sstep(-1200,-600,x)); d=rmin(d,x-Xf(y,z),64); d=rmin(d,Xr(y,z)-x,26+44*sstep(1300,900,z)); return rmin(d,z-(212+.00016*np.clip(-x-1500,0,999)**2+.00026*np.clip(x-1500,0,999)**2),55)
def grad(x,y,z,e=.6): g=np.stack([F(x-e,y,z)-F(x+e,y,z),F(x,y-e,z)-F(x,y+e,z),F(x,y,z-e)-F(x,y,z+e)],-1); return g/np.linalg.norm(g,axis=-1,keepdims=True)
def skin(nx=620,nt=500,nf=300):
    """Rays from a line inside the car meet its surface: the points of the skin, with exact normals."""
    x0,x1,zc=-1720,1760,690; f=np.linspace(.004,1,nf)*math.pi/2; X0=np.concatenate([np.full(nf-1,x0),np.linspace(x0,x1,nx),np.full(nf-1,x1)]); D=np.concatenate([-np.cos(f[:-1]),np.zeros(nx),np.cos(f[:-1])[::-1]]); S=np.concatenate([np.sin(f[:-1]),np.ones(nx),np.sin(f[:-1])[::-1]])
    t=np.linspace(-math.pi/2,math.pi/2,nt); A,B=np.meshgrid(np.arange(len(X0)),t,indexing="ij"); d=np.stack([D[A],S[A]*np.cos(B),S[A]*np.sin(B)],-1); o=np.stack([X0[A],0*B,0*B+zc],-1)
    lo=np.zeros(A.shape); hi=np.full(A.shape,1500.); step=np.linspace(60,1500,60); hit=np.zeros(A.shape,bool)
    for s in step:
        p=o+d*s; out=F(p[...,0],np.abs(p[...,1]),p[...,2])<0; hi=np.where(out&~hit,s,hi); lo=np.where(~out&~hit,s,lo); hit|=out
    for _ in range(26): m=(lo+hi)/2; p=o+d*m[...,None]; i=F(p[...,0],np.abs(p[...,1]),p[...,2])>0; lo=np.where(i,m,lo); hi=np.where(i,hi,m)
    P=(o+d*lo[...,None]).reshape(-1,3); P[np.abs(P[:,1])<1e-6,1]=0; N=grad(P[:,0],P[:,1],P[:,2]); on0=P[:,1]==0; N[on0,1]=0; N/=np.linalg.norm(N,axis=1,keepdims=True)
    n,m=A.shape; i=np.arange(n-1)[:,None]*m+np.arange(m-1)[None]; i=i.ravel(); T=np.concatenate([np.stack([i,i+m,i+m+1],1),np.stack([i,i+m+1,i+1],1)]); c=np.cross(P[T[:,1]]-P[T[:,0]],P[T[:,2]]-P[T[:,0]])
    if (c*N[T[:,0]]).sum()<0: T=T[:,::-1]
    return P,N,T[np.linalg.norm(c,axis=1)>1e-6]
def compact(P,N,T): u,i=np.unique(T,return_inverse=True); return P[u],N[u],i.reshape(-1,3)
def split(M,f):
    """Cuts a mesh along f=0: the part where f>0 and the rest, both with clean edges."""
    P,N,T=M; v=f(*P.T) if callable(f) else f; v=np.where(np.abs(v)<1e-7,1e-7,v); s=v[T]>0; k=s.sum(1); pos=[T[k==3]]; neg=[T[k==0]]; P2=[P];N2=[N]; base=len(P); cache={}
    X=T[(k==1)|(k==2)]; sx=v[X]>0; kk=sx.sum(1); lone=np.where(kk==1,np.argmax(sx,1),np.argmin(sx,1)); r=np.arange(len(X)); a,b,c=X[r,lone],X[r,(lone+1)%3],X[r,(lone+2)%3]
    e=np.concatenate([np.stack([a,b],1),np.stack([a,c],1)]); e.sort(1); ue,inv=np.unique(e,axis=0,return_inverse=True); inv=inv.ravel()
    if len(ue):
        w=(v[ue[:,0]]/(v[ue[:,0]]-v[ue[:,1]]))[:,None]; q=P[ue[:,0]]*(1-w)+P[ue[:,1]]*w; m=N[ue[:,0]]*(1-w)+N[ue[:,1]]*w; P2.append(q); N2.append(m/np.linalg.norm(m,axis=1,keepdims=True)); ab,ac=base+inv[:len(X)],base+inv[len(X):]
        one=np.stack([a,ab,ac],1); two=np.concatenate([np.stack([ab,b,c],1),np.stack([ab,c,ac],1)]); p1=kk==1; pp=np.concatenate([p1,p1]); pos+=[one[p1],two[~pp]]; neg+=[one[~p1],two[pp]]
    P,N=np.concatenate(P2),np.concatenate(N2); return tuple(compact(P,N,np.concatenate(t)) for t in(pos,neg))
def edges(M):
    P,N,T=M; e=np.concatenate([T[:,[0,1]],T[:,[1,2]],T[:,[2,0]]]); k=np.sort(e,1); _,i,c=np.unique(k,axis=0,return_index=True,return_counts=True); e=e[i[c==1]]; return e[~((P[e[:,0],1]<.01)&(P[e[:,1],1]<.01))]
def lipped(M,depth,close=False):
    """The panel with its edges turned in, so that it has a thickness; close also gives it a back (glass)."""
    P,N,T=M; e=edges(M); a,b=P[e[:,0]],P[e[:,1]]; a2,b2=a-N[e[:,0]]*depth,b-N[e[:,1]]*depth; n=np.cross(b-a,a2-a); l=np.linalg.norm(n,axis=1,keepdims=True); n=-n/np.maximum(l,1e-9); k=len(P); m=len(e); i=np.arange(m)
    Q=[P,a,b,b2,a2]; R=[N,n,n,n,n]; U=[T,np.stack([k+i,k+2*m+i,k+m+i],1),np.stack([k+i,k+3*m+i,k+2*m+i],1)]
    if close: j=k+4*m; Q.append(P-N*depth); R.append(-N); U.append(T[:,::-1]+j)
    return np.concatenate(Q),np.concatenate(R),np.concatenate(U)
def inset(M,d): P,N,T=M; return P-N*d,N,T
def join(*L):
    o=0; A=[];B=[];C=[]
    for P,N,T in L: A.append(P);B.append(N);C.append(T+o);o+=len(P)
    return np.concatenate(A),np.concatenate(B),np.concatenate(C)
def mirrored(M): P,N,T=M; k=np.array([1,-1,1.]); return join(M,(P*k,N*k,T[:,::-1]))
def write(path,M):
    P,N,T=M; path.parent.mkdir(parents=True,exist_ok=True); v=np.concatenate([P/1000,N],1).astype("<f4"); f=np.empty(len(T),dtype=[("n","u1"),("i","<i4",3)]); f["n"]=3; f["i"]=T
    path.write_bytes((f"ply\nformat binary_little_endian 1.0\nelement vertex {len(P)}\n"+"".join(f"property float {k}\n" for k in("x","y","z","nx","ny","nz"))+f"element face {len(T)}\nproperty list uchar int vertex_indices\nend_header\n").encode()+v.tobytes()+f.tobytes())
def path_distance(pts,closed=False):
    """How far a place is from a line through points, in the plane of two coordinates."""
    A=np.array(pts,float); B=np.roll(A,-1,0) if closed else A[1:]; A=A if closed else A[:-1]
    def d(u,v):
        r=np.full(np.shape(u),1e9)
        for a,b in zip(A,B): e=b-a; t=np.clip(((u-a[0])*e[0]+(v-a[1])*e[1])/(e@e),0,1); r=np.minimum(r,np.hypot(u-a[0]-t*e[0],v-a[1]-t*e[1]))
        return r
    return d
def rbox(u,v,u0,u1,v0,v1,r): a=np.abs(u-(u0+u1)/2)-(u1-u0)/2+r; b=np.abs(v-(v0+v1)/2)-(v1-v0)/2+r; return r-np.hypot(np.maximum(a,0),np.maximum(b,0))-np.minimum(np.maximum(a,b),0)
# where things are, as signed distances: above 0 is inside
near=lambda x,y,z:36-(Y(x,z)-y)                       # on the side of the car
ontop=lambda x,y,z:Y(x,z)-y-62                        # not at its side
def rail(x): return CAB(np.clip(x-150,-1500,2300))-92
def side_window(x,y,z): b=belt(x)+16; r=smin(smin(z-b,rail(x)-z,44),(1735-.52*(z-b)-x)*.88,60); return np.minimum(r,near(x,y,z))
def foot(x,y): return x+1112-.000245*y*y                # behind the line where the windscreen rises from the bonnet
def screen(x,y,z): return smin(smin(ontop(x,y,z),np.minimum(1452-z,(foot(x,y)+34)*.8),36),(200-x)*.5,20)
def rear_screen(x,y,z): return np.minimum(smin(smin(Y(x,z)-y-105,z-1035,50),1405-z,30),(x-1750)*.5)
def front_band(x,y,z): return np.minimum(rbox(y,z,-800,800,676,766,30),(-1700-x)*.3)
def tail_band(x,y,z): return np.minimum(rbox(y,z,-800,800,846,926,28),(x-1800)*.3)
def intake(x,y,z): return np.minimum(rbox(y,z,-560,560,338,452,34),(-1800-x)*.3)
def arch(x,y,z): r=np.minimum(np.hypot(x-AX[0],z-CZ),np.hypot(x-AX[1],z-CZ)); return np.minimum(ARCH-r,y-600)
def cladding(x,y,z): r=np.minimum(np.hypot(x-AX[0],z-CZ),np.hypot(x-AX[1],z-CZ)); return smax(np.minimum(ARCH+38-r,(y-600)),326+16*sstep(-1700,-2100,x)+40*sstep(1800,2100,x)-z,14)
def roofline(x,y,z): return np.minimum(np.maximum(z-rail(x)-12-95*sstep(-40,-430,x),np.minimum(z-1459,Y(x,z)-y-95)),x+900)
def inside(pts):
    """The signed distance to a closed outline in the plane of two coordinates: above 0 inside."""
    A=np.array(pts,float); d=path_distance(pts,True)
    def f(u,v):
        c=np.zeros(np.shape(u),bool)
        for (x0,y0),(x1,y1) in zip(A,np.roll(A,-1,0)):
            if y0!=y1: c^=((y0>v)!=(y1>v))&(u<(x1-x0)*(v-y0)/(y1-y0)+x0)
        return d(u,v)*np.where(c,1,-1)
    return f
FRONT_DOOR=inside([(-985,1500),(-990,966),(-1000,880),(-985,700),(-925,560),(-868,430),(-846,352),(-825,345),(270,345),(290,356),(297,385),(305,600),(306,1500)]); BACK_DOOR=inside([(306,1500),(305,600),(299,385),(304,356),(324,345),(850,345),(878,358),(905,410),(948,560),(1040,705),(1165,800),(1330,880),(1420,1010),(1480,1500)])
PANELS=[lambda x,y,z:np.minimum(z-np.interp(x,[-2060,-1900,-1500,-1000],[803,812,868,905]),-1006-x),lambda x,y,z:FRONT_DOOR(x,z),lambda x,y,z:BACK_DOOR(x,z),
 lambda x,y,z:np.minimum(np.minimum(np.interp(z,[600,640,830,940,1000,1420],[705,738,752,752,745,560])-y,z-601),x-1880)]+[lambda x,y,z,c=c:rbox(x,z,c-98,c+98,806,834,12) for c in(168,1030)]
def panels(M,gap=2.1):
    """Cuts the body into its panels, with a gap all round each of them."""
    out=[M]
    for f in PANELS: out=[q for m in out for q in(split(m,lambda *p:f(*p)-gap)[0],split(m,lambda *p:-f(*p)-gap)[0]) if len(q[2])]
    return out
def cached():
    """The skin takes a while: it is kept until the shape or this file's grid changes."""
    import hashlib,inspect; from kit import OUT
    k=hashlib.md5("".join(inspect.getsource(f) for f in(belt,Y,Zt,Xf,Xr,F,skin,rmin,smax)).encode()+repr([(c.x.tolist(),c.c.tolist()) for c in(BON,CAB)]).encode()).hexdigest(); f=OUT/"car/skin.npz"; f.parent.mkdir(parents=True,exist_ok=True)
    if f.exists():
        with np.load(f) as z: a,M=str(z["key"]),(z["points"],z["normals"],z["triangles"])
        if a==k: return M
    M=skin(); np.savez(f,key=k,points=M[0],normals=M[1],triangles=M[2]); return M
def parts():
    M=cached(); O={}; _,M=split(M,arch); clad,M=split(M,cladding); O["Cladding"]=clad; G={}
    for n,f in(("Side glass",side_window),("Windscreen",screen),("Rear screen",rear_screen),("Front lamp",front_band),("Tail lamp",tail_band)): G[n],M=split(M,f)
    cowl,w=split(G["Windscreen"],lambda x,y,z:46-foot(x,y)); O["Cowl"]=cowl; O["Screen edge"],G["Windscreen"]=split(w,lambda x,y,z:np.maximum(26-screen(x,y,z),74-foot(x,y)))
    O["Intake hole"],clad2=split(clad,intake); O["Cladding"]=clad2; hole,M=split(M,intake); O["Intake hole"]=join(O["Intake hole"],hole)
    under=inset(M,19)
    roof,M=split(M,roofline); O["Roof"]=roof
    trim,M=split(M,lambda x,y,z:np.maximum(np.maximum(side_window(x,y,z)+15,rear_screen(x,y,z)+12),np.minimum(np.minimum(np.minimum(z-belt(x)-6,-20-x),1500-z),foot(x,y)-10))); O["Window frame"]=trim
    O["Body"]=join(*[lipped(q,15) for q in panels(M)]); O["Under skin"]=under
    post,G["Side glass"]=split(G["Side glass"],lambda x,y,z:42-np.abs(x-(322-.13*(z-1000)))); post2,G["Side glass"]=split(G["Side glass"],lambda x,y,z:20-np.abs(x-(1335-.30*(z-1000)))); O["Window posts"]=join(post,post2)
    return O,G
