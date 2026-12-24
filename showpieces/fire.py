"""Flames for stove.py, as pictures with see-through parts: licking tongues, warped by turbulence that grows with height.  python fire.py"""
import numpy as np
from scipy.ndimage import gaussian_filter,map_coordinates
from PIL import Image
from kit import OUT
W,H=840,900   # 0.4 mm a pixel: 336 x 360 mm
def noise(r,sx,sy): n=gaussian_filter(r.standard_normal((H,W)),(sy,sx),mode="wrap"); return n/n.std()
def picture(seed,name,n=11,tall=1.):
    r=np.random.default_rng(seed); h,x=np.mgrid[0:H,0:W].astype(float); u=h/H   # row 0 is the bottom
    big=noise(r,75,110); mid=noise(r,26,48); fine=noise(r,8,20); xw=x+(big*30+mid*13)*np.clip(u*1.7,0,1)**.9+fine*5*np.clip(u*2,0,1); hw=h+mid*14*u+noise(r,30,30)*9*u
    heat=np.zeros((H,W)); thin=np.ones((H,W))
    for i in range(n):
        c=W*(.17+.66*(i+.5)/n)+r.normal(0,16); mids=1-abs(c/W-.5)*1.5; top=H*tall*(.30+.52*mids*r.uniform(.45,1.)); w=r.uniform(26,50)*(.7+.5*mids); lean=(W/2-c)*.42+r.normal(0,24)
        q=np.clip(hw/top,0,1.2); cx=c+lean*q**1.4+16*np.sin(q*5+r.uniform(0,6))*q; ww=w*np.clip(q/.16,.55,1)**.5*np.clip(1-q,0,1)**.8*(1+.35*np.exp(-((q-.22)/.16)**2))+1e-3
        d=np.abs(xw-cx)/ww; f=np.clip(1-d**2,0,1)*(1-.55*q); heat=np.maximum(heat,f)+.22*np.minimum(heat,f); thin*=1-.62*np.clip(1-d**1.6,0,1)*np.clip(1.15-q,0,1)
    streak=.78+.22*noise(r,6,60); hole=np.clip(1.15-np.clip(mid*.5+fine*.35-.55+u*.9,0,1)*1.1,0,1); heat=gaussian_filter(np.clip(heat*streak,0,1.3),1.2); a=(1-thin)*np.clip(streak,.45,1.2)*hole
    rim=np.exp(-((heat-.17)/.12)**2)*.22; a=np.clip(a+rim*np.clip(heat/.1,0,1),0,1)*np.clip(u/.035,0,1)**.7; edge=np.clip(np.minimum(x,W-1-x)/40,0,1); a=gaussian_filter(a*edge*np.clip((1-u)/.05,0,1),1.)
    f=np.clip(heat*1.02-.16*u,0,1); X=[0,.2,.45,.7,1]; rgb=np.stack([np.interp(f,X,c) for c in([.62,.95,1,1,1],[.07,.21,.43,.62,.80],[.0,.01,.045,.12,.32])],-1)
    b=(np.clip((.07-u)/.07,0,1)*np.clip(1-heat*.9,0,1))[...,None]*.75; rgb=rgb*(1-b)+np.array([.12,.22,.85])*b
    Image.fromarray((np.clip(np.concatenate([rgb,a[...,None]],-1)[::-1],0,1)*255).astype("uint8"),"RGBA").save(OUT/"fire"/name)
def make(n=5): (OUT/"fire").mkdir(parents=True,exist_ok=True); [picture(11+i,f"flame{i}.png",(11,9,10,8,9)[i],(1.,.85,1.05,.7,.9)[i]) for i in range(n)]
if __name__=="__main__":
    make(); s=Image.new("RGB",(2000,430),"#17110d"); [s.paste(p,(400*i,0),p) for i in range(5) for p in[Image.open(OUT/f"fire/flame{i}.png").resize((400,430))]]; s.save(OUT/"fire/all.png")
