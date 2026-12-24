"""A wood stove of our own design, built from the inside out: a small round tiled stove (kakelugn) for one room.
python stove.py [view] [width height samples seconds]     view: room, side, front, exploded; or sheet for the numbers
The smoke climbs through a stone core, falls down two side channels and leaves through the middle, as in the old tiled stoves.
Every size is in mm. It is a design study: nothing here has been tested or approved as a stove."""
import sys; from kit import *
from kit import cross,norm
VIEW=sys.argv[1] if len(sys.argv)>1 and not sys.argv[1].isdigit() else "room"
M=.01   # mm to kit units
WHITE={"color":"#e9e4d6","roughness":.13}; IRON={"color":"#1d1d1e","metallic":.35,"roughness":.55}; STEEL={"color":"#4b4d50","metallic":.8,"roughness":.42}
SHEET={"color":"#7d8084","metallic":.85,"roughness":.38}; BRASS={"color":"#c79a4e","metallic":1,"roughness":.24}; WALNUT={"color":"#5b3a24","roughness":.45}
VERM={"color":"#c9ae83","roughness":.95}; VERM_HOT={"color":"#b89a70","roughness":.95}; ROPE={"color":"#57544e","roughness":1}
STONE={"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":14,"detail":6},"r":{"type":"color_ramp","fac":"n","stops":[[.3,"#5d666a"],[.5,"#79837f"],[.72,"#a3aaa2"]]}},"output":{"base_color":"r","roughness":.55}}}
GLASS={"color":"#ffffff","transmission":1,"roughness":0,"ior":1.45}
BARK={"graph":{"coordinates":"object","nodes":{"m":{"type":"mapping","scale":[25,25,110]},"n":{"type":"noise","vector":"m","scale":1,"detail":4},"r":{"type":"color_ramp","fac":"n","stops":[[.33,"#2a211b"],[.41,"#cfc6b6"],[.7,"#ebe6da"]]}},"output":{"base_color":"r","roughness":.85}}}
WOOD={"color":"#cfa771","roughness":.8}; CHAR={"graph":{"coordinates":"object","nodes":{"n":{"type":"noise","scale":30,"detail":4},"r":{"type":"color_ramp","fac":"n","stops":[[.35,"#0b0908"],[.62,"#2b2320"],[.75,"#6b625b"]]},"q":{"type":"noise","scale":55,"detail":3},"g":{"type":"color_ramp","fac":"q","stops":[[0,"#1a0200"],[.475,"#1c0200"],[.5,"#ff4a0c"],[.525,"#1c0200"],[1,"#0a0100"]]}},"output":{"base_color":"r","roughness":.95,"emission":"g","emission_strength":1.1,"bump":"n","bump_depth":.004}}}
EMBER={"color":"#401006","emission":"#ff4a0c","emission_strength":7}
RHO={"tile":2100,"iron":7200,"steel":7850,"verm":750,"stone":2980,"glass":2550,"brass":8500,"rope":300,"wood":600}   # kg/m3
s=Scene(); parts=[]   # name, group, kind of matter, volume (m3), bounds
def polar(r,a): t=math.radians(a); return [r*math.sin(t),-r*math.cos(t)]   # angles are from the front, to the right
def arc(r,a,b,step=3): n=max(2,math.ceil(abs(b-a)/step)); return [polar(r,a+(b-a)*k/n) for k in range(n+1)]
def sector(r0,r1,a,b,step=3): return arc(r1,a,b,step)+arc(r0,b,a,step)
def circle(r,n=96,x=0,y=0): return [[x+r*math.cos(2*math.pi*k/n),y+r*math.sin(2*math.pi*k/n)] for k in range(n)]
def area(p): return abs(sum(a[0]*b[1]-b[0]*a[1] for a,b in zip(p,p[1:]+p[:1])))/2
# the views: what is cut away, and where the groups go when taken apart
CUT={"side":0,"front":1}.get(VIEW)
LIFT={"room":{}}.get(VIEW,{})
if VIEW=="exploded":
    LIFT={"hearth":(0,0,-330),"base":(0,0,-250),"logs":(820,0,-250),"valve":(0,0,-150),"drawer":(820,0,20),"grate":(0,0,60),"body":(0,0,150),"lining":(0,0,740),"baffle":(0,0,960),"deflector":(0,0,1080),"roof":(0,0,1170),"stone":(0,0,1270),"cap":(0,0,1500),"flue":(0,0,1620),"crown":(0,0,1780),
          "door":(-250,-560,150),"tiles":(820,0,150),"uppertiles":(820,0,420),"hoops":(820,0,150)}
def mod(b):
    """The cut for a part with these bounds: None when all of it is cut away."""
    if CUT is None: return {}
    lo,hi=b[CUT]   # the side section takes x>0 away, the front section y<0
    if CUT==0: gone,kept=lo>=-.5,hi<=.5
    else: gone,kept=hi<=.5,lo>=-.5
    return None if gone else {} if kept else {"modifiers":[{"type":"boolean","object":"Cutter"}]}
def reg(n,g,mt,vol,b,cut=True):
    parts.append((n,g,mt,vol*1e-9)); m=mod(b) if cut else {}
    if m is None: return None,None
    d=LIFT.get(g,(0,0,0)); return m,d
def plate(n,g,mt,p,z0,z1,mat,holes=None,bevel=.6,cut=True):
    """An outline (mm, seen from above) from height z0 to z1."""
    vol=(area(p)-sum(area(h) for h in holes or []))*(z1-z0); xs=[q[0] for q in p]; ys=[q[1] for q in p]
    m,d=reg(n,g,mt,vol,((min(xs),max(xs)),(min(ys),max(ys))),cut)
    if m is None: return
    s.ext(n,[[a*M,b*M] for a,b in p],(z1-z0)*M,mat,(d[0]*M,d[1]*M,(z0+d[2])*M),bevel=bevel*M,holes=[[[a*M,b*M] for a,b in h] for h in holes] if holes else None,**m)
def turned(n,g,mt,p,mat,x=0,y=0,r=1,seg=128,cut=True):
    q=p+p[:1]; vol=abs(sum((a[0]*b[1]-b[0]*a[1])*(a[0]+b[0]) for a,b in zip(q,q[1:])))*math.pi/3; R=max(a for a,_ in p)
    m,d=reg(n,g,mt,vol,((x-R,x+R),(y-R,y+R)),cut)
    if m is None: return
    s.lathe(n,[[a*M,b*M] for a,b in (p+p[:1] if min(a for a,_ in p)>0 else p)],mat,((x+d[0])*M,(y+d[1])*M,d[2]*M),r=r*M,seg=seg,**m)
def tube(n,g,mt,pts,rad,mat,closed=False,sides=16,smooth=False,cut=True):
    L=sum(math.dist(a,b) for a,b in zip(pts,pts[1:])); xs=[p[0] for p in pts]; ys=[p[1] for p in pts]
    m,d=reg(n,g,mt,L*math.pi*rad*rad,((min(xs)-rad,max(xs)+rad),(min(ys)-rad,max(ys)+rad)),cut)
    if m is None: return
    s.tube(n,[[(a+e)*M for a,e in zip(p,d)] for p in pts],rad*M,mat,sides=sides,smooth=smooth,closed=closed,**m)
ringp=lambda r0,r1,z0,z1:[[r0,z0],[r1,z0],[r1,z1],[r0,z1]]
if CUT is not None: s.box("Cutter",[60,60,60] ,{"color":"#888888"},(30,0,20) if CUT==0 else (0,-30,20),bevel=0,visible=False)

# 1 base: wood store and the air pipe from outdoors
plate("Hearth slab","hearth","stone",[[-430,-570],[430,-570],[430,370],[-430,370]],-15,0,{"color":"#2e3234","roughness":.5},bevel=3)
turned("Foot ring","base","steel",ringp(205,235,0,25),IRON)
plate("Base floor","base","steel",circle(262),25,31,IRON,[circle(41,48,0,150)])
plate("Wood store wall","base","steel",sector(259,262,52,308),31,300,IRON)
for a in(-52,52): plate("Wood store edge","base","steel",sector(247,263,a-1,a+1),31.5,299.5,IRON,bevel=1)
plate("Wood store back","base","steel",[[-236,100],[236,100],[236,102],[-236,102]],31,300,STEEL,bevel=.3)
plate("Base top","base","steel",circle(262),300,304,IRON,[circle(37,48,0,150)])
turned("Outdoor air pipe","base","steel",ringp(37,40,.5,299.5),SHEET,0,150,r=.5,seg=64)
for a in range(0,360,15):
    if a%360: x,y=polar(248,a); turned("Base spacer","base","steel",[[0,304],[4,304],[4,330],[0,330]],IRON,x,y,seg=16)
# 2 air box: one lever turns one plate over three ports
P1=lambda t:[sector(28,72,t+k*120-32,t+k*120+32) for k in range(3)]
WASH=lambda e=0:[sector(200,214,q*69.5-3.5-e,q*69.5+3.5+e) for q in(-1,1)]; BACK=lambda e=0:[sector(208,214,155-e,205+e)]
turned("Air box wall","valve","steel",ringp(218,221,304,334),STEEL)
plate("Air valve plate","valve","steel",circle(217),329.5,333,SHEET,P1(22)+WASH(.5)+BACK(1),bevel=.3)
plate("Air box cover","valve","steel",circle(221),334,337,STEEL,P1(0)+WASH()+BACK(),bevel=.3)
tube("Air lever","valve","steel",[[0,-90,323],[0,-284,317]],4,STEEL,cut=CUT==1)
if CUT!=1: s.ball("Air knob",.11,BRASS,(0+LIFT.get("valve",(0,0,0))[0]*M,-2.9,3.165+LIFT.get("valve",(0,0,0))[2]*M),seg=32)
# 3 ash drawer
plate("Lower band","base","steel",sector(259,262,39,321),330,384,IRON)
D=arc(214,-38,38)+[[132,120],[-132,120]]; Di=arc(211,-37,37)+[[129,117],[-129,117]]
plate("Ash drawer","drawer","steel",D,341,376,STEEL,[Di],bevel=.4); plate("Ash drawer floor","drawer","steel",D,339,341,STEEL,bevel=.3)
plate("Ash drawer seal","drawer","rope",sector(215,219,-38,38),341,376,ROPE); plate("Ash drawer front","drawer","steel",sector(257,262,-38,38),332,383,IRON,bevel=1.2); plate("Ash drawer pull","drawer","brass",sector(262,276,-8,8),371,377,BRASS,bevel=2)
plate("Second air duct","body","steel",sector(204,206,152,208),337,382,STEEL,bevel=.3)
# 4 firebox: steel body, grate, vermiculite
plate("Firebox body","body","steel",sector(221,225,62,298),337,860,STEEL)
for q in(-1,1): plate("Firebox lower side","body","steel",sector(221,225,min(q*39.5,q*61.5),max(q*39.5,q*61.5)),337,382,STEEL)
plate("Firebox sill","body","steel",sector(214,225,-61.5,61.5),388,404,STEEL); plate("Firebox lintel","body","steel",sector(221,225,-61.5,61.5),806,860,STEEL)
plate("Firebox floor","body","iron",circle(220),382,388,IRON,[circle(76)]+WASH()+BACK())
slots=[]
for k in range(-5,6): h=math.sqrt(70**2-(k*12+3)**2)-4 if abs(k)<5 else 28; slots.append([[k*12-3.5,-h],[k*12+3.5,-h],[k*12+3.5,h],[k*12-3.5,h]])
plate("Cast grate","grate","iron",circle(82),388,397,IRON,slots,bevel=1)
plate("Lining floor","grate","verm",circle(192),388.5,413,VERM,[circle(85)],bevel=1.5)
for q in(-1,1):
    for a,b in((76,112.5),(113,150.5)): plate("Lining side","lining","verm",sector(193,220,min(q*a,q*b),max(q*a,q*b)),389,750,VERM,bevel=1.5)
    plate("Air wash duct","body","steel",sector(195,220,min(q*64,q*75),max(q*64,q*75)),389,800,STEEL,[sector(197.5,217.5,min(q*65,q*74),max(q*65,q*74))],bevel=.4)
JZ=(620,690); z=389; NJ=12; JW=8; JH=8   # two rows of jets through the back lining
for jz in JZ+(None,):
    plate("Back lining","lining","verm",sector(193,206.5,151,209),z,jz or 750,VERM_HOT,bevel=.3)
    if jz is None: break
    e=math.degrees(JW/2/193); c=[154+k*(52/(NJ-1)) for k in range(NJ)]; ed=[151]+[v for q in c for v in(q-e,q+e)]+[209]
    for k in range(0,len(ed),2): plate("Back lining jet row","lining","verm",sector(193,206.5,ed[k],ed[k+1],1),jz,jz+JH,VERM_HOT,bevel=0)
    z=jz+JH
plate("Air wash header top","body","steel",sector(195,220,-75,75),829,832,STEEL,bevel=.3); plate("Air wash header wall","body","steel",sector(195,198,-63.5,63.5),803,829,STEEL,bevel=.3); plate("Air wash lip","body","steel",sector(195,212,-63.5,63.5),800,803,STEEL,bevel=.3)
# 5 baffle and deflector: the flame path is folded twice before the roof
f=math.degrees(math.acos(115/193)); plate("Baffle","baffle","verm",arc(218,77,283)+arc(193,283,360-f)+arc(193,f,77),750.5,775,VERM,bevel=2)
f=math.degrees(math.acos(-105/192)); plate("Deflector","deflector","steel",arc(192,-f,f),816,820,STEEL)
for x,y in((-150,60),(150,60),(-130,-80),(130,-80)): turned("Deflector stud","deflector","steel",[[0,775.5],[6,775.5],[6,816],[0,816]],STEEL,x,y,seg=24)
RISE=sector(97,183,142,218); SIDE=[sector(97,183,50,120),sector(97,183,-120,-50)]
plate("Firebox roof","roof","steel",circle(225),860,865,STEEL,[RISE])
plate("Riser sleeve","roof","steel",sector(93,187,140,220),865,903,SHEET,[RISE],bevel=.3)
# 6 the stone core: up at the back, down at both sides, up in the middle
for a in(25,155,205,335): x,y=polar(203,a); turned("Core foot","roof","steel",[[0,865],[8,865],[8,903],[0,903]],STEEL,x,y,seg=24)
for k in range(3): plate("Core stone","stone","stone",circle(217),903.5+60*k,963+60*k,STONE,[circle(65,64),RISE]+SIDE,bevel=1.5)
turned("Core jacket","roof","steel",ringp(221,225,865.5,1121),STEEL)
plate("Cap plate","cap","steel",circle(225),1121.5,1126,STEEL,[circle(79,64),circle(32,48,-150,0),circle(32,48,150,0)])
for q in(-1,1): turned("Sweeping lid","cap","steel",[[0,1126],[40,1126],[40,1129],[0,1129]],SHEET,q*150,0,seg=48)
# 7 flue collar with the starting damper: a window straight from the top chamber to the flue
plate("Flue collar window","flue","steel",sector(72,75,31,329),1083.5,1121,STEEL,bevel=.3); turned("Flue collar","flue","steel",ringp(72,75,1121,1230),STEEL,r=.5,seg=96)
plate("Starting damper","flue","brass",sector(75.6,78,-40,40),1085,1120,BRASS,bevel=.3); tube("Damper pin","flue","steel",[[0,-77,1100],[0,-84,1110],[0,-84,1176]],2.5,STEEL,cut=CUT==1)
d=LIFT.get("flue",(0,0,0))
if CUT!=1: s.ball("Damper knob",.08,BRASS,(0,-.84,11.8+d[2]*M),seg=24)
turned("Flue pipe","flue","steel",ringp(75.8,77.8,1165,1230 if VIEW=="exploded" else 1600 if CUT is not None else 2600),IRON,r=.5,seg=96)
# 8 the crown
plate("Hot air grille","crown","iron",circle(249),1132,1138,IRON,[circle(219)]+[sector(225,246,a-3.4,a+3.4) for a in range(0,360,9)],bevel=.6)
turned("Hot plate seal","crown","rope",ringp(206,212,1126,1130),ROPE); plate("Hot plate","crown","stone",circle(217),1130,1160,STONE,[circle(92,64)],bevel=4)
turned("Cornice","crown","tile",[[250,1106],[268,1106],[271,1112],[269,1118],[274,1123],[284,1131],[287,1139],[284,1146],[250,1146]],WHITE,r=2.5)
# 9 the tiles: reeded, hung on hoops, with an air gap behind
def reeds(a,b,n=4,k=8):
    o=[]
    for i in range(n*k+1): f=i/k; o.append(polar(261+6.5*abs(math.sin(math.pi*f))**.7,a+(b-a)*i/(n*k)))
    return o+arc(250,b,a)
def tiles(g,z0,z1,a0,n):
    for k in range(n): a=a0+22.5*k+.12; plate("Tile",g,"tile",reeds(a,a+22.26),z0,z1,WHITE,bevel=.9)
for k in range(3): tiles("tiles",386+151.5*k,536+151.5*k,67.5,10)
for k in range(2): tiles("uppertiles",841.5+132*k,972+132*k,67.5,16)
for z in(455,610,765): plate("Tile hoop","hoops","steel",sector(245,249.5,68,292),z,z+20,SHEET)
for z in(900,1030): turned("Tile hoop","uppertiles","steel",ringp(245,249.5,z,z+20),SHEET)
# 10 the door: curved glass between two frames
for n,r0,r1,m in(("Door frame",241,263,IRON),("Glass clamp",229.5,235,IRON)):
    b=2 if r0>240 else .5
    plate(n+" foot","door","iron",sector(r0,r1,-66.5,66.5),396,436,m,bevel=b); plate(n+" head","door","iron",sector(r0,r1,-66.5,66.5),766,838,m,bevel=b)
    for q in(-1,1): plate(n+" side","door","iron",sector(r0,r1,min(q*60.5,q*66.5),max(q*60.5,q*66.5)),436.2,765.8,m,bevel=b)
plate("Door glass","door","glass",sector(236,240,-62.5,62.5,2),424,778,GLASS,bevel=.4)
rope=[polar(227.2,a)+[399] for a in range(-64,65,4)]+[polar(227.2,a)+[826] for a in range(64,-65,-4)]; tube("Door seal","door","rope",rope,2.1,ROPE,closed=True,cut=True)
for z in(440,745): x,y=polar(270,67); turned("Hinge","door","iron",[[0,z],[7,z],[7,z+46],[0,z+46]],IRON,x,y,seg=32)
x,y=polar(296,-61); turned("Door handle","door","wood",[[0,540],[8,540],[10.5,570],[11,630],[10.5,690],[8,720],[0,720]],WALNUT,x,y,seg=40,r=3)
for z in(532,720): turned("Handle ferrule","door","brass",[[0,z],[9.5,z],[9.5,z+8],[0,z+8]],BRASS,x,y,seg=40)
for z in(536,724): a=polar(262,-61); tube("Handle arm","door","brass",[[*a,z],[x,y,z]],4.5,BRASS)
# birch in the store and on the fire
import random; rnd=random.Random(4)
def log(n,g,at,d,r,L,mat,end,split=None,turn=0,cut=False):
    """A log along d; split keeps that many degrees of it."""
    o=LIFT.get(g,(0,0,0)); d=norm(d); fr=frame(d,(math.cos(turn),.1,math.sin(turn))); p=[(a+b)*M for a,b in zip(at,o)]
    c=[] if not split else [[0,0]]; A=split or 360; k=24; out=c+[[r*M*(1+.03*math.sin(3*t+turn))*math.cos(t),r*M*(1+.03*math.sin(3*t+turn))*math.sin(t)] for t in[math.radians(A*i/k) for i in range(k+(1 if split else 0))]]
    inn=[[a*.93,b*.93] for a,b in out]
    s.ext(n+" bark",out,(L-4)*M,mat,[a+2*M*b for a,b in zip(p,d)],fr,bevel=.01); s.ext(n+" wood",[[a+(.03*r*M if split else 0),b+(.03*r*M if split else 0)] for a,b in inn],L*M,end,p,fr,bevel=.01)
    if split: s.ext(n+" face",[[-.006,-.006],[r*.96*M,-.006],[r*.96*M*math.cos(math.radians(A)),r*.96*M*math.sin(math.radians(A))]],(L-3)*M,end,[a+1.5*M*b for a,b in zip(p,d)],fr,bevel=0)
if CUT!=1:
    for x,z,r in((-150,72,40),(-66,74,42),(22,72,40),(106,76,44),(-107,143,38),(-22,146,41),(66,153,42),(150,146,36),(-62,214,38),(22,224,40),(106,223,37),(-140,206,33),(174,206,28)):
        y0=-215+rnd.uniform(-14,10) if abs(x)<120 else -170
        if CUT==0 and x+r>0: continue
        log("Store log","logs",(x,y0,z),(0,1,0),r,290 if abs(x)<120 else 240,BARK,WOOD,turn=rnd.uniform(0,6))
if VIEW not in("exploded","check"):
    B=413
    log("Fire log","fire",(-150,25,B+36),(1,.12,0),36,300,CHAR,CHAR,turn=1); log("Fire log","fire",(-145,-70,B+34),(1,-.06,0),34,290,CHAR,CHAR,turn=2); log("Fire log","fire",(-125,-60,B+92),(1,.36,.05),32,270,CHAR,CHAR,turn=3)
    for _ in range(150):
        t=rnd.uniform(0,6.28); q=130*math.sqrt(rnd.random()); e=dict(EMBER); e["emission_strength"]=rnd.choice((.4,1.5,4,8)); s.ball("Ember",rnd.uniform(.05,.13),e,(q*math.cos(t)*M,(q*math.sin(t)-20)*M,(B+rnd.uniform(1,9))*M),(rnd.uniform(0,90),rnd.uniform(0,90),0),seg=8,scale=(1,.7,.55))
    import fire; fire.make()
    def flames(k,across,depth,z,w,h,glow):   # a see-through picture of flames standing across the view
        f=(OUT/f"fire/flame{k}.png").as_posix(); at=(depth,across,z+h/2) if VIEW=="side" else (across,depth,z+h/2)
        s.add("Flames",{"shape":"plane","size":.1},{"image":f,"image_mapping":"uv","color":"#000000","emission":"#ffffff","emission_map":f,"emission_strength":glow,"alpha_mode":"blend","roughness":1},[v*M for v in at],(90,0,90 if VIEW=="side" else 0),scale=[w/100,h/100,1])
    if VIEW=="side": F=((1,-10,-95,B+8,250,300,3),(0,-25,-50,B+30,270,390,3.8),(2,-30,-8,B+40,250,360,3.8))
    else: F=((4,5,62,B+15,300,330,3),(0,-5,20,B+45,310,400,3.8),(2,5,-22,B+50,290,380,3.8),(1,0,-66,B+62,270,250,3),(3,10,-112,B+4,260,150,2.6))
    for a in F: flames(*a)
    if VIEW!="room": s.light("Fire light",(0,-1.3,6.6),(0,-9,5),7,0,color="#ff8a3a",kind="point")
sheet=lambda:[(g,mt,sum(v*RHO[mt] for n,g2,m2,v in parts if g2==g and m2==mt)) for g,mt in dict.fromkeys((g,m) for _,g,m,_ in parts)]
if __name__=="__main__":
    a=[int(v) for v in sys.argv[1:] if v.isdigit()]
    if VIEW=="sheet":
        t={}
        for g,mt,kg in sheet(): print(f"{g:11}{mt:7}{kg:7.1f} kg"); t[mt]=t.get(mt,0)+(kg if g not in("hearth",) else 0)
        print({k:round(v,1) for k,v in t.items()},"total",round(sum(t.values())),"kg, stone core",round(sum(v for g,m,v in sheet() if g=="stone"),1)); sys.exit()
    from stove_views import dress; dress(s,VIEW); s.run("stove_"+VIEW,*a,quick=False)
