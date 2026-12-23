"""The monk's robe: three cloths that fall on the robot's body and come to rest. python monk_robe.py [skirt wrap shawl]

Each cloth is a net of points held together by springs of fixed length (position based dynamics). It is
pushed out of the body, which is a field of distances, and out of itself. A cloth that has come to rest
becomes part of the body for the next one. Meters; the monk sits on z = 0 and looks along -y."""
import sys,time
import numpy as np
from scipy.ndimage import distance_transform_edt,gaussian_filter,zoom
from scipy.interpolate import RectBivariateSpline as Spline
from scipy.spatial import cKDTree
from kit import OUT
DIR=OUT/"monk"; LO=np.array([-.95,-1.0,-.45],"f4"); HI=np.array([.95,.85,1.0],"f4"); C=.0075; EDGE=-.64   # EDGE: where the ledge ends
SH=(.225,0,.545); EL=(.31,-.05,.315); WR=(.098,-.215,.242); WAIST=(.150,.118,.235)   # left shoulder, elbow, wrist; the right ones mirror them
TORSO=[(0,.10),(.10,.150),(.20,.142),(.27,.140),(.36,.165),(.46,.192),(.53,.182),(.58,.125),(.625,.066),(.70,.05)]; FLAT=.74       # height, half width; depth is FLAT of it

# ---- the body as distances
def grid():
    n=np.ceil((HI-LO)/C).astype(int); return np.meshgrid(*[LO[k]+C*np.arange(n[k],dtype="f4") for k in range(3)],indexing="ij")
def capsule(G,a,b,ra,rb=None):
    a,b=np.array(a,"f4"),np.array(b,"f4"); u=b-a; t=np.clip(sum((G[k]-a[k])*u[k] for k in range(3))/max(u@u,1e-9),0,1); return np.sqrt(sum((G[k]-a[k]-t*u[k])**2 for k in range(3)))-(ra+((rb or ra)-ra)*t)
def torso(G):
    z,r=np.array(TORSO).T; w=np.interp(G[2],z,r).astype("f4"); q=np.sqrt(G[0]**2+(G[1]/FLAT)**2+1e-9); return np.maximum((q-w)*.8,G[2]-z[-1])
def ledge(G): return np.maximum(G[2],EDGE-G[1])
def body(arms=()):
    G=grid(); d=np.minimum(ledge(G),torso(G))
    for s in(-1,1):
        for a in((( s*.10,.0,.105),(s*.37,-.225,.105),.098,.082),((s*.37,-.225,.10),(-s*.05,-.385 if s>0 else -.33,.07),.078,.058)): d=np.minimum(d,capsule(G,*a))
        d=np.minimum(d,capsule(G,(s*.07,0,.53),(s*.19,0,.54),.055))                                     # collar bones
    for s in arms:
        m=lambda p:(s*p[0],p[1],p[2]); d=np.minimum(d,capsule(G,m(SH),m(SH),.068)); d=np.minimum(d,capsule(G,m(SH),m(EL),.050,.046)); d=np.minimum(d,capsule(G,m(EL),m(WR),.050,.036)); d=np.minimum(d,capsule(G,m(WR),(s*.07,-.31,.265),.036))
    if len(arms): d=np.minimum(d,capsule(G,(0,-.30,.24),(0,-.30,.30),.095))
    return d
def with_cloth(d,X,thick=.006):
    """Adds a cloth at rest to the body."""
    P=zoom(X,(4,4,1),order=1).reshape(-1,3) if X.ndim==3 else X; i=np.round((P-LO)/C).astype(int); ok=((i>=0)&(i<np.array(d.shape))).all(1); m=np.ones(d.shape,bool); m[tuple(i[ok].T)]=False
    return np.minimum(d,gaussian_filter(distance_transform_edt(m).astype("f4")*C,.8)-thick)
class Field:
    def __init__(s,d):
        s.n=np.array(d.shape); s.v=np.stack([d,*np.gradient(d,C)],-1).astype("f4").reshape(-1,4); s.st=np.array([d.shape[1]*d.shape[2],d.shape[2],1])
    def __call__(s,X):
        p=np.clip((X-LO)/C,0,s.n-1.001).astype("f4"); i=p.astype(np.int32); f=p-i; at=i@s.st; out=0
        for k in range(8):
            o=np.array([k>>2,k>>1&1,k&1]); w=np.prod(np.where(o,f,1-f),axis=1); out=out+w[:,None]*s.v[at+o@s.st]
        n=out[:,1:]; return out[:,0],n/(np.linalg.norm(n,axis=1,keepdims=True)+1e-9)

# ---- cloth
class Cloth:
    """X: rows x columns x 3; rest: where the points lie in the flat cloth; loop: the columns close to a ring."""
    def __init__(s,X,rest,loop=False,pinned=None,k=(1.,.35,.035)):
        s.shape=X.shape; H,W=X.shape[:2]; s.X=X.reshape(-1,3).astype("f4").copy(); s.V=np.zeros_like(s.X); s.w=np.ones(H*W,"f4"); s.rest=rest.reshape(H*W,-1).astype("f4"); s.b=[]
        if pinned is not None: s.w[pinned.reshape(-1)]=0
        s.home=s.X.copy(); I,J=np.meshgrid(np.arange(H),np.arange(W),indexing="ij")
        for di,dj,kk in((0,1,k[0]),(1,0,k[0]),(1,1,k[1]),(1,-1,k[1]),(0,2,k[2]),(2,0,k[2])):
            ok=(I+di<H)&(True if loop else (J+dj<W)&(J+dj>=0)); a=I[ok],J[ok]; col=(a[0]//max(di,1))%2 if di else (a[1]//dj)%2; p=a[0]*W+a[1]; q=(a[0]+di)*W+(a[1]+dj)%W
            for c in(0,1):
                i,j=p[col==c],q[col==c]; w=s.w[i]+s.w[j]; m=w>0; i,j,w=i[m],j[m],w[m]; r=s.length(i,j,rest,W,loop); s.b.append((i,j,r,kk*s.w[i]/w,kk*s.w[j]/w))
    def length(s,i,j,rest,W,loop): return np.linalg.norm(s.rest[i]-s.rest[j],axis=1)
    def run(s,field,seconds,thick=.004,own=.0065,h=1/500,drag=1.2,mu=.5,g=9.8,pull=None,log=""):
        t0=time.time(); X,V=s.X,s.V; pairs=None; n=int(seconds/h)
        for step in range(n):
            V[:,2]-=g*h*s.w; V*=1-drag*h; sp=np.linalg.norm(V,axis=1,keepdims=True); V*=np.minimum(1,2.2/(sp+1e-6)); old=X.copy(); X+=V*h
            if pull is not None: pull(s,X,step/n)
            for i,j,r,a,b in s.b:
                d=X[j]-X[i]; l=np.sqrt(np.einsum("ij,ij->i",d,d))+1e-9; d*=((l-r)/l)[:,None]; X[i]+=d*a[:,None]; X[j]-=d*b[:,None]
            if own:
                if step%10==0:
                    p=cKDTree(X).query_pairs(own*1.7,output_type="ndarray"); far=np.linalg.norm(s.rest[p[:,0]]-s.rest[p[:,1]],axis=1)>own*2.2; pairs=p[far]
                if len(pairs):
                    i,j=pairs.T; d=X[j]-X[i]; l=np.linalg.norm(d,axis=1)+1e-9; m=l<own; i,j,d,l=i[m],j[m],d[m],l[m]; q=d*(.5*(own-l)/l)[:,None]; k=np.concatenate([i,j]); q=np.concatenate([-q,q]); c=np.maximum(np.bincount(k,minlength=len(X)),1)
                    X+=np.stack([np.bincount(k,q[:,e],len(X)) for e in range(3)],1).astype("f4")/c[:,None]*s.w[:,None]
            d,nn=field(X); m=(d<thick)&(s.w>0); c=nn[m]; X[m]+=c*(thick-d[m])[:,None]; e=X[m]-old[m]; e-=c*np.einsum("ij,ij->i",e,c)[:,None]; X[m]-=mu*e
            V[:]=(X-old)/h
        sp=np.linalg.norm(V,axis=1); print(log,f"{time.time()-t0:.0f} s, speed {sp.mean():.3f}, {len(pairs) if pairs is not None else 0} pairs",flush=True); return s
    def points(s): return s.X.reshape(s.shape)
def settle(make,field,loop,seconds,k,own,pull=None,log=""):
    """A coarse net falls and comes to rest quickly; a net twice as fine then takes over and finds the small folds."""
    X,rest,pin=make(2); q=Cloth(X,rest,loop,pin,k); q.run(field,seconds,own=own*1.6,h=1/300,pull=pull,log=log+" falls"); Y,rest,pin=make(1); H,W=Y.shape[:2]; Z=q.points()
    if loop: Z=np.concatenate([Z[:,-4:],Z,Z[:,:4]],1)
    j=(np.arange(W)/W*(Z.shape[1]-8)+4) if loop else np.linspace(0,Z.shape[1]-1,W); S=np.stack([Spline(np.arange(Z.shape[0]),np.arange(Z.shape[1]),Z[...,e],s=0)(np.linspace(0,Z.shape[0]-1,H),j) for e in range(3)],-1)
    S+=np.random.default_rng(1).normal(0,.0004,S.shape); home=Y.copy(); q=Cloth(S,rest,loop,pin,k); q.home=home.reshape(-1,3).astype("f4")
    if pull is None: q.X[pin.reshape(-1)]=q.home[pin.reshape(-1)]
    q.run(field,.45,own=own,drag=2.5,pull=(lambda s,X,u:pull(s,X,1)) if pull else None,log=log+" folds"); q.run(field,.15,own=own,drag=25,pull=(lambda s,X,u:pull(s,X,1)) if pull else None,log=log+" rests"); return q.points()
def skirt():
    """A ring of cloth: its inner edge sits at the waist, the rest falls over the crossed legs."""
    def make(e):
        W,H=432//e,(72//e); a=np.linspace(0,2*np.pi,W+1)[:-1]; t=np.linspace(0,1,H)[:,None]; c,s=np.cos(a),np.sin(a)
        L=.565+.06*np.abs(c)**2-.10*np.clip(s,0,1)+.014*np.sin(3*a+1)+.012*np.sin(7*a); wx,wy,wz=WAIST; k=1.32        # more cloth than the ring needs: folds
        rest=np.stack([(.15*k+L*t)*c,(.15*k+L*t)*s],-1)*1.05
        X=np.stack([(wx+L*t*.97)*c,(wy+L*t*.97)*s,wz+.012+.035*t*(1-t)+.014*np.sin(18*a+2*np.sin(3*a))*t],-1); X[0]=np.stack([wx*c,wy*s,0*a+wz],-1)
        pin=np.zeros((H,W),bool); pin[0]=True; return X,rest,pin
    def gather(s,X,u):     # hands push the cloth on the ground together a little, so that it bunches up
        if .30<u<.62: m=(X[:,2]<.06)&(np.hypot(X[:,0],X[:,1])>.36); X[m,:2]*=1-.00042
        m=s.w==0; X[m]=s.home[m]
    return settle(make,Field(body()),True,2.2,(1.,.35,.05),.0065,pull=gather,log="skirt")
def crossing(a):
    """The upper edge of the wrap: under the right arm, across the chest and over the left shoulder. a = 0 is the left side, 90 degrees the back."""
    return .405+(.612-.405)*(.5+.5*np.cos(a))**.85
def surface(a,z,out=0.):
    zz,r=np.array(TORSO).T; w=np.interp(z,zz,r)+out; return np.stack([w*np.cos(a),w*FLAT*np.sin(a),z],-1)
def wrap(sk):
    """A tube of cloth around the chest that leaves the right shoulder bare. It is gathered on the left shoulder, so its folds fan out from there."""
    def make(e):
        W,H=312//e,72//e; u=np.linspace(0,2*np.pi,W+1)[:-1]; a=u-.55*np.sin(u); t=np.linspace(0,1,H)[:,None]; TW=.45      # many columns meet at angle 0, the shoulder; TW turns the lower edge, so the folds run aslant
        top=surface(a,crossing(a),.010); top[:,2]+=.004; top+=(.004*np.sin(u*26))[:,None]*np.stack([np.cos(a),np.sin(a),0*a],-1)
        v=u-TW; low=surface(v,np.full(W,.232),.014); low+=(.005*np.sin(u*22+1))[:,None]*np.stack([np.cos(v),np.sin(v),0*u],-1)
        z=.232*(1-t)+crossing(a)[None]*t; ang=v*(1-t)+a*t; b=(4*t*(1-t))**.7; X=surface(ang,z,.012+.035*b); X[0]=low; X[-1]=top
        high=np.linalg.norm(np.diff(X,axis=0),axis=2).sum(0)*1.17; g=1.42/(2*np.pi); rest=np.stack([g*np.cos(u)+0*t,g*np.sin(u)+0*t,t*high],-1)
        pin=np.zeros((H,W),bool); pin[0]=pin[-1]=True; return X,rest,pin
    return settle(make,Field(with_cloth(body(),sk)),True,1.4,(1.,.3,.05),.0055,log="wrap")
def shawl(sk,wr):
    """The folded outer robe over the left shoulder and arm, down to the lap in front and to the ground behind."""
    def make(e):
        H,W=176//e,72//e; y=np.linspace(-.62,.72,H)[:,None]; t=np.linspace(0,1,W)[None]; wide=.54
        x0=.072+.10*np.clip((-y-.10)/.5,0,1)**1.2; x=x0+t*wide; Y=y+0*t; X=np.stack([x0+(x-x0)*.92,Y,.668+0*Y+.014*np.sin(t*wide*60+3*np.sin(Y*3))],-1)
        pin=np.zeros((H,W),bool); pin[np.abs(y[:,0])<.05,:max(2,4//e)]=True; return X,np.stack([x,Y],-1),pin
    def lay(s,X,u): m=s.w==0; X[m]=s.home[m]; X[m,2]-=min(1,u*4)*.028
    return settle(make,Field(with_cloth(with_cloth(body((1,)),sk),wr)),False,2.0,(1.,.35,.045),.0065,pull=lay,log="shawl")

# ---- from net to cloth with a thickness
def fine(X,loop,n=2):
    if loop: X=np.concatenate([X[:,-4:],X,X[:,:4]],1)
    H,W=X.shape[:2]; B=Spline; i=np.linspace(0,H-1,(H-1)*n+1); j=np.arange(0,(W-1)*n+1)/n; Y=np.stack([B(np.arange(H),np.arange(W),X[...,k],s=0)(i,j) for k in range(3)],-1)
    return Y[:,4*n:-(4*n-1)][:,:(W-8)*n] if loop else Y
def shell(X,loop,thick=.0022):
    """Both sides of the cloth, closed along its edges, with its flat place as texture coordinates."""
    H,W=X.shape[:2]; du=(np.roll(X,-1,1)-np.roll(X,1,1)) if loop else np.gradient(X,axis=1); N=np.cross(du,np.gradient(X,axis=0)); N/=np.linalg.norm(N,axis=2,keepdims=True)+1e-12
    A,B=(X+N*thick/2).reshape(-1,3),(X-N*thick/2).reshape(-1,3); M=W if loop else W-1; i,j=np.meshgrid(np.arange(H-1),np.arange(M),indexing="ij"); p=(i*W+j).ravel(); q=(i*W+(j+1)%W).ravel(); a,b=p+W,q+W; n=H*W
    F=[np.stack(v,1) for v in((p,q,b),(p,b,a),(p+n,b+n,q+n),(p+n,a+n,b+n))]
    def edge(l): u,v=l[:-1],l[1:]; F.extend([np.stack([u,v+n,v],1),np.stack([u,u+n,v+n],1)])
    r=np.arange(W+1)%W if loop else np.arange(W); edge(r); edge(((H-1)*W+r)[::-1])
    if not loop: c=np.arange(H)*W; edge(c[::-1]); edge(c+W-1)
    s=np.concatenate([np.zeros((1,W)),np.cumsum(np.linalg.norm(np.diff(X,axis=0),axis=2),0)]); u=np.concatenate([np.zeros((H,1)),np.cumsum(np.linalg.norm(np.diff(X,axis=1),axis=2),1)],1); uv=np.stack([u,(s[-1]-s)],-1).reshape(-1,2)
    return np.concatenate([A,B]),np.concatenate(F),np.concatenate([uv,uv])
def ply(path,pos,faces,uv):
    v=np.empty(len(pos),[(c,"<f4") for c in "xyzst"])
    for k,c in enumerate("xyz"): v[c]=pos[:,k]
    v["s"],v["t"]=uv[:,0],uv[:,1]; f=np.empty(len(faces),[("n","u1"),("i","<i4",(3,))]); f["n"]=3; f["i"]=faces
    head="ply\nformat binary_little_endian 1.0\nelement vertex %d\n%selement face %d\nproperty list uchar int vertex_indices\nend_header\n"%(len(v),"".join(f"property float {c}\n" for c in "xyzst"),len(f))
    path.write_bytes(head.encode()+v.tobytes()+f.tobytes())
def robe(redo=()):
    """The three cloths at rest, made again when named or missing."""
    DIR.mkdir(parents=True,exist_ok=True); f=lambda n:DIR/f"{n}.npy"; new=False; out=[]
    for n,make in(("skirt",skirt),("wrap",wrap),("shawl",shawl)):
        if new or n in redo or not f(n).exists(): np.save(f(n),make(*out)); new=True
        out.append(np.load(f(n)))
    return dict(zip(("skirt","wrap","shawl"),out))
if __name__=="__main__": robe(sys.argv[1:])
