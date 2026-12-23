"""A brass orrery: glass planets, stone moons and their wheels on a walnut base. python orrery.py [gpu] [width height samples seconds]"""
import sys; from kit import *; from PIL import Image,ImageDraw,ImageFilter; import random
s=Scene(); random.seed(7)
c=Cam(26.015,28.4577,(-.013,0,-.677),px=97.459)   # solved from the rings of the picture, which share one middle
def H(xy,row):
    """How high above xy a row of the picture is."""
    a,b=-9,9
    for _ in range(50):
        m=(a+b)/2; v=[p-q for p,q in zip((*xy,m),c.pos)]; d=-sum(p*q for p,q in zip(v,c.back)); y=448-c.px*c.D*sum(p*q for p,q in zip(v,c.up))/d
        if y>row: a=m
        else: b=m
    return a
def px(xy,z,n): return n*c.size((*xy,z))
def pic(name,im,**k): OUT.mkdir(exist_ok=True); im.save(OUT/name,**k); return (OUT/name).as_posix()

# --- materials
def ramp(f,*st): return {"type":"color_ramp","fac":f,"stops":[list(q) for q in st]}
def noise(sc,d=4,seed=1,**k): return {"type":"noise","scale":sc,"detail":d,"seed":seed,**k}
def aged(dark,mid,light,r0,r1,sc=22):
    """Old metal: a little darker and duller in clouds, with fine scratches of roughness."""
    return {"metallic":1,"graph":{"coordinates":"object","nodes":{"n":noise(sc,5,3,roughness=.6),"f":noise(170,3,5),"m":{"type":"math","operation":"multiply_add","a":"f","b":.35,"c":"n"},"c":ramp("n",(.3,dark),(.5,mid),(.72,light)),
        "r":{"type":"map_range","value":"m","from_min":.4,"from_max":.95,"to_min":r1,"to_max":r0,"clamp":True}},"output":{"base_color":"c","roughness":"r","metallic":1}}}
BRASS=aged("#8b6c42","#a58253","#b59163",.22,.36); OLD=aged("#6f5d3c","#89744f","#99845f",.27,.42,14); BRONZE=aged("#44362f","#54443b","#625045",.26,.42); ROSE=aged("#574239","#6b5247","#7d6154",.2,.32)
STEEL={"color":"#a9a6a6","metallic":1,"roughness":.17}; IRON=aged("#574c46","#6b5f58","#7d7068",.26,.4); BLACK={"color":"#0a0908","roughness":.6}; LINE={"color":"#1b130a","metallic":.5,"roughness":.6}
def stone(seed,*st,sc=26,swirl=1.2):
    return {"graph":{"coordinates":"object","nodes":{"w":noise(sc,6,seed,roughness=.62,distortion=swirl),"f":noise(sc*7,4,seed+9,roughness=.7),"m":{"type":"math","operation":"multiply_add","a":"f","b":.4,"c":"w"},"c":ramp("m",*st)},"output":{"base_color":"c","roughness":.24}}}
RED=stone(3,(.5,"#300b0a"),(.7,"#4f1512"),(.9,"#64211b"),(1,"#7c4238")); GREY=stone(5,(.5,"#3b3b3a"),(.7,"#575653"),(.95,"#75716b")); BLUE=stone(8,(.5,"#141d29"),(.68,"#26364a"),(.86,"#435468"),(1,"#85888c"))
MIX=stone(4,(.5,"#2a3333"),(.62,"#4a5350"),(.7,"#6b6459"),(.78,"#6a3529"),(.95,"#471b16"),sc=11,swirl=2.4)
def grain(w,h,seed,base,dark,light):
    """Walnut: long wavy streaks and pores, running along x."""
    import numpy as np
    g=np.random.default_rng(seed); u=np.linspace(0,1,h,endpoint=False)[:,None]; x=np.linspace(0,1,w,endpoint=False)[None]; t=2*np.pi
    u=(u+.012*np.sin(t*(x+g.random()))+.006*np.sin(t*(3*x+g.random())+t*2*u)+.003*np.sin(t*(7*x+g.random())))%1
    def lines(k): v=g.random(k); i=u*k; a=i.astype(int)%k; f=i%1; f=f*f*(3-2*f); return v[a]*(1-f)+v[(a+1)%k]*f
    v=.3*lines(9)+.25*lines(37)+.2*lines(120)+.25*lines(400); v=np.clip((v-.22)/.56,0,1)[...,None]; b,k,l=(np.array(q,float) for q in(base,dark,light))
    im=Image.fromarray(np.where(v<.5,k+(b-k)*v*2,b+(l-b)*(v-.5)*2).astype("uint8")); dr=ImageDraw.Draw(im)
    for _ in range(int(w*h/260)): a,e=g.integers(w),g.integers(h); dr.line((a,e,a+int(g.integers(8,40)),e),fill=tuple(int(q*.7) for q in dark))
    return im.filter(ImageFilter.GaussianBlur(.6))
WOOD={"color":"#ffffff","image":pic("orrery_walnut.jpg",grain(1024,1024,6,(45,27,17),(25,15,9),(65,41,27)),quality=92),"image_mapping":"tile","image_scale":.42,"roughness":.3,"ior":1.38}

# --- small helpers
def T(n,xy,prof,mat,z=0,**k): return s.lathe(n,prof,mat,(xy[0],xy[1],z),**{"r":.015,"seg":48,**k})
def hoop(n,r0,r1,z0,z1,mat,xy=(0,0),seg=160,**k): return T(n,xy,[[r0,z0],[r1,z0],[r1,z1],[r0,z1],[r0,z0]],mat,seg=seg,**k)
def ringtube(n,R,z,rad,mat,sides=14,xy=(0,0)): return s.tube(n,[[R*math.cos(2*math.pi*k/128),R*math.sin(2*math.pi*k/128),0] for k in range(128)],rad,mat,(*xy,z),sides=sides,closed=True)
def G(n,xy,r,z,h,teeth,spokes=0,mat=BRASS,hub=.3,rim=.74,w=.2,depth=.075,turn=0,bevel=.012):
    """A wheel whose top is at height z."""
    g,ho=gear(r,teeth,depth,spokes,hub,rim,w); return s.ext(n,g,h,mat,(*xy,z-h),(0,0,turn),bevel=bevel,holes=ho)
def bearing(n,xy,r,z,outer=STEEL,h=.12,inner=.52,floor=True):
    """A ball bearing whose top is at height z."""
    hoop(n+" outer race",r*.8,r,z-h,z,outer,xy,64,r=.02); hoop(n+" inner race",r*inner*.8,r*inner+.02,z-h,z,STEEL,xy,48,r=.015)
    if floor: hoop(n+" floor",r*inner,r*.82,z-h,z-h*.75,BLACK,xy,48,r=0)
    m=r*(inner+.8)/2; q=r*(.8-inner)*.42; k=max(8,int(2*math.pi*m/(2.35*q)))
    for i in range(k): a=2*math.pi*i/k; s.ball(n+" ball",q,STEEL,(xy[0]+m*math.cos(a),xy[1]+m*math.sin(a),z-h*.42),seg=12)
def beam(n,a,b,rad,mat=BRASS): return s.along(n,disc(rad,0,math.dist(a,b)),mat,a,[q-p for p,q in zip(a,b)],seg=24,r=.01)
def moon(n,hub,arm,ball,r,mat,z,rod=.045,collar=.1):
    """An arm from the hub at height z to the pixel arm, a pin up from there and a stone ball seen at the pixel ball."""
    p=c.at(*arm,z); xy=(p[0],p[1]); t=H(xy,ball[1]); R=px(xy,t,r); d=norm([p[0]-hub[0],p[1]-hub[1],0]); a=(hub[0]+d[0]*.15,hub[1]+d[1]*.15,z)
    beam(n+" arm",a,(p[0],p[1],z),rod); T(n+" socket",xy,[[0,z-.13],[collar,z-.13],[collar,z+.08],[collar*1.08,z+.09],[collar*1.08,z+.12],[collar*.7,z+.15],[0,z+.15]],BRASS,seg=32)
    T(n+" pin",xy,disc(.034,z+.1,t-R*.9),BRASS,seg=20,r=0); s.ball(n,R,mat,(*xy,t),(random.uniform(0,90),random.uniform(0,90),0),seg=48); return xy,t,R

# --- the rings
GR=(4.985,5.13,5.2); T("Great ring",(0,0),[[4.783,-.115],[5.38,-.115],[5.38,-.008],[5.372,0],*[p for q in GR[::-1] for p in([q+.017,0],[q+.015,-.035],[q,-.035],[q-.002,0])],[4.79,0],[4.783,-.008],[4.783,-.115]],OLD,seg=256,r=0)
for q in GR: hoop("Great ring line",q+.0005,q+.0145,-.05,-.02,LINE,seg=192,r=0)   # dark wax in the engraved lines
ringtube("Dark ring",4.247,-.02,.034,ROSE); ringtube("Brass ring",3.2,.18,.062,BRASS,18)
ZS=.5; T("Steel ring",(0,0),[[1.93,ZS-.09],[2.2,ZS-.09],[2.26,ZS-.03],[2.26,ZS+.01],[2.2,ZS+.03],[2.15,ZS-.005],[2.12,ZS-.005],[2.09,ZS+.03],[2.03,ZS+.03],[2.0,ZS+.0],[1.97,ZS+.0],[1.93,ZS+.02],[1.93,ZS-.09]],STEEL,seg=192,r=.012)

# --- the base
ZT=-2.257; ZW=ZT-.1
T("Upper base",(0,0),[[0,ZW-.95],[3.6,ZW-.95],[3.95,ZW-.9],[4.25,ZW-.72],[4.4,ZW-.46],[4.36,ZW-.24],[4.22,ZW-.12],[4.17,ZW-.13],[4.13,ZW-.06],[4.06,ZW-.02],[4.0,ZW-.05],[3.97,ZW],[0,ZW]],WOOD,seg=192,r=.05)
T("Under base",(0,0),[[0,ZW-1.5],[2.9,ZW-1.5],[3.3,ZW-1.42],[3.45,ZW-1.25],[3.4,ZW-1.08],[3.3,ZW-.94],[0,ZW-.94]],WOOD,seg=160,r=.05)
hoop("Base plate",3.36,3.79,ZW-.004,ZT,OLD,seg=192)
ZL=-4.222; ZM=ZL-.1
T("Lower base",(0,0),[[0,ZM-1.6],[4.9,ZM-1.6],[5.2,ZM-1.0],[5.3,ZM-.58],[5.24,ZM-.3],[5.08,ZM-.13],[5.02,ZM-.14],[4.97,ZM-.07],[4.9,ZM-.02],[4.84,ZM-.05],[4.8,ZM],[0,ZM]],WOOD,seg=192,r=.05)
hoop("Lower plate",4.36,4.58,ZM-.004,ZL,OLD,seg=192)
P=[c.at(265,848,ZM),c.at(938,850,ZM)]; RF=sum(math.hypot(p[0],p[1]) for p in P)/2; A0=math.degrees(math.atan2(P[0][1],P[0][0])); A1=math.degrees(math.atan2(P[1][1],P[1][0]))
for a in(A0,A1,-106,-73,90+40,90-40,90):
    a=math.radians(a); xy=(RF*math.cos(a),RF*math.sin(a)); T("Base pillar",xy,[[0,ZM-.01],[.36,ZM-.01],[.36,ZM+.04],[.24,ZM+.07],[.24,ZM+.16],[.2,ZM+.2],[.13,ZM+.24],[.12,ZW-1.1],[.17,ZW-1.0],[.17,ZW-.6],[0,ZW-.6]],BRASS)
ringtube("Rail",3.5,-1.72,.062,BRASS,16)
POSTS=[c.at(492,768,ZT),c.at(945,628,ZT),c.at(255,462,-.68)]; RP=3.6; PA=[math.atan2(p[1],p[0]) for p in POSTS]+[math.radians(68),math.radians(110)]
for a in PA:
    d=-.2 if a==PA[0] else 0   # the front one stays under the great ring
    xy=(RP*math.cos(a),RP*math.sin(a)); T("Post",xy,[[0,ZT-.01],[.13,ZT-.01],[.13,ZT+.24],[.15,ZT+.27],[.15,ZT+.55],[.13,ZT+.58],[.095,ZT+.75],[.09,-1.3],[.105,-1.15],[.135,d-.9],[.14,d-.74],[.115,d-.68],[.075,d-.68],[.06,d-.74],[0,d-.74]],BRASS,r=.02)
for x,y in((763,757),(286,678)):
    p=c.at(x,y,ZT); a=math.atan2(p[1],p[0]); T("Baluster",(3.5*math.cos(a),3.5*math.sin(a)),[[0,ZT-.01],[.085,ZT-.01],[.095,ZT+.2],[.075,ZT+.4],[.04,-1.72],[0,-1.72]],BRASS,seg=32)
# brackets: flat frames that carry the movement, from the posts inwards
def bracket(a,r0,zt=-.76,h=.07):
    d=(math.cos(a),math.sin(a)); o=[[r0,ZT],[r0+.28,ZT],[RP-.1,-1.02],[RP-.1,zt],[r0,zt]]; ho=[[[r0+.17,ZT+.25],[RP-.42,-1.02],[RP-.5,zt-.14],[r0+.17,zt-.14]]]
    s.add("Bracket",{"extrusion":[[r5(x*S),r5(y*S)] for x,y in o],"height":r5(h*S),"bevel":.0012,"bevel_segments":2,"holes":[[[r5(x*S),r5(y*S)] for x,y in q] for q in ho]},BRASS,(0,0,0),euler((d[0],d[1],0),(0,0,1),(d[1],-d[0],0)))
for a,r0 in zip(PA,(1.9,2.5,2.9,2.3,1.6)): bracket(a,r0)

# --- the movement under the sun
SUN=(0,0); BL=(-2.3,-1.49); RD=(2.44,2.45); ZA=-.02; HA=.19
def arm(n,to,slots,w0=.36,w1=.26):
    L=math.hypot(*to); e=[[L+w1*math.cos(t),w1*math.sin(t)] for t in(math.radians(q) for q in range(-90,91,15))]
    ho=[[[m+(l*.5-w)*(1 if abs(q)<90 else -1)+w*math.cos(math.radians(q)),w*math.sin(math.radians(q))] for q in [*range(-90,90,18),89,*range(91,270,18)]] for m,l,w in slots]
    s.ext(n,[[-.5,-w0],[L*.42,-w0],[L*.5,-w1],*e,[L*.5,w1],[L*.42,w0],[-.5,w0]],HA,BRASS,(0,0,ZA-HA),(0,0,math.degrees(math.atan2(to[1],to[0]))),bevel=.02,holes=ho)
arm("Blue arm",BL,[(1.98,.62,.13)]); arm("Red arm",RD,[(1.75,.7,.13),(2.75,.6,.13)]); s.o["Red arm"]["location"][2]-=.0004
T("Sun plate",SUN,[[0,-.03],[.8,-.03],[.86,.0],[.86,.1],[.84,.115],[.66,.115],[.645,.095],[0,.095]],BRASS,seg=96,r=.01)
T("Sun neck",SUN,[[0,.09],[.19,.09],[.19,.14],[.155,.17],[.13,.24],[.13,.32],[.18,.4],[.18,.46],[0,.46]],BRASS)
CW=.8; G("Centre wheel",SUN,.84,-.27,.16,44,0); T("Centre drum",SUN,[[0,-1.3],[.42,-1.3],[.42,-.43],[0,-.43]],BRASS); T("Centre foot",SUN,[[0,ZT],[.9,ZT],[.9,-1.9],[.7,-1.8],[.7,-1.3],[0,-1.3]],BRONZE,seg=96)
WR=(1.56,-.84); G("Right wheel",WR,.98,-.15,.15,56,4,turn=62,hub=.3,rim=.75); bearing("Right bearing",WR,.33,-.09,BRASS,h=.15)
k1,k2,k3=(H(WR,y) for y in(400,374,362)); T("Right spindle",WR,[[0,-.7],[.16,-.7],[.16,k1-.2],[.12,k1-.16],[.12,k1-.03],[.17,k1],[.17,k2-.1],[.14,k2-.08],[.14,k2-.02],[.1,k2],[.1,k3-.03],[.05,k3],[0,k3]],BRASS)
T("Right barrel",WR,[[0,-.62],[.5,-.62],[.58,-.56],[.58,-.46],[.5,-.4],[0,-.4]],BRASS,seg=64,r=.04)
t=H(WR,322); s.ball("Marbled moon",px(WR,t,27),MIX,(*WR,t),(20,40,10),seg=48); T("Marbled moon pin",WR,disc(.035,k3-.03,t-.2),BRASS,seg=20,r=0)
WF=(.86,-1.73); ZF=-.73; G("Front right wheel",WF,.9,ZF,.15,48,4,turn=20,hub=.32,rim=.73); bearing("Front bearing",WF,.3,ZF+.06,BRASS,h=.15)
g=gear(.17,12,.045)[0]; s.ext("Front pinion",g,.56,IRON,(*WF,-.52),bevel=.008); T("Front pinion arbor",WF,[[0,ZF-.9],[.13,ZF-.9],[.13,-.52],[0,-.52]],BRASS); T("Front pinion tip",WF,[[0,.03],[.1,.03],[.1,.1],[.05,.1],[.05,.06],[0,.06]],BRASS,seg=32,r=.01)
WL=(-.96,-.92); G("Front left wheel",WL,1.07,ZF,.15,56,5,turn=-90+36,hub=.36,rim=.78,w=.17); T("Front left drum",WL,[[0,ZF-.1],[.42,ZF-.1],[.42,ZF+.04],[.46,ZF+.06],[.46,ZF+.12],[0,ZF+.12]],BRASS,seg=64)
G("Dark pinion",WL,.48,-.33,.27,32,0,IRON,depth=.06); T("Dark pinion collar",WL,[[0,-.34],[.2,-.34],[.2,-.27],[.17,-.25],[.1,-.25],[.1,-.215],[0,-.215]],BRASS)
T("Left foot",WL,[[0,ZT],[.75,ZT],[.75,-1.75],[.6,-1.65],[.6,-1.2],[.3,-1.1],[.3,ZF-.05],[0,ZF-.05]],BRONZE,seg=96); T("Front drum",WF,[[0,-1.62],[.5,-1.62],[.5,-1.35],[0,-1.35]],BRONZE,seg=96); beam("Front bridge",(WF[0],WF[1],-1.5),(0,0,-1.5),.1,BRONZE); G("Front lower wheel",WF,.72,-1.42,.12,40,0,BRASS)
for x,y,r in((-.35,.95,.55),(.95,.75,.6)): G("Back wheel",(x,y),r,-.45,.14,36,4,hub=.3); T("Back arbor",(x,y),[[0,ZT],[.1,ZT],[.1,-.3],[0,-.3]],BRASS)
p=c.at(435,383,-.4); G("Small back wheel",(p[0],p[1]),.17,-.35,.07,20,0,depth=.035); T("Small back arbor",(p[0],p[1]),[[0,ZT],[.06,ZT],[.06,-.3],[0,-.3]],BRASS,seg=24)
# the dark cassette at the right
q=[c.at(x,y,-.7) for x,y in((775,521),(822,528),(901,484),(901,472),(868,452),(800,436))]; q=[[p[0],p[1]] for p in q]
s.ext("Cassette",[q[0],q[1],q[2],q[3],q[4],q[5],[1.35,-.2],[1.35,-1.35]],.33,BRONZE,(0,0,-1.03),bevel=.02,holes=[[c.at(x,y,-.7)[:2] for x,y in((790,503),(824,503),(866,480),(838,467),(800,466))]]); T("Cassette foot",(2.2,-.95),[[0,ZT],[.5,ZT],[.5,-1.9],[.12,-1.8],[.12,-1.02],[0,-1.02]],BRONZE)

# --- a planet's column: wheels, collars and moons on one axle
def planet(n,xy,row,r,mat,top):
    t=H(xy,row); R=px(xy,t,r); s.ball(n,R,mat,(*xy,t),seg=96); T(n+" stem",xy,[[0,top-.1],[.055,top-.1],[.055,t-R+.02],[0,t-R+.02]],BRASS,seg=24,r=0); return t,R
bz=lambda y:H(BL,y); top=bz(386)
T("Blue drum",BL,[[0,-.98],[1.0,-.98],[1.0,-.53],[.97,-.48],[.7,-.48],[.68,-.455],[.65,-.455],[.63,-.49],[0,-.49]],BRONZE,seg=128,r=.012); G("Blue lower wheel",BL,1.08,-1.03,.16,72,0,OLD); T("Blue lower drum",BL,[[0,-1.7],[.55,-1.7],[.55,-1.18],[0,-1.18]],BRONZE,seg=64)
T("Blue foot",BL,[[0,-2.0],[1.02,-2.0],[1.06,-1.96],[1.06,-1.83],[1.02,-1.79],[0,-1.79]],BRONZE,seg=128); T("Blue foot stem",BL,[[0,ZT],[.5,ZT],[.5,-1.65],[0,-1.65]],BRASS)
bearing("Blue bearing",BL,.35,-.36,STEEL,h=.14,inner=.62)
T("Blue column",BL,[[0,-.5],[.25,-.5],[.25,-.36],[.18,-.34],[.18,ZA-HA-.0],[.21,ZA-HA+.01],[.21,ZA+.03],[.17,ZA+.05],[.17,ZA+.22],[0,ZA+.22]],BRASS)
zg=bz(409); G("Blue wheel",BL,.79,zg,.13,48,4,turn=12,hub=.26,rim=.76,w=.17); T("Blue hub",BL,[[0,zg-.2],[.17,zg-.2],[.17,zg],[.21,zg+.02],[.21,zg+.08],[0,zg+.08]],BRASS)
T("Blue collar",BL,[[.1,zg+.09],[.22,zg+.09],[.22,zg+.17],[.21,zg+.175],[.21,zg+.185],[.22,zg+.19],[.22,top],[.17,top],[.17,top-.05],[.1,top-.05],[.1,zg+.09]],BRASS,r=.008); bearing("Blue top bearing",BL,.17,top-.012,STEEL,h=.04,inner=.5,floor=False)
planet("Blue planet",BL,305,70,{"color":"#0b2fd0","transmission":1,"roughness":.01,"ior":1.5},top)
za=top-.12
moon("Red moon",BL,(256,428),(252,349),26,RED,za); moon("Small red moon",BL,(470,390),(468,325.5),22,RED,za); moon("Grey moon",BL,(248,342),(248,267),20.5,GREY,za)
rz=lambda y:H(RD,y); top=rz(201); z1,z2=rz(213),rz(259)
T("Red collar",RD,[[.1,z1+.02],[.21,z1+.02],[.21,z1+.05],[.225,z1+.06],[.225,top],[.17,top],[.17,top-.05],[.1,top-.05],[.1,z1+.02]],BRASS,r=.008); bearing("Red top bearing",RD,.17,top-.012,STEEL,h=.04,inner=.5,floor=False)
G("Red wheel",RD,.79,z1,.14,48,4,turn=30,hub=.24,rim=.74,w=.2); G("Red lower wheel",RD,.86,z2,.15,54,4,turn=10,hub=.34,rim=.74,w=.16)
g=gear(.21,18,.04)[0]; s.ext("Red pinion",g,z1-.17-z2-.1,IRON,(*RD,z2+.1),bevel=.008); T("Red pinion foot",RD,disc(.235,z2+.0,z2+.1),STEEL); T("Red arbor",RD,disc(.1,-.9,top-.05),BRASS,seg=32)
T("Red neck",RD,[[0,ZA-.01],[.3,ZA-.01],[.3,z2-.17],[0,z2-.17]],BRONZE)
T("Red drum",RD,[[0,-.8],[.45,-.8],[.52,-.75],[.52,-.5],[.45,-.46],[.38,-.4],[.38,ZA-HA],[0,ZA-HA]],BRONZE,seg=96,r=.03); G("Red bottom pinion",RD,.3,-.84,.16,22,0,BRASS,depth=.05); T("Red bottom cap",RD,disc(.2,-.86,-.78),BRASS)
planet("Amber planet",RD,132,44.5,{"color":"#7a1f08","transmission":1,"roughness":.01,"ior":1.5},top)
za=top-.13; moon("Small blue moon",RD,(746,189),(746,125),16.5,BLUE,za,rod=.04,collar=.085); moon("Bright red moon",RD,(928,214),(931,150),20.5,RED,za,rod=.04,collar=.085)
moon("Blue moon",RD,(1046,296),(1054,183),27.5,BLUE,(z1-.14+z2)/2+.05,rod=.045)
beam("Red cross pin",(RD[0]+.4,RD[1]-.1,-.13),(RD[0]+.95,RD[1]-.5,-.13),.05); beam("Red pin head",(RD[0]+.7,RD[1]-.32,-.13),(RD[0]+.85,RD[1]-.43,-.13),.12)

# --- the sun: amber glass around glowing wisps
zs=H(SUN,260); RS=px(SUN,zs,102); s.ball("Sun",RS,{"color":"#ff9c2e","transmission":1,"roughness":.01,"ior":1.45,"emission_strength":.42,"graph":{"coordinates":"object","nodes":{"m":{"type":"mapping","scale":[1,1,2.6],"rotation":[12,-8,0]},"n":noise(9,6,4,roughness=.62,distortion=2.2,vector="m"),"c":ramp("n",(.36,"#160500"),(.52,"#7a3203"),(.66,"#d8700c"),(.85,"#ffae40"))},"output":{"base_color":[1,.36,.035],"emission":"c","transmission":1,"roughness":.01,"ior":1.45}}},(0,0,zs),seg=128)
def wisp(k,z,a0,a1,tilt,r,w,e):
    a=[math.radians(a0+(a1-a0)*i/24) for i in range(25)]; pts=[[r*math.cos(q),r*math.sin(q),z+tilt*math.sin(q*1.3+k)*.12] for q in a]
    s.tube("Wisp",pts,w,{"color":"#000000","emission":"#ff9a20","emission_strength":e},(0,0,zs),sides=6)
for k,q in enumerate(((.12,190,335,1,.8,.005,2.2),(-.1,200,350,-1,.84,.007,2.4),(-.22,215,320,1,.76,.005,1.6),(.05,20,170,1,.7,.007,2.4))): wisp(k,*q)

# --- the room
s.add("Backdrop",{"backdrop":True,"width":60,"depth":14,"height":44,"radius":5},{"color":"#46535d","roughness":.95},(0,4,-24),world=True)
s.env={"sky":"studio","ambient":.12,"background":"#11171b","show_sky":False,"sun_strength":0}
s.camera(c.pos,c.t,c.lens)
s.light("Key",(-1.5,-3,9.5),(0,0,0),44,14,8,"#fff4e8"); s.light("Cool side",(-12,-1,-.5),(-2,0,-2),42,6,9,"#aecdf0"); s.light("Warm side",(12,-3.5,.5),(1,0,-2.4),52,5,8,"#ffdcb4"); s.light("Back",(5,9.5,8),(0,0,0),18,7,4,"#ffeedd"); s.light("Wall wash",(-3,1,10.5),(-3,11,4.5),46,9,4,"#cfe0ec")
s.light("Sun glow",(0,0,.52),(0,0,-1),1.5,.7,color="#ffac58")
if __name__=="__main__": a=sys.argv[1:]; s.run("orrery",*(int(v) for v in a if v!="gpu"),device="gpu" if "gpu" in a else None)
