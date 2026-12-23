"""A modular synthesizer in a walnut case, with patch cables. python synth.py [gpu] [width height samples seconds]"""
import sys; from kit import *; from PIL import Image,ImageDraw,ImageFilter; import random
s=Scene(); random.seed(4)
c=Cam(-2.1637,23.5468,(4.3605,2.0491,3.377),px=90.3522,yaw=-31.9494)   # solved from the corners of the case in the picture
# the sloping panel: u goes right, v down the slope, h out of it
YC,ZC,ZD=3.1059,6.4872,.6785; YB,ZC2,YE,YW=5.4399,6.1182,.7067,8.8; L=math.hypot(YC,ZC-ZD); d=(0,-YC/L,(ZD-ZC)/L); n=(0,d[2],-d[1]); TILT=math.degrees(math.atan2(-n[1],n[2])); R=(TILT,0,0); W=10
def P(u,v,h=0): return [u,YC+v*d[1]+h*n[1],ZC+v*d[2]+h*n[2]]
def uv(x,y,h=0):
    """The place on the panel, or h above it, that a pixel of the picture shows."""
    r=c.ray(x,y); o=P(0,0,h); t=sum((a-b)*k for a,b,k in zip(o,c.pos,n))/sum(a*b for a,b in zip(r,n)); q=[a+t*b for a,b in zip(c.pos,r)]
    return q[0],sum((a-b)*k for a,b,k in zip(q,o,d))
# the numbers below are places in enlarged cut-outs of the picture
CUT={"a":(190,140,4),"b":(490,170,4),"c":(770,200,4),"d":(240,400,4),"e":(490,420,4),"f":(690,420,3)}
def px(k,x,y): a,b,z=CUT[k]; return a+x/z,b+y/z
def on(k,x,y,h=0): return uv(*px(k,x,y),h)
def level(q,i=1):
    """Places in one row (or column, i=0) that are meant to line up do."""
    m=sum(p[i] for p in q)/len(q); return [(p[0],m) if i else (m,p[1]) for p in q]
STEEL={"color":"#cfd1d4","metallic":1,"roughness":.2}; DARK={"color":"#0b0b0c","roughness":.4}; RUB={"color":"#222326","roughness":.36}; BLACK={"color":"#030303","roughness":.6}; SCR={"color":"#3a3c40","metallic":1,"roughness":.3}
TEAL,AMBER="#1cd8cf","#ff8c12"
def pic(name,im,**k): OUT.mkdir(exist_ok=True); im.save(OUT/name,**k); return (OUT/name).as_posix()

# --- walnut, drawn as grain: long wavy streaks and pores
def grain(w,h,seed,base,dark,light,flip=False):
    import numpy as np
    g=np.random.default_rng(seed); y=np.linspace(0,1,h)[:,None]; x=np.linspace(0,1,w)[None,:]; q=2*np.pi
    wob=sum(a*np.sin(q*(f*y+p)) for a,f,p in((.012,1,.1),(.006,2,.4),(.003,5,.7))); u=(x+wob*(1+.6*np.sin(q*x)))%1
    def lines(k,s): v=g.random(k); v=(v+np.roll(v,1))/2 if s else v; i=u*k; a=i.astype(int)%k; f=i%1; f=f*f*(3-2*f); return v[a]*(1-f)+v[(a+1)%k]*f
    t=.3*lines(9,1)+.25*lines(37,0)+.2*lines(120,0)+.25*lines(400,0); t=np.clip((t-.22)/.56,0,1)[...,None]; b,k,l=(np.array(v,float) for v in(base,dark,light)); im=np.where(t<.5,k+(b-k)*t*2,b+(l-b)*(t-.5)*2)
    im=im.astype("uint8"); im=Image.fromarray(im); dr=ImageDraw.Draw(im)
    for _ in range(int(w*h/260)): a,e=g.integers(w),g.integers(h); r=int(g.integers(5,34)*h/1024); dr.line((a,e,a,e+r),fill=tuple(int(v*.72) for v in dark))
    im=im.filter(ImageFilter.GaussianBlur(.6)); return im.rotate(90,expand=True) if flip else im
WAL={"color":"#ffffff","image":pic("walnut.jpg",grain(1024,1024,5,(68,40,28),(37,21,14),(90,57,41)),quality=92),"image_mapping":"tile","image_scale":.36,"roughness":.45}
DESK={"color":"#ffffff","image":pic("desk.jpg",grain(1024,1024,9,(66,35,22),(38,20,12),(88,50,32),True),quality=92),"image_mapping":"tile","image_scale":.9,"roughness":.22}

# --- case
SIDE=[[0,ZD],[YE,0],[YB,0],[YB,ZC2],[YC,ZC]]
TW=.33
for nme,x in(("Left side",-TW),("Right side",W)): 
    s.ext(nme,SIDE,TW,WAL,(x,0,0),(90,0,90),bevel=.02); m=x+TW/2
    for k,(a,b) in enumerate((((0,ZD),(YC,ZC)),((YC,ZC),(YB,ZC2)),((YE,0),(0,ZD)))):   # its edges: the grain runs along them
        l=math.dist(a,b); s.box(nme+" edge",[TW,l,.03],WAL,(m,(a[0]+b[0])/2,(a[1]+b[1])/2),(math.degrees(math.atan2(b[1]-a[1],b[0]-a[0])),0,0),bevel=.014)
VOID={"color":"#040404","roughness":.9}; s.ext("Case inside",[[.2,ZD],[1.2,.02],[YB-.1,.02],[YB-.1,ZC2-.06],[YC+.06,ZC-.1]],W,VOID,(0,0,0),(90,0,90),bevel=0)
s.box("Light strip",[W-.04,.04,.032],{"color":"#ffffff","emission":"#fff0dc","emission_strength":2},(W/2,1.1,.055),bevel=.01)
s.box("Bottom lip",[W,.1,.07],SCR,P(W/2,L+.03,-.06),R,bevel=.02); s.box("Top rail",[W,.12,.12],{"color":"#26282b","metallic":.8,"roughness":.35},P(W/2,-.03,-.03),R,bevel=.02)
for x,y in((151,188),(104,235),(105,720),(234,746)): p=c.at(x,y,-TW,0); s.along("Side bolt",[[0,-.02],[.07,-.02],[.07,.02],[.05,.035],[0,.035]],SCR,p,(-1,0,0),seg=24,r=.008); s.along("Side bolt socket",disc(.03,.03,.038),BLACK,p,(-1,0,0),seg=6,r=0)

# --- the printing on each plate, and its slots and display windows
VM=3.262; PLATES={"Voices":(0,3.545,0,VM),"Bank":(3.545,7.448,0,VM),"Matrix":(7.448,W,0,VM),"Faders":(0,2.754,VM,L),"Mixer":(2.754,5.276,VM,L),"Sequencer":(5.276,W,VM,L)}
INKS=[]; HOLES={k:[] for k in PLATES}; RES=330
def plate_of(u,v): return next(k for k,(a,b,e,f) in PLATES.items() if a<=u<=b and e<=v<=f)
def ink(*q,w=.012,col=(196,198,200)): INKS.append(("line",[tuple(p) for p in q],w,col))
def text(u,v,t,size=.09,col=(190,192,194)): INKS.append(("text",(u,v),t,size,col))
def slot(u,v0,v1,w=.085):
    m=[[u+w/2*math.cos(a),v1+w/2*math.sin(a)] for a in(math.pi*k/8 for k in range(9))]+[[u+w/2*math.cos(a),v0+w/2*math.sin(a)] for a in(math.pi+math.pi*k/8 for k in range(9))]; HOLES[plate_of(u,v0)].append(m)
def window(u0,v0,u1,v1): HOLES[plate_of(u0,v0)].append([[u0,v0],[u1,v0],[u1,v1],[u0,v1]])

# --- parts
def up(nme,u,v,prof,mat,h=0,**k): return s.lathe(nme,[[a,b+h] for a,b in prof],mat,P(u,v),R,**{"r":.008,"seg":40,**k})
def screw(u,v):
    up("Screw",u,v,[[0,0],[.075,0],[.075,.02],[.055,.045],[0,.045]],SCR,seg=24); t=random.uniform(0,90)
    for a in(t,t+90): x=math.radians(a); s.add("Screw cross",{"shape":"box","dimensions":[r5(.085*S),r5(.018*S),r5(.008*S)]},BLACK,P(u,v,.046),turned(x))
def turned(a):
    """The panel's frame, turned by a around its normal."""
    X=[math.cos(a),0,0]; e=(0,-d[1],-d[2]); X=[math.cos(a)*k+math.sin(a)*q for k,q in zip((1,0,0),e)]; return euler(X,cross(n,X),n)
def jack(u,v,r=1):
    up("Jack",u,v,[[.064,.02],[.064,.1],[.07,.106],[.088,.106],[.094,.098],[.094,.03],[.116,.03],[.116,.058],[.122,.064],[.138,.05],[.148,.03],[.148,0],[.064,0],[.064,.02]],STEEL,r=.004,seg=36); up("Jack black",u,v,disc(.117,.012,.055),BLACK,r=0,seg=28)
def brushed():
    import numpy as np
    y,x=np.mgrid[-1:1:256j,-1:1:256j]; a=np.arctan2(y,x); r=np.hypot(x,y); g=np.random.default_rng(2); q=g.random(90)
    v=.80+.17*np.cos(2*(a+.9))**3+.09*np.cos(5*a+1)+.05*np.interp(r*89,range(90),q); return Image.fromarray(np.repeat((np.clip(v,0,1)*255).astype("uint8")[...,None],3,2))
ALU={"color":"#ffffff","image":pic("brushed.jpg",brushed(),quality=93),"image_mapping":"fit","metallic":1,"roughness":.36}; RIM={"color":"#b9bbbe","metallic":1,"roughness":.3}
def knob(x,y,k="a",f=1,turn=100,dial=True,cap=True,at=None):
    H=.4*f if f>.8 else .36; u,v=at or on(k,x,y,H); r=.172*f
    up("Knob skirt",u,v,[[0,.0],[r*1.12,0],[r*1.12,.035],[r*1.06,.055],[0,.055]],DARK)
    s.ext("Knob",ring(r*1.09,30 if f>.8 else 22,.02),H-.085,RUB,P(u,v,.05),R,bevel=.004)
    s.ext("Knob rim",ring(r*1.02,60,.008),.022,RIM,P(u,v,H-.037),R,bevel=.004); up("Knob cap",u,v,disc(r*.965,H-.03,H),ALU,seg=48,r=.012)
    a=math.radians(turn); q=[u+math.cos(a)*r*.55,v-math.sin(a)*r*.55]; s.add("Knob mark",{"shape":"box","dimensions":[r5(r*.72*S),r5(.018*S),r5(.006*S)]},DARK,P(*q,H+.001),turned(a))
    if dial:
        for i in range(31):
            a=math.radians(-45+i*9); b=(.25 if i%5 else .264)*f; ink((u+.238*f*math.cos(a),v-.238*f*math.sin(a)),(u+b*math.cos(a),v-b*math.sin(a)),w=.011,col=(196,198,200))
        ink(*[(u+.236*f*math.cos(math.radians(a)),v-.236*f*math.sin(math.radians(a))) for a in range(-45,226,9)],w=.007,col=(170,172,174))
        for t,a in(("0",232),("10",-52)): a=math.radians(a); text(u+.3*f*math.cos(a),v-.3*f*math.sin(a),t,.055)
    return u,v
def lamp(k,x,y,col=None,r=.043,power=1.5,at=None):
    u,v=at or on(k,x,y); hot={"color":col,"emission":col,"emission_strength":power} if col else {"color":"#55595c","roughness":.15,"transmission":.4}
    dome=[[r*math.cos(a),r*.55*math.sin(a)+.012] for a in(math.pi/2*i/6 for i in range(7))]
    up("Lamp",u,v,[[0,0],[r,0]]+dome,hot,r=0,seg=24); return u,v
def fader(u,v,small=False,col="#4a453e"):
    B={"color":col,"metallic":.85,"roughness":.38}
    if small: s.box("Small fader stem",[.05,.05,.2],DARK,P(u,v,.06),R,bevel=0); s.box("Small fader",[.12,.12,.15],B,P(u,v,.2),R,bevel=.025); s.box("Small fader tip",[.1,.1,.03],STEEL,P(u,v,.28),R,bevel=.012); return
    s.box("Fader stem",[.055,.1,.2],DARK,P(u,v,.05),R,bevel=0); s.box("Fader cap",[.235,.2,.22],B,P(u,v,.21),R,bevel=.022); s.box("Fader line",[.236,.028,.012],{"color":"#f4f1ea","metallic":.6,"roughness":.2,"emission":"#ffffff","emission_strength":.12},P(u,v,.322),R,bevel=.003)
COL={"r":{"color":"#8f1115","roughness":.45},"y":{"color":"#a98a10","roughness":.45},"b":{"color":"#12388c","roughness":.45}}
def plug(u,v,col):
    jack(u,v); up("Plug",u,v,[[0,.1],[.098,.1],[.102,.13],[.1,.44],[.086,.47],[.086,.49],[.076,.5],[.076,.52],[.083,.53],[.08,.56],[.066,.565],[.066,.585],[.072,.592],[.068,.62],[.055,.625],[.055,.645],[.06,.65],[.054,.68],[0,.69]],COL[col],r=.006,seg=32); return P(u,v,.68)
def cable(col,a,b,mid,r=.043):
    """From plug a to plug b over pixels of the picture: (cut-out, x, y, height above the panel)."""
    M=[]
    for k,x,y,h in mid: q=px(k,x,y); M.append(P(*uv(*q,h),h))
    f=lambda p,h:[i+h*j for i,j in zip(p,n)]
    s.tube("Cable",smooth([f(a,-.05),f(a,.07)]+M+([f(b,.07),f(b,-.05)] if b else []),7),r,COL[col],sides=14)

# --- voices (top left)
for u,v in level([on("a",x,y,.12) for x,y in((155,217),(183,353),(213,494),(241,634),(270,778))],0): jack(u,v)
for y,x,co in((248,286,None),(300,295,TEAL),(354,307,TEAL),(446,327,None),(502,340,None),(555,351,TEAL),(610,363,TEAL),(710,384,None),(768,396,None),(838,413,AMBER)): lamp("a",x,y,co)
HK=.4
for row in(((503,222),(732,245),(958,265),(1178,285)),((555,468),(790,487),(1018,503),(1238,518)),((615,715),(853,732),(1083,747),(1305,760))):
    for (u,v),t in zip(level([on("a",x,y,HK) for x,y in row]),(105,102,99,108)): knob(0,0,turn=t,at=(u,v))
low=level([on("a",x,y) for x,y in((297,940),(595,965),(757,970),(905,975),(1050,982),(1190,985),(1318,985))]); A=[plug(*low[0],"r"),plug(*low[1],"y"),plug(*low[2],"b")]; jack(*low[3]); jack(*low[4]); jack(*low[5]); A2=plug(*low[6],"b")
cable("r",A[0],None,[("a",420,770,.95),("a",540,730,1.05),("a",680,770,1.05),("a",840,900,.95),("a",980,1060,.8),("a",1090,1175,.65),("a",1180,1215,.5),("a",1222,1170,.42),("a",1180,1090,.34),("a",1110,1020,.24),("a",1068,985,.1),("a",1050,982,-.02)])
cable("y",A[1],None,[("a",740,805,.88),("a",840,790,.92),("a",930,815,.85),("a",1040,890,.62),("a",1130,960,.35),("a",1185,985,.1),("a",1190,985,-.02)])
cable("b",A[2],A2,[("a",880,830,.9),("a",960,830,.95),("a",1060,890,.92),("a",1180,985,.82),("a",1290,1085,.7),("a",1380,1150,.62),("a",1425,1145,.62),("a",1430,1050,.7),("a",1424,930,.84)])

# --- bank (top middle)
for (u,v),t in zip(level([on("b",x,y,HK) for x,y in((247,186),(471,206),(685,226),(892,245),(1087,264))]),(112,108,105,102,96)): knob(0,0,turn=t,at=(u,v))
T=level([on("b",x,y) for x,y in((217,400),(343,409),(449,416),(551,424),(653,432),(808,444),(910,451),(1052,462),(1152,469))]); end=on("b",1268,830)[1]
FH=.32; bank={0:(365,727),1:(475,725),2:(590,718),4:(710,500),6:(970,535),7:(1130,583),8:(1220,570)}
def scale(u,v0,v1,left,right,nums=False,steps=12):
    for i in range(steps+1):
        v=v0+(v1-v0)*i/steps; q=1 if i%3==0 else .8; ink((u-left*q,v),(u-.06,v),w=.011); ink((u+.06,v),(u+right*q,v),w=.011)
        if nums and i%3==0: text(u-left-.07,v,str(10-i*10//steps),.075)
for i,(u,v) in enumerate(T):
    slot(u,v,end); scale(u,v+.12,end-.1,.13 if i else .17,.15,i in(0,5))
    if i in bank: x,y=bank[i]; fader(u,on("b",x,y,FH)[1])
    elif i in(3,5):
        x0=(650,870)[i==5]; fader(u,on("b",x0,722,FH)[1])
low=level([on("b",x,y) for x,y in((380,875),(488,882),(597,888),(730,898),(858,905),(993,912),(1130,918))]); B=[plug(u,v,k) for (u,v),k in zip(low,"rrbybry")]
cable("y",B[0],B[6],[("b",560,738,.95),("b",660,725,1.02),("b",800,740,1.02),("b",920,780,.95),("b",1050,828,.86),("b",1140,850,.8),("b",1190,832,.8)])
cable("r",B[1],B[5],[("b",640,765,.84),("b",740,730,.9),("b",860,735,.92),("b",980,765,.88),("b",1070,790,.84)],r=.041)
cable("b",B[2],B[4],[("b",740,768,.8),("b",820,775,.82),("b",900,800,.8)],r=.041)
cable("y",B[3],B[6],[("b",900,782,.8),("b",1000,768,.86),("b",1120,757,.92),("b",1220,765,.88)],r=.041)
lamp("b",1250,908,AMBER,.088,1.1); ink(on("b",935,300),on("b",1080,760))

# --- matrix (top right)
rows=[((124,177),(227,185),(332,193),(434,203),(535,212)),((161,294),(266,298),(370,306),(475,314),(575,324)),((656,555),(762,563)),((702,680),(805,683)),((322,780),(535,787),(640,790),(848,803))]
for row in rows:
    for u,v in level([on("c",x,y,.12) for x,y in row]): jack(u,v)
for x,y in((614,440),(280,657)): jack(*on("c",x,y,.12))
C1=plug(*on("c",635,232),"r"); C2=plug(*on("c",668,342),"b"); C3=plug(*on("c",710,465),"y"); C4=plug(*on("c",418,792),"b"); C5=plug(*on("c",735,806),"r")
s.tube("Cable end",smooth([[a+h*b for a,b in zip(C2,n)] for h in(-.05,.08,.2)],4),.045,COL["b"],sides=14)
cable("r",C1,C5,[("c",830,112,1.02),("c",905,190,1.22),("c",950,300,1.35),("c",968,420,1.35),("c",950,540,1.25),("c",905,640,1.05)])
for x,y0,y1,yk in((200,388,568,468),(405,407,578,470),(485,412,584,473)):
    u,v=on("c",x,y0); e=on("c",x+58,y1)[1]; slot(u,v,e,.07); fader(u,on("c",x+40,yk,.28)[1],True,"#4a3026"); scale(u,v+.05,e-.05,.12,.12,steps=6)
for x,y,co,r in((276,406,AMBER,.05),(306,480,AMBER,.05),(382,667,AMBER,.055)): lamp("c",x,y,co,r,1.4)
u,v=on("c",338,583); s.box("Pill lamp",[.2,.09,.03],{"color":"#8ff0e4","emission":"#5fe8dc","emission_strength":1.3},P(u,v,.01),R,bevel=.014)
knob(535,655,"c",.72,130,False)
for a,q in(((252,143),((448,160),(676,810))),((252,143),((480,830),)),((622,178),((558,174),(638,385),(718,395)))): ink(on("c",*a),*[on("c",*k) for k in q])

# --- faders (bottom left)
T=level([on("d",x,y) for x,y in((165,176),(328,178),(490,181),(646,184),(800,188),(955,190))]); end=on("d",437,650)[1]
for i,((u,v),(x,y)) in enumerate(zip(T,((250,350),(446,473),(592,393),(735,342),(877,296),(1066,432)))): slot(u,v,end); scale(u,v+.13,end-.13,.17,.18,steps=10); fader(u,on("d",x,y,FH)[1])
jack(*on("d",298,773,.12))
for u,v in level([on("d",x,y,.12) for x,y in((1112,750),(1151,893),(1187,1036))],0): jack(u,v)
for x,y,co in((327,952,TEAL),(529,944,None),(735,938,AMBER),(952,932,AMBER)): lamp("d",x,y,co,.048)
u,v=on("d",357,1065,.05); s.box("Lit button",[.45,.44,.08],{"color":TEAL,"emission":TEAL,"emission_strength":.95},P(u,v,.03),R,bevel=.035); s.box("Lit button edge",[.49,.48,.03],DARK,P(u,v,.005),R,bevel=.012)
knob(607,1005,"d",.92,100,False); knob(1042,987,"d",.92,92,False)
u,v=on("d",768,1048,.05); s.box("Black button frame",[.46,.44,.06],RUB,P(u,v,.02),R,bevel=.025); s.box("Black button",[.37,.35,.08],{"color":"#050506","roughness":.05},P(u,v,.045),R,bevel=.035)

# --- displays: rows of lit dots, as hex numbers
def display(nme,q,rows,cols,back,strength):
    a,b=q; (u0,v0),(u1,v1)=a,b; window(u0,v0,u1,v1); k=10; im=Image.new("RGB",(cols*k+2*k,len(rows)*k+2*k),back); dr=ImageDraw.Draw(im); em=Image.new("RGB",im.size,(0,0,0)); de=ImageDraw.Draw(em)
    for j,r in enumerate(rows):
        for i in range(cols):
            if r>>(cols-1-i)&1: b=(k+i*k+1,k+j*k+1,k+i*k+7,k+j*k+7); dr.rectangle(b,fill=(64,236,226)); de.rectangle(b,fill=(64,236,226))
    f=pic(nme.lower().replace(" ","_")+".png",im); g=pic(nme.lower().replace(" ","_")+"_glow.png",em)
    s.box(nme,[u1-u0,v1-v0,.02],{"color":"#ffffff","image":f,"image_mapping":"fit","roughness":.12,"emission":"#ffffff","emission_map":g,"emission_strength":strength},P((u0+u1)/2,(v0+v1)/2,-.05),R,bevel=0)
A0=on("d",393,740); A1=on("d",1032,868)
display("Left display",(A0,(A1[0],A1[1])),[0,0x7000000,0x7f00001ff870000,0x7f80007ff870000,0x7f8007fff8f0000,0x7f800feffbf0000,0x7fc00e01f800000,0x7fc07c01f800000,0x3fcffc01c000000,0x7ffffc018004000,0x7ffff0010004000,0x7fffe0010004000,0],60,(13,14,16),2.2)
BARS=[".##.................................................",".##.................................................",".###.............##......##...##.........###..###...",".###.............##......###..##........#####.####..","..##.............##......########.......##.##.##.##.","..##......##.....##......########.......##.##.##.##.","..###.....##..#..##......##.##.###......##.##.#####.","..######..##..#..##......##..#..##.....###.##..####.","...#####..##.###.###.....##.....##.....######....##.","...#####..##.###.###.....##.....###....######....##."]
A0=on("c",70,1037); A1=on("c",552,1153)
display("Right display",(A0,A1),[0]+[int("".join("1" if k=="#" else "0" for k in r),2) for r in BARS]+[0],52,(70,70,74),1.6)

# --- mixer (bottom middle)
for (u,v),t in zip(level([on("e",x,y,HK) for x,y in((285,143),(550,148),(795,150))]),(110,104,108)): knob(0,0,turn=t,at=(u,v))
knob(617,365,"e",1.08,104); knob(405,468,"e",.72,70,False); knob(842,448,"e",.72,70,False)
for x,y,co in((195,378,AMBER),(312,378,AMBER),(755,378,None),(850,376,AMBER),(208,430,None),(221,481,TEAL),(237,532,TEAL),(866,428,None),(880,476,TEAL),(895,524,TEAL)): lamp("e",x,y,co,.048)
for q in(((240,562),(250,590),(278,590)),((318,552),(330,590),(410,590),(398,552)),((522,504),(534,530),(660,530),(650,500)),((760,540),(772,580),(912,578),(902,545)),((497,516),(518,588))): ink(*[on("e",*k) for k in q],w=.013)
for row in(((279,670),(411,667),(544,664),(673,662),(798,660),(940,655)),((320,807),(450,803)),((355,948),(492,943),(755,933),(878,925))):
    for u,v in level([on("e",x,y,.12) for x,y in row]): jack(u,v)
low=level([on("e",x,y) for x,y in((582,820),(712,818),(840,815),(980,810))]); D=[plug(u,v,k) for (u,v),k in zip(low,"ybyb")]; low=level([on("e",x,y) for x,y in((620,960),(1023,945))]); E1,E2=(plug(u,v,"r") for u,v in low)
cable("y",D[0],D[2],[("e",740,712,.84),("e",840,690,.92),("e",930,668,.95),("e",960,682,.86)],r=.041)
cable("b",D[1],D[3],[("e",850,715,.8),("e",960,690,.86),("e",1060,680,.86),("e",1110,692,.8)],r=.041)
cable("r",E1,E2,[("e",800,755,.92),("e",900,700,1.02),("e",1010,678,1.08),("e",1120,680,1.05),("e",1200,710,.95),("e",1212,755,.86),("e",1180,805,.78)])

# --- sequencer (bottom right)
lvl=level([on("f",x,y) for x,y in((84,109),(97,144),(107,180),(119,215),(131,250),(142,285),(152,321),(164,357),(176,393))],0)
for (u,v),co in zip(lvl,(AMBER,None,None,AMBER,AMBER,AMBER,TEAL,TEAL,TEAL)): lamp("",0,0,co,.046,at=(u,v))
for row in(((248,117),),((770,125),(878,130)),((305,285),(478,287),(597,287),(716,290),(830,290),(941,290))):
    for (u,v),t in zip(level([on("f",x,y,HK) for x,y in row]),(108,104,106,102,107,104)): knob(0,0,turn=t,at=(u,v),dial=True)
for row in(((213,477),(301,475),(385,474),(468,472),(550,471),(632,470),(724,469),(816,469),(904,467),(983,466)),((244,574),)):
    for u,v in level([on("f",x,y,.12) for x,y in row]): jack(u,v)
right=level([on("f",x,y,.12) for x,y in((956,142),(1070,432),(1108,531),(1148,629))]+[on("f",985,240),on("f",1022,330)],0)
for u,v in right[:4]: jack(u,v)
F1,F2=plug(*right[4],"b"),plug(*right[5],"y")
cable("b",C4,F1,[("c",620,658,.98),("c",760,640,1.15),("c",900,655,1.25),("c",1030,725,1.3),("c",1120,830,1.3),("c",1158,950,1.22),("c",1145,1040,1.0)])
cable("y",C3,F2,[("c",935,345,1.0),("c",1050,435,1.2),("c",1140,570,1.35),("c",1215,720,1.42),("c",1245,880,1.42),("c",1240,1010,1.32),("c",1205,1130,1.05)])
for x,y,co in((317,583,TEAL),(407,580,TEAL),(497,577,TEAL),(586,574,TEAL),(673,572,AMBER),(758,570,AMBER),(841,568,AMBER),(923,565,AMBER),(1004,562,AMBER)): lamp("f",x,y,co,.047)
lamp("e",1168,928,AMBER,.088,1.1)
KEY={"color":"#6e7073","roughness":.35}
for i,(u,v) in enumerate(level([on("f",x,y,.08) for x,y in((345,665),(437,660),(527,655),(615,652),(704,649),(789,646),(873,643),(956,639),(1036,636))])):
    m={"color":"#060607","roughness":.16} if i in(0,3) else KEY; s.box("Key frame",[.37,.4,.07],RUB if i in(0,3) else {"color":"#3c3e41","roughness":.4},P(u,v,.025),R,bevel=.02); s.box("Key",[.31,.34,.12],m,P(u,v,.05),R,bevel=.045); up("Key dish",u,v,[[0,.1],[.135,.1],[.135,.118],[.125,.124],[0,.12]],m if i in(0,3) else {"color":"#8b8d90","roughness":.28},r=0,seg=32); text(u,v+.31,str(i+1),.085)
a,b=on("f",330,738),on("f",1092,702); m=on("f",688,721); vv=(a[1]+b[1])/2
for q in(((a[0],vv-.03),(a[0],vv),(m[0]-.02,vv),(m[0]-.02,vv-.03)),((m[0]+.02,vv-.03),(m[0]+.02,vv),(b[0],vv),(b[0],vv-.03))): ink(*q)
ink(on("f",910,152),on("f",1110,670))

# --- screws, then the plates
for nme,(u0,u1,v0,v1) in PLATES.items():
    for u in(u0+.15,u1-.15):
        for v in(v0+.13,v1-.13): screw(u,v)
from PIL import ImageFont
def font(px): 
    for f in("arial.ttf","DejaVuSans.ttf","Helvetica.ttc"):
        try: return ImageFont.truetype(f,px)
        except OSError: pass
    return ImageFont.load_default()
g=.012; s.box("Behind the plates",[W-.06,L-.06,.02],BLACK,P(W/2,L/2,-.075),R,bevel=0)
for nme,(u0,u1,v0,v1) in PLATES.items():
    u0,u1,v0,v1=u0+g,u1-g,v0+g,v1-g; w,h=u1-u0,v1-v0; k=2; im=Image.new("RGB",(int(w*RES*k),int(h*RES*k)),(25,26,28)); dr=ImageDraw.Draw(im); f=lambda p:((p[0]-u0)*RES*k,(p[1]-v0)*RES*k)
    for t in INKS:
        q=t[1] if t[0]=="line" else [t[1]]
        if not(u0-.05<=q[0][0]<=u1+.05 and v0-.05<=q[0][1]<=v1+.05): continue
        if t[0]=="line": dr.line([f(p) for p in q],fill=t[3],width=max(2,int(t[2]*RES*k)),joint="curve")
        else: dr.text(f(t[1]),t[2],fill=t[4],font=font(int(t[3]*RES*k)),anchor="mm")
    im=im.resize((int(w*RES),int(h*RES)),Image.LANCZOS); m={"color":"#ffffff","image":pic(f"plate_{nme.lower()}.png",im),"image_mapping":"fit","roughness":.46,"metallic":.25}
    cu,cv=(u0+u1)/2,(v0+v1)/2; fl=lambda q:[[a-cu,-(b-cv)] for a,b in q][::-1]
    s.ext(f"{nme} plate",[[-w/2,-h/2],[w/2,-h/2],[w/2,h/2],[-w/2,h/2]],.05,m,P(cu,cv,-.05),R,bevel=.006,holes=[fl(q) for q in HOLES[nme]] or None)

# --- desk and wall
s.box("Desk",[60,26,.4],DESK,(8,YW-12.95,-.2),bevel=0)
def seam(*q,gap=.05):
    m=[c.at(x,y,YW,1) for x,y in q]; m=[[p[0],p[2]] for p in m]; a=sum(p[0]*r[1]-r[0]*p[1] for p,r in zip(m,m[1:]+m[:1])); m=m if a>0 else m[::-1]; o=[]
    for i,b in enumerate(m):
        a,e=m[i-1],m[(i+1)%len(m)]; u=norm([b[0]-a[0],b[1]-a[1]]); v=norm([e[0]-b[0],e[1]-b[1]]); t=[u[1]+v[1],-u[0]-v[0]]; k=-gap*2/(t[0]**2+t[1]**2); o.append([b[0]+t[0]*k,b[1]+t[1]*k])
    s.ext("Wall panel",o,.3,{"color":"#222325","roughness":.6},(0,YW+.3,0),(90,0,0),bevel=.03)
s.box("Wall",[80,.2,30],BLACK,(8,YW+.32,8),bevel=0)
seam((-160,-160),(258,-160),(258,297),(-160,279)); seam((-160,279),(258,297),(258,900),(-160,900)); seam((258,-160),(551,-160),(712,95),(762,103),(900,500),(258,480)); seam((551,-160),(1030,-160),(1036,137),(712,95)); seam((1030,-160),(1360,-160),(1360,183),(1036,137)); seam((762,103),(1036,137),(1360,183),(1360,505),(900,500)); seam((258,480),(900,500),(1360,505),(1360,900),(258,900))
s.env={"sky":"studio","ambient":.09,"background":"#1a1b1d","show_sky":False,"sun_strength":0}
s.camera(c.pos,c.t,c.lens)
s.light("Key",(-7,-9,14),(4,0,3),66,5,5,"#fff6ec"); s.light("Side",(-14,-8,5),(-1,1,3),34,3,7,"#ffe9d6"); s.light("Right",(18,-7,9),(8,0,3),26,5,7,"#fffaf4"); s.light("Wall wash",(-6,3,13),(2,YW,6),6,5,5,"#ffffff")
for (u,v),k,p in(((.5,.72),TEAL,.09),((.5,1.6),TEAL,.09),((.62,2.55),AMBER,.09),((5.55,3.75),AMBER,.06),((5.62,4.5),TEAL,.06),((2.98,4.35),TEAL,.06)): s.light("Glow",P(u,v,.3),P(u+1,v,.1),p,.1,color=k); s.o[f"Glow {k} {u}"]=s.o.pop("Glow")   # the lamps' light on the knobs beside them
if __name__=="__main__": a=sys.argv[1:]; s.run("synth",*(int(v) for v in a if v!="gpu"),device="gpu" if "gpu" in a else None)
