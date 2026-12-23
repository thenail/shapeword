"""Old broad trees and bushes behind the monk: branches that fork, and a leaf for every place on the twigs. python monk_trees.py"""
import numpy as np
from monk_robe import DIR,ply
unit=lambda v:v/(np.linalg.norm(v,axis=-1,keepdims=True)+1e-9)
def limb(P,R,sides):
    """A bent tube, thinner toward its end."""
    P=np.array(P); d=unit(np.gradient(P,axis=0)); x=unit(np.cross(d,[.31,.95,.05])); y=np.cross(d,x); a=np.linspace(0,2*np.pi,sides+1)[:-1]; V=(P[:,None]+np.array(R)[:,None,None]*(np.cos(a)[None,:,None]*x[:,None]+np.sin(a)[None,:,None]*y[:,None])).reshape(-1,3)
    i,j=np.meshgrid(np.arange(len(P)-1),np.arange(sides),indexing="ij"); p=(i*sides+j).ravel(); q=(i*sides+(j+1)%sides).ravel(); return V,np.concatenate([np.stack([p,q,q+sides],1),np.stack([p,q+sides,p+sides],1)])
def tree(name,seed,h=8.,trunk=True,leaves=42000,size=.085):
    r=np.random.default_rng(seed); W=[]; tips=[]
    def grow(p,d,l,rad,level):
        n=6; P=[p]; R=[rad*(1.35 if level==0 else 1)]; bend=r.normal(0,.16,3)
        for k in range(1,n+1): d=unit(d+bend/n*2+r.normal(0,.07,3)+np.array([0,0,.035*level])); P.append(P[-1]+d*l/n); R.append(rad*(1-.42*k/n))
        W.append(limb(P,R,10 if level<2 else 5))
        if level>=3: tips.extend((q,l) for q in P[2:])
        if level==5: return
        m=4 if level==0 else (3 if r.random()<.55 else 2); a0=r.uniform(0,6.28); x=unit(np.cross(d,[.2,.9,.3])); y=np.cross(d,x)
        for k in range(m): a=a0+2*np.pi*k/m+r.normal(0,.35); s=np.radians(r.uniform(28,58) if level<2 else r.uniform(22,52)); grow(P[-1] if k or level==0 else P[-2],unit(d*np.cos(s)+(x*np.cos(a)+y*np.sin(a))*np.sin(s)),l*r.uniform(.66,.86),R[-1]*r.uniform(.62,.82),level+1)
    if trunk: grow(np.zeros(3),np.array([r.normal(0,.08),0,1.]),h*.27,h*.036,0)
    else:
        for k in range(9): a=r.uniform(0,6.28); s=r.uniform(.2,1.1); grow(np.array([r.normal(0,.16*h),r.normal(0,.16*h),0]),np.array([np.cos(a)*np.sin(s),np.sin(a)*np.sin(s),np.cos(s)]),h*.30,h*.012,3)
    o=0; V=[];F=[]
    for v,f in W: V.append(v); F.append(f+o); o+=len(v)
    V=np.concatenate(V); f=h/max(p[2] for p,_ in tips); V*=f; ply(DIR/f"{name}_wood.ply",V,np.concatenate(F),np.zeros((len(V),2)))
    T=np.array([p for p,_ in tips])*f; T=T[T[:,2]>.36*h] if trunk else np.concatenate([T,T*[1.05,1.05,.45]]); clump=r.random(len(T)); k=r.integers(0,len(T),leaves); C=T[k]+r.normal(0,1,(leaves,3))*[.030*h,.030*h,.021*h]; N=unit(r.normal(0,.55,(leaves,3))+[0,0,.9]); X=unit(np.cross(N,r.normal(0,1,(leaves,3)))); Y=np.cross(N,X); s=size*r.uniform(.7,1.35,(leaves,1))*(1 if trunk else .55)
    Q=np.stack([C-Y*s*1.1,C+X*s*.62-N*s*.12,C+Y*s*1.25-N*s*.25,C-X*s*.62-N*s*.12],1).reshape(-1,3); i=np.arange(leaves)[:,None]*4; U=np.repeat(np.stack([np.clip(.6*clump[k]+.4*r.random(leaves),0,1),C[:,2]/h],1),4,0); ply(DIR/f"{name}_leaves.ply",Q,np.concatenate([i+[0,1,2],i+[0,2,3]]),U); print(name,len(W),"branches",leaves,"leaves",flush=True)
KINDS={"oldtree":(3,8.,True,24000,.15),"widetree":(11,8.,True,24000,.15),"youngtree":(23,8.,True,18000,.15),"thicket":(5,1.6,False,9000,.13)}
def middle(f):
    """Where an imported part's origin comes to lie: the middle of its box."""
    b=(DIR/f"{f}.ply").read_bytes(); e=b.index(b"end_header\n")+11; n=int(b[:e].split(b"element vertex ")[1].split()[0]); v=np.frombuffer(b[e:e+n*20],"<f4").reshape(-1,5)[:,:3]; return (v.min(0)+v.max(0))/2
def trees(again=False):
    for n,a in KINDS.items():
        if again or not (DIR/f"{n}_leaves.ply").exists(): tree(n,*a)
if __name__=="__main__": DIR.mkdir(parents=True,exist_ok=True); trees(True)
