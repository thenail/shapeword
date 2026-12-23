"""The old brick ledge the monk sits on: every brick worn in its own way. python monk_ruin.py"""
import numpy as np
from scipy.ndimage import gaussian_filter,map_coordinates
from monk_robe import DIR,EDGE,ply
VOL=None
def noise(P,scale,seed=0,octaves=3):
    """Smooth 3D noise, about -1 to 1; scale: bumps per meter."""
    global VOL
    if VOL is None: v=gaussian_filter(np.random.default_rng(3).normal(size=(64,64,64)).astype("f4"),.8,mode="wrap"); VOL=v/v.std()/2
    return sum(.5**k*map_coordinates(VOL,((P*scale*2**k+seed*7.3+k*11.1)%64).T,order=1,mode="grid-wrap") for k in range(octaves))
def cube(n):
    """A cube's surface as a closed net with n cells along each edge, closer together near the edges."""
    t=np.linspace(-1,1,n+1); a,b=np.meshgrid(t,t,indexing="ij"); a,b=a.ravel(),b.ravel(); P=[];F=[]; i,j=np.meshgrid(np.arange(n),np.arange(n),indexing="ij"); q=(i*(n+1)+j).ravel(); T=np.concatenate([np.stack([q,q+n+1,q+n+2],1),np.stack([q,q+n+2,q+1],1)])
    for ax in range(3):
        for s in(-1,1): p=np.empty((len(a),3)); p[:,ax]=s; p[:,(ax+1)%3]=a; p[:,(ax+2)%3]=b; F.append((T if s>0 else T[:,::-1])+len(P)*len(a)); P.append(p)
    P,F=np.concatenate(P),np.concatenate(F); _,k,inv=np.unique(np.round(P,6),axis=0,return_index=True,return_inverse=True); return np.sign(P[k])*(1-(1-np.abs(P[k]))**1.6),inv.ravel()[F]
def bricks(boxes,name,n=12,wear=1.,seed=0):
    """boxes: center, half size, turn about z in degrees."""
    Q,F=cube(n); r=np.random.default_rng(seed); V=[];U=[]
    for c,h,turn in boxes:
        h=np.array(h)*r.uniform(.965,1.,3); rad=.007; p=Q*h; inner=np.clip(p,-(h-rad),h-rad); d=p-inner; l=np.linalg.norm(d,axis=1); face=np.sign(Q)*(np.abs(Q)>.999); d=np.where(l[:,None]>1e-6,d/(l[:,None]+1e-9),face); p=inner+d*rad
        edge=np.sort(np.abs(p)/h*1.,axis=1)[:,1]; edge=np.clip((edge-.72)/.28,0,1); w=p+np.array(c)*9.7+r.uniform(0,9,3)
        a=noise(w,16)*.0032+noise(w,70,2)*.0011; chip=np.clip(noise(w,22,5)-.35,0,1)*.022*edge; p=p-d*(np.maximum(a,-.002)+chip+.002)[:,None]*wear
        t=np.radians(turn+r.normal(0,.7)); s=np.radians(r.normal(0,.5,2)); R=np.array([[np.cos(t),-np.sin(t),0],[np.sin(t),np.cos(t),0],[0,0,1]])@np.array([[1,0,s[0]],[0,1,s[1]],[-s[0],-s[1],1]]); V.append(p@R.T+np.array(c)); U.append(np.stack([np.full(len(p),r.random()),edge],1))
    m=len(Q); ply(DIR/f"{name}.ply",np.concatenate(V),np.concatenate([F+i*m for i in range(len(V))]),np.concatenate(U)); print(name,len(boxes),"bricks",len(V)*m,"points",flush=True)
L,W,T=.24,.115,.055; G=.010   # brick and joint
def ledge():
    r=np.random.default_rng(1); B=[]; x0,x1=-1.9,3.6
    x=x0
    while x<x1: B.append(((x+W/2,EDGE+L/2-.012+r.normal(0,.003),-T/2-.001+r.normal(0,.0012)-.001),(W/2,L/2,T/2),0)); x+=W+G                  # the edge: bricks laid across
    y=EDGE+L+G; k=0
    while y<1.0:                                                                                                                        # the floor behind it
        x=x0-(k%2)*L/2
        while x<x1: B.append(((x+L/2,y+W/2,-T/2-.004+r.normal(0,.0015)),(L/2,W/2,T/2),0)); x+=L+G
        y+=W+G; k+=1
    for k in range(6):                                                                                                                  # the wall under it
        z=-(T+G)*(k+1)-T/2; x=x0-(k%2)*L/2
        while x<x1: B.append(((x+L/2,EDGE+W/2+.010+r.normal(0,.003),z),(L/2,W/2,T/2),0)); x+=L+G
    bricks(B,"ledge",11,1.,2)
def stump(name,x0,y0,nx,ny,rows,seed):
    """What is left of a pillar or wall, with its mortar: a brick only stays where the ones below carry it."""
    r=np.random.default_rng(seed); B=[];M=[]; peak=nx*r.uniform(.3,.7); have=None
    for k in range(rows):
        now=set()
        for j in range(ny):
            for i in range(nx+1):
                o=k%2; under=have is None or ((i,j) in have and ((i-1 if o else i+1),j) in have) or (((i,j) in have or ((i-1 if o else i+1),j) in have) and r.random()<.30); high=rows*(1-.75*abs(i-peak)/nx)-j*.5
                if under and (k<2 or k<high+r.uniform(-1.2,.6)) and not(k==0 and i==nx): now.add((i,j)); c=(x0+(i+(0 if o else .5))*(L+G),y0+(j+.5)*(W+G),(k+.5)*(T+G)); B.append((c,(L/2,W/2,T/2),r.normal(0,1.))); M.append(((c[0],c[1],c[2]-T/2-G/2+.001),(L/2-.007,W/2-.006,G/2+.003),0)); M.append(((c[0]+L/2+G/2,c[1],c[2]),(G/2+.003,W/2-.009,T/2-.004),0)); M.append(((c[0],c[1]+W/2+G/2,c[2]),(L/2-.009,G/2+.003,T/2-.004),0))
        have=now
    bricks(B,name,8,1.2,seed); bricks(M,name+"_mortar",3,.5,seed+1)
def leaves(n=26):
    """Dry leaves of the bodhi tree: a heart with a long tip, curled."""
    r=np.random.default_rng(12); V=[];F=[];U=[]; H,W=15,9; t=np.linspace(0,1,H)[:,None]; s=np.linspace(-1,1,W)[None]
    w=np.interp(t,[0,.04,.14,.28,.45,.62,.76,.86,1],[.02,.26,.44,.49,.41,.26,.12,.04,.004]); i,j=np.meshgrid(np.arange(H-1),np.arange(W-1),indexing="ij"); q=(i*W+j).ravel(); T=np.concatenate([np.stack([q,q+1,q+W+1],1),np.stack([q,q+W+1,q+W],1)])
    spots=[(r.uniform(-1.3,2.4),r.choice([r.uniform(EDGE+.03,-.45),r.uniform(-.4,.9)])) for _ in range(400)]; spots=[(x,y) for x,y in spots if not(-.62<x<.68 and -.66<y<.75)][:n]
    for x,y in spots:
        L=r.uniform(.055,.10); c=r.uniform(.4,1.3); X=s*w*L*np.cos(c*.6); Y=(t-.4)*L-.05*L*np.abs(s)*(t<.1); Z=(np.abs(s)*w)**1.4*L*c*.9+((t-.45)**2)*L*r.uniform(.1,.9)+.002; P=np.stack(np.broadcast_arrays(X,Y,Z),-1).reshape(-1,3); a=r.uniform(0,6.28); R=np.array([[np.cos(a),-np.sin(a),0],[np.sin(a),np.cos(a),0],[0,0,1]]); P=P@R.T+np.array([x,y,.001])
        N=np.array([0,0,.0006]); m=len(V)*2*H*W; V.append(np.concatenate([P+N,P-N])); F+=[T+m,T[:,::-1]+m+H*W]; U.append(np.tile(np.stack(np.broadcast_arrays(np.full((H,W),r.random()),np.abs(s)),-1).reshape(-1,2),(2,1)))
    ply(DIR/"leaves.ply",np.concatenate(V),np.concatenate(F),np.concatenate(U))
def ruin():
    if (DIR/"leaves.ply").exists(): return
    ledge(); stump("pillar",1.55,.35,3,4,9,4); stump("wall",-1.95,.62,6,2,7,9); leaves()
if __name__=="__main__": DIR.mkdir(parents=True,exist_ok=True); ledge(); stump("pillar",1.55,.35,3,4,9,4); stump("wall",-1.95,.62,6,2,7,9); leaves()
