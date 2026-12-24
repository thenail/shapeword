"""What is inside our car: battery, drive unit, crash structure, suspension, steering, brakes, cooling, high-voltage parts and cabin.
A design study with our own shapes and sizes, in mm like car.py; the car drives towards -x and its left side is -y.
python car_inside.py [whole side platform apart] [width height samples seconds]"""
import json,math,subprocess,sys
import numpy as np
from scipy.interpolate import CubicSpline
import car
from car import *
CASE={"color":"#b4b9bd","metallic":1,"roughness":.38}; CAST={"color":"#8f969b","metallic":1,"roughness":.5}; FRAME={"color":"#c9ced2","metallic":.6,"roughness":.42}; HARD={"color":"#4f7f96","metallic":.4,"roughness":.42}; CRUSH={"color":"#c9a53a","metallic":.4,"roughness":.45}
CELL={"color":"#c3cdb4","roughness":.42}; COPPER={"color":"#c9743f","metallic":1,"roughness":.3}; HV={"color":"#f07a12","roughness":.5}; COLD={"color":"#2f86d6","roughness":.4}; HOT={"color":"#d8402a","roughness":.4}; GAS={"color":"#35a56b","roughness":.4}; BLACK={"color":"#1d1f21","roughness":.6}; LAM={"color":"#6d7276","metallic":1,"roughness":.45}; SPRING={"color":"#2f6f4f","roughness":.4}; MAG={"color":"#2b2d33","metallic":.8,"roughness":.3}; TRIM={"color":"#a9a08f","roughness":.9}
B0,B1=-868,888                       # the battery along the car
OUTP=np.array([1400.,374.]); MID=OUTP+(-90,61); MOT=MID+(-88,-27)      # shafts of the drive unit, seen from the side
GEARS=dict(z1=23,z2=69,m1=2.,z3=21,z4=66,m2=2.5); RATIO=GEARS["z2"]/GEARS["z1"]*GEARS["z4"]/GEARS["z3"]
CELLS=120; KWH=CELLS*3.2*157/1000
def bar(n,pts,w,h,mat,up=(0,0,1),r=.28):
    """A pressed or extruded beam along points: w across, h along `up`."""
    P=np.array(pts,float); t=np.gradient(P,axis=0); t/=np.linalg.norm(t,axis=1,keepdims=True); u=np.array(up,float)-t*(t@np.array(up,float))[:,None]; u/=np.linalg.norm(u,axis=1,keepdims=True); s=np.cross(t,u); c=min(w,h)*r
    ring=[(-w/2,-h/2+c),(-w/2+c,-h/2),(w/2-c,-h/2),(w/2,-h/2+c),(w/2,h/2-c),(w/2-c,h/2),(-w/2+c,h/2),(-w/2,h/2-c)]; Q=np.stack([P+s*a+u*b for a,b in ring],1); mesh(n,shaded(Q),{"smooth_angle":30,**mat})
def curve(pts,n=40):
    P=np.array(pts,float); d=np.concatenate([[0],np.cumsum(np.linalg.norm(np.diff(P,axis=0),axis=1))]); return CubicSpline(d,P)(np.linspace(0,d[-1],n))
def pipe(n,pts,r,mat):
    """A hose or cable: straight runs with rounded bends."""
    Q=[np.array(pts[0],float)]
    for a,b,c in zip(pts,pts[1:],pts[2:]):
        a,b,c=(np.array(v,float) for v in(a,b,c)); la,lc=np.linalg.norm(a-b),np.linalg.norm(c-b); d=min(max(3.2*r,28),la*.45,lc*.45); s,e=b+(a-b)*d/la,b+(c-b)*d/lc; Q+=[(1-k)**2*s+2*k*(1-k)*b+k*k*e for k in np.linspace(0,1,7)]
    tube(n,Q+[np.array(pts[-1],float)],r,mat)
def rod(n,a,b,r,mat,eye=0):
    """A link between two rubber bushes."""
    tube(n,[a,b],r,mat,False)
    for k,p in enumerate((a,b)):
        if eye: ball(f"{n} bush {k+1}",eye,BLACK,p)
def ball(n,r,mat,at): add(n,{"shape":"uv_sphere","radius":r/1000,"segments":32,"rings":16},mat,at)
def aim(d): d=np.array(d,float); d/=np.linalg.norm(d); return (0,math.degrees(math.acos(d[2])),math.degrees(math.atan2(d[1],d[0])))
def rod_turned(n,p,mat,a,b,seg=48): add(n,{"lathe":[mm(u,v) for u,v in p],"segments":seg},{"smooth_angle":38,**mat},a,aim(np.array(b,float)-np.array(a,float)))
def helix(n,a,b,R,r,turns,mat):
    a,b=np.array(a,float),np.array(b,float); d=b-a; l=np.linalg.norm(d); d/=l; u=np.cross(d,(1,0,0)); u/=np.linalg.norm(u); v=np.cross(d,u); k=np.linspace(0,1,int(turns*18)); s=np.clip((k*turns-.8)/(turns-1.6),0,1); f=2*math.pi*turns*k
    tube(n,a+d*(l*s)[:,None]+(u*np.cos(f)[:,None]+v*np.sin(f)[:,None])*R,r,mat)
def gear(n,teeth,m,w,y,c,mat,hole=0,phase=0.):
    r=teeth*m/2; p=[]
    for i in range(teeth):
        for f,q in((-.30,r-1.2*m),(-.14,r+m*.95),(.14,r+m*.95),(.30,r-1.2*m)): a=2*math.pi*(i+f+phase)/teeth; p.append([round(q*math.cos(a)/1000,6),round(q*math.sin(a)/1000,6)])
    k={"holes":[[[round(hole*math.cos(a)/1000,6),round(hole*math.sin(a)/1000,6)] for a in np.linspace(0,2*math.pi,49)[:-1]]]} if hole else {}
    add(n,{"extrusion":p,"height":w/1000,"bevel":.0006,**k},{"smooth_angle":25,**mat},(c[0],y,c[1]),(90,0,0))
def battery(lid=True):
    L=B1-B0; xm=(B0+B1)/2
    box("Battery tray",(L,1212,4),CASE,(xm,0,234),b=1); box("Cooling plate",(L-44,1160,6),{"color":"#7fb0d8","metallic":.8,"roughness":.35},(xm,0,239.5),b=1)
    for q in(-1,1): bar(f"Battery side frame {q}",[(B0,q*617,285),(B1,q*617,285)],26,98,CASE); bar(f"Battery end frame {q}",[(xm+q*(L/2-10),-603,285),(xm+q*(L/2-10),603,285)],20,98,CASE)
    pitch=55.4; gap=15; x=B0+24; n=0; X=[]
    for g in range(3):
        for k in range(10): X.append(x+pitch/2); x+=pitch
        if g<2: bar(f"Battery cross wall {g+1}",[(x+gap/2-1,-603,285),(x+gap/2-1,603,285)],12,96,CASE); x+=gap
    for c in range(4):
        y=(c-1.5)*290
        for i,u in enumerate(X):
            n+=1; box(f"Cell {n}",(54.2,280,83),CELL,(u,y,285),b=2)
            for q in(-1,1): box(f"Terminal {n} {q}",(24,34,2.6),COPPER if q*(-1)**i>0 else CASE,(u,y+q*98,327.6),b=.6)
        for i in range(len(X)-1):
            if i%10<9: q=1 if i%2==0 else -1; box(f"Busbar {c}{i}",(66,24,2),COPPER,((X[i]+X[i+1])/2,y+q*98,330),b=.5)
    if lid: box("Battery lid",(L,1256,3),CASE,(xm,0,336.5),b=1)
def structure(sides=(1,-1)):
    for q in sides:
        s="right" if q>0 else "left"
        for k,(z,h) in enumerate(((258,56),(316,56))): bar(f"Sill {s} {k+1}",[(-948,q*776,z),(958,q*776,z)],150,h,HARD,r=.12)
        for k,y in enumerate((736,776,816)): box(f"Sill web {s} {k+1}",(1890,4,104),HARD,(5,q*y,287),b=1)
        bar(f"Front rail {s}",[(-1905,q*452,500),(-1500,q*452,492),(-1230,q*470,470),(-1080,q*560,380),(-950,q*690,310)],78,112,HARD); bar(f"Crash box {s}",[(-2080,q*452,502),(-1908,q*452,500)],92,118,CRUSH)
        for k in range(4): x=-2050+k*40; bar(f"Crash fold {s} {k+1}",[(x-4,q*452,502),(x+4,q*452,502)],99,125,CRUSH)
        bar(f"Upper rail {s}",curve([(-1960,q*660,640),(-1700,q*700,800),(-1395,q*715,868),(-1120,q*742,900),(-985,q*752,905)]),44,56,FRAME)
        Yi=lambda x,z:float(Y(np.array(float(x)),np.array(float(z))))
        bar(f"Windscreen pillar {s}",curve([(-985,q*760,880),(-840,q*745,1050),(-640,q*690,1215),(-420,q*632,1352),(-190,q*600,1432)]),50,56,HARD)
        bar(f"Roof rail {s} body",curve([(-190,q*600,1432),(300,q*612,1473),(900,q*612,1476),(1500,q*600,1448),(1900,q*588,1400)]),50,50,HARD)
        bar(f"Centre pillar {s}",curve([(300,q*842,345),(300,q*846,620),(306,q*822,930),(290,q*722,1200),(262,q*626,1452)]),84,44,HARD,up=(0,1,0))
        bar(f"Front hinge pillar {s}",[(-960,q*800,345),(-985,q*805,600),(-985,q*775,890)],70,52,FRAME,up=(0,1,0)); bar(f"Rear pillar {s}",curve([(1950,q*760,520),(1980,q*760,800),(1930,q*690,1130),(1860,q*592,1398)]),56,48,FRAME,up=(0,1,0))
        for a,b,n in((-900,215,"Front"),(400,900,"Rear")): bar(f"{n} door beam {s}",[(a,q*858,560 if n=="Front" else 600),(b,q*862,480 if n=="Front" else 560)],34,24,HARD,up=(0,1,0))
        bar(f"Rear rail {s}",curve([(960,q*690,320),(1080,q*600,430),(1250,q*545,540),(1700,q*520,556),(2040,q*520,540)]),66,86,HARD); bar(f"Rear crash box {s}",[(2042,q*520,538),(2081,q*520,537)],80,98,CRUSH)
        rod_turned(f"Strut tower {s}",[(78,0),(98,2),(98,20),(74,24),(40,30),(40,24),(70,18),(78,0)],FRAME,(-1366,q*588,880),(-1364,q*582,900))
    lo,hi=-1,1; full=len(sides)==2; P=lambda f,m:[f(y) for y in np.linspace(lo*m,hi*m,25)]
    bar("Front bumper beam",P(lambda y:(-2126+44*(y/640)**2,y,504),640),44,112,HARD); bar("Rear bumper beam",P(lambda y:(2126-38*(y/640)**2,y,536),640),36,100,HARD)
    for n,x,w in(("Front seat beam 1",-330,64),("Front seat beam 2",110,64),("Rear seat beam",620,58)): bar(n,[(x,lo*700,372),(x,hi*700,372)],w,30,HARD)
    for k,x in enumerate((-170,280,900,1500)): bar(f"Roof bow {k+1}",(P if full else lambda f,m:[f(y) for y in np.linspace(0,m,14)])(lambda y:(x,y,float(Zt(np.array(float(x)),np.array(float(abs(y)))))-46),600),62,20,FRAME)
    bar("Bulkhead cross beam",P(lambda y:(-968,y,840),740),48,60,FRAME); box("Bulkhead panel",(6,1390*(hi-lo)/2,470),FRAME,(-968,(lo+hi)*347,592),b=2); box("Floor panel",(1870,1390*(hi-lo)/2,6),FRAME,(-20,(lo+hi)*347,349),b=2); bar("Dashboard tube",[(-740,lo*760,872),(-740,hi*760,872)],52,52,FRAME,r=.4)
    [bar(f"Dashboard bracket {k+1}",[(-742,y,866),(-850,y,840),(-962,y,836)],26,34,FRAME) for k,y in enumerate((-640,-190,190,640))]; bar("Dashboard leg",[(-742,150,862),(-742,150,354)],30,30,FRAME,up=(1,0,0))
    box("Boot floor",(760,1000*(hi-lo)/2,8),FRAME,(1690,(lo+hi)*250,612),b=2)
def drive():
    """Motor, two pairs of gears, differential and inverter behind the back seat."""
    mx,mz=MOT; y0=-150; at=lambda y,c=MOT:(c[0],y,c[1])
    turned("Motor stator",[(66,0),(98,0),(98,150),(66,150),(66,0)],LAM,at(y0),1,96); turned("Motor rotor",[(24,-2),(64.8,-2),(64.8,152),(24,152),(24,-2)],MAG,at(y0),1,96)
    for q,y in((-1,y0-1),(1,y0+151)):
        for k in range(24): f=2*math.pi*k/24; tube(f"Winding {q}{k}",[(mx+72*math.cos(f),y,mz+72*math.sin(f)),(mx+80*math.cos(f+.12),y+q*20,mz+80*math.sin(f+.12)),(mx+90*math.cos(f+.3),y+q*16,mz+90*math.sin(f+.3)),(mx+92*math.cos(f+.36),y,mz+92*math.sin(f+.36))],4.6,COPPER)
    turned("Motor shaft",[(0,0),(17,0),(17,282),(0,282)],STEEL,at(y0-36),1); turned("Motor housing",[(100,-34),(112,-34),(112,176),(100,176),(100,-34)],CASE,at(y0),1,96); turned("Motor end cap",[(22,-46),(112,-46),(112,-35),(22,-35),(22,-46)],CASE,at(y0),1,96)
    g=GEARS; gear("Gear 1",g["z1"],g["m1"],30,66,MOT,STEEL,17.2); gear("Gear 2",g["z2"],g["m1"],26,66,MID,STEEL,15.2,.5); gear("Gear 3",g["z3"],g["m2"],36,102,MID,STEEL,15.2); gear("Gear 4",g["z4"],g["m2"],32,102,OUTP,STEEL,46,.5)
    turned("Middle shaft",[(0,0),(15,0),(15,96),(0,96)],STEEL,at(38,MID),1); turned("Differential",[(26,0),(45.5,0),(45.5,72),(26,72),(26,0)],CAST,at(66,OUTP),1)
    box("Inverter",(268,236,58),CASE,(1318,-60,551),b=9); box("Inverter lid",(244,212,5),{"color":"#33383c","roughness":.45},(1318,-60,582.5),b=2)
    for k in range(3): pipe(f"Motor lead {k+1}",[(1196+k*20,-150,521),(1196+k*20,-196,505),(1196+k*20,-190,480)],6,COPPER)
    for q in(-1,1):
        s="right" if q>0 else "left"; a=140; y1=q*766
        tube(f"Drive shaft {s}",[(1400,a if q>0 else 64,374),(1400,y1,374)],13,STEEL,False)
        for k,c in enumerate((q*(200 if q>0 else 60),q*690)): p=[(16,-46),(24,-40),(21,-34),(30,-26),(26,-20),(37,-10),(33,-4),(42,6),(42,40),(14,40)]; turned(f"Joint boot {s} {k+1}",[(14,-46)]+p,BLACK,(1400,c,374),q if k else -q,48)
def subframe(n,x0,x1,w,z,mat=CAST):
    for q in(-1,1): bar(f"{n} side {q}",[(x0-46,q*w,z),(x1+46,q*w,z)],54,52,mat); 
    for k,x in enumerate((x0,x1)): bar(f"{n} cross {k+1}",[(x,-w+28,z),(x,w-28,z)],54,44,mat)
def damper(s,n,a,b,turns=6,R=62):
    a,b=np.array(a,float),np.array(b,float); l=np.linalg.norm(b-a); c=lambda t:a+(b-a)*t
    rod_turned(f"{n} tube {s}",[(0,0),(25,0),(25,l*.56),(12,l*.57),(0,l*.57)],BLACK,a,b); rod_turned(f"{n} rod {s}",[(0,0),(10,0),(10,l*.43),(0,l*.43)],CHROME,c(.57),b); rod_turned(f"{n} seat {s}",[(26,0),(R+12,6),(R+14,14),(R+10,14),(26,8),(26,0)],STEEL,c(.42),b); rod_turned(f"{n} top {s}",[(11,0),(R+8,0),(R+8,8),(11,12),(11,0)],BLACK,c(.955),b); helix(f"{n} spring {s}",c(.47),c(.95),R-6,6.4,turns,SPRING)
def suspension():
    subframe("Front subframe",-1500,-1240,330,262)
    for q in(-1,1):
        s="right" if q>0 else "left"; J=(-1395,q*742,238)
        bar(f"Front knuckle {s}",curve([(-1395,q*742,252),(-1392,q*752,330),(-1390,q*742,420),(-1386,q*700,486)]),52,40,CAST,up=(0,1,0)); turned(f"Front hub {s}",[(0,0),(46,0),(46,34),(70,40),(70,50),(0,50)],STEEL,(-1395,q*744,374),q,64)
        bar(f"Front lower arm {s}",[(-1400,q*362,258),(-1398,q*560,250),(-1395,q*716,244)],62,24,CAST); bar(f"Front arm brace {s}",[(-1242,q*366,258),(-1290,q*480,254),(-1372,q*640,247)],44,22,CAST); ball(f"Front ball joint {s}",17,STEEL,J)
        damper(s,"Front strut",(-1386,q*676,470),(-1366,q*588,882),6,58)
        rod(f"Track rod {s}",(-1262,q*330,322),(-1282,q*742,322),8.5,STEEL); ball(f"Track rod end {s}",14,BLACK,(-1282,q*742,322)); bar(f"Steering arm {s}",[(-1288,q*746,336),(-1340,q*748,346),(-1382,q*750,352)],22,18,CAST); tube(f"Rack boot {s}",[(-1262,q*262,322),(-1262,q*350,322)],24,BLACK,False); rod(f"Front bar link {s}",(-1322,q*612,292),(-1330,q*628,452),6,STEEL,11)
    tube("Front anti-roll bar",curve([(-1322,-612,292),(-1230,-560,300),(-1168,-420,302),(-1160,0,302),(-1168,420,302),(-1230,560,300),(-1322,612,292)],70),11,STEEL)
    tube("Steering rack",[(-1262,-262,322),(-1262,262,322)],25,CASE,False); turned("Steering motor",[(0,0),(39,0),(39,104),(30,112),(0,112)],BLACK,(-1206,60,346),1,64); box("Steering control",(74,60,66),CASE,(-1206,202,346),b=6)
    tube("Steering shaft lower",[(-1262,-218,340),(-1010,-300,560)],12,STEEL,False); tube("Steering shaft upper",[(-1010,-300,560),(-700,-365,812)],12,STEEL,False)
    for k,p in enumerate(((-1262,-218,338),(-1010,-300,560))): ball(f"Steering joint {k+1}",20,STEEL,p)
    subframe("Rear subframe",1085,1640,400,296)
    for q in(-1,1):
        s="right" if q>0 else "left"; X=1400
        bar(f"Rear knuckle {s}",curve([(X,q*742,232),(X,q*752,300),(X,q*752,374),(X,q*742,460),(X+4,q*722,520)]),64,38,CAST,up=(0,1,0)); turned(f"Rear hub {s}",[(0,0),(46,0),(46,34),(70,40),(70,50),(0,50)],STEEL,(X,q*744,374),q,64)
        rod(f"Rear lower link {s}",(1500,q*432,276),(1440,q*728,244),13,CAST,21); rod(f"Rear toe link {s}",(1622,q*436,300),(1478,q*738,318),10,CAST,17); rod(f"Rear front link {s}",(1150,q*436,300),(1360,q*728,262),11,CAST,18); rod(f"Rear upper link 1 {s}",(1318,q*440,452),(1382,q*712,508),10,CAST,17); rod(f"Rear upper link 2 {s}",(1540,q*440,446),(1424,q*714,502),10,CAST,17)
        for k,(x,z) in enumerate(((1318,452),(1540,446))): bar(f"Rear link post {s} {k+1}",[(x,q*414,322),(x,q*414,z+10)],36,26,CAST,up=(1,0,0))
        damper(s,"Rear damper",(1486,q*640,290),(1520,q*606,742),7,54)
    tube("Rear anti-roll bar",curve([(1560,-600,330),(1660,-540,350),(1712,-400,352),(1716,0,352),(1712,400,352),(1660,540,350),(1560,600,330)],70),10,STEEL)
def cooling():
    """A blue-and-red water loop for battery and drive unit, and a green gas loop: the heat pump."""
    box("Radiator",(34,740,350),{"color":"#30353a","metallic":.5,"roughness":.55},(-2010,0,466),b=3); box("Heat pump outer coil",(18,740,350),{"color":"#a7adb1","metallic":.8,"roughness":.45},(-2044,0,466),b=3)
    for q in(-1,1): box(f"Radiator tank {q}",(46,24,360),BLACK,(-2010,q*383,466),b=8)
    mid=(-1974,0,470); add("Fan ring",{"lathe":[mm(a,b) for a,b in((158,0),(168,0),(168,34),(158,34),(158,0))],"segments":96},{**BLACK,"smooth_angle":38},mid,(0,90,0)); tube("Fan hub",[(-1972,0,470),(-1938,0,470)],46,BLACK,False)
    for k in range(9): a=2*math.pi*k/9; bar(f"Fan blade {k+1}",[(-1956+d,math.cos(a+b)*r,470+math.sin(a+b)*r) for r,b,d in((40,0,0),(80,.06,0),(120,.16,0),(154,.30,0))],7,42,BLACK,up=(.6,-math.sin(a)*.8,math.cos(a)*.8))
    turned("Gas compressor",[(0,0),(58,0),(62,8),(62,150),(54,164),(0,164)],CASE,(-1690,-70,430),1,64); box("Chiller",(92,130,150),CASE,(-1700,190,440),b=7); box("Water valve block",(110,120,90),BLACK,(-1700,190,560),b=10)
    turned("Water pump",[(0,0),(40,0),(44,8),(44,70),(26,86),(0,86)],BLACK,(-1560,150,420),1,48); add("Water bottle",{"shape":"box","dimensions":mm(170,150,150),"bevel":.03},{"color":"#dfe6ea","roughness":.35},(-1640,372,760)); box("Water in bottle",(150,130,2),COLD,(-1640,372,836),b=.5); box("12 V battery",(230,170,170),BLACK,(-1650,-330,700),b=8); box("Front tray",(420,1150,6),FRAME,(-1640,0,612),b=2)
    pipe("Cold water out",[(-1985,383,330),(-1880,360,330),(-1760,250,400)],13,COLD); pipe("Cold water to battery",[(-1700,250,400),(-1560,390,330),(-1120,640,300),(-1010,652,262),(-880,652,262),(B0+60,652,262),(B0+60,628,250)],12,COLD); pipe("Cold water to drive",[(-1010,664,296),(700,664,296),(900,650,326),(985,520,372),(1100,390,480),(1210,240,556),(1318,58,556)],11,COLD)
    pipe("Warm water from drive",[(1420,58,540),(1470,200,540),(1240,300,520),(1080,420,440),(985,560,366),(900,664,328),(700,664,326),(-1010,664,326),(-1200,560,420),(-1560,330,540),(-1645,236,570)],11,HOT); pipe("Warm water to radiator",[(-1700,250,590),(-1830,360,590),(-1900,400,610),(-1985,383,612)],13,HOT)
    pipe("Gas to coil",[(-1752,20,460),(-1860,60,560),(-2020,330,660),(-2044,345,640)],8,GAS); pipe("Gas to cabin",[(-1690,100,480),(-1540,60,560),(-1200,60,600),(-968,60,700),(-900,60,720)],8,GAS); pipe("Gas from cabin",[(-900,110,690),(-968,110,680),(-1200,110,570),(-1540,110,520),(-1654,190,470)],8,GAS)
    blob("Air unit",(250,460,300),{"color":"#4a4f53","roughness":.6},(-842,90,664),5.); [blob(f"Air duct {k}",(110,60,52),BLACK,(-700+0*k,y,800),3.4) for k,y in enumerate((-560,-120,120,560))]
def high_voltage():
    pipe("High-voltage cable to drive",[(B1-30,-560,310),(B1+40,-560,350),(1080,-500,470),(1130,-260,560),(1184,-100,560)],10,HV); pipe("High-voltage cable 2",[(B1-30,-530,310),(B1+40,-530,350),(1080,-470,470),(1130,-230,560),(1184,-70,560)],10,HV); pipe("High-voltage cable to front",[(B0+30,-560,312),(B0-40,-560,330),(-1120,-480,430),(-1560,-240,520),(-1690,-72,500)],8,HV)
    box("Charger and 12 V converter",(330,300,86),CASE,(1730,-260,510),b=10); [box(f"Charger fin {k+1}",(300,5,12),CASE,(1730,-385+k*32,558),b=1) for k in range(9)]; pipe("Charge cable",[(1640,-300,520),(1560,-420,560),(1560,-600,700),(1640,-800,796)],11,HV); turned("Charge socket",[(0,0),(46,0),(46,40),(58,44),(58,52),(0,52)],BLACK,(1640,-800,800),-1,64); box("Battery switch box",(110,330,44),BLACK,(960,-300,366),b=8)
    pipe("Charge cable to battery",[(1600,-150,500),(1540,-300,470),(1060,-430,420),(985,-330,404)],8,HV)
def brakes():
    box("Brake unit",(150,130,130),CASE,(-1050,-420,760),b=10); turned("Brake booster motor",[(0,0),(42,0),(42,90),(0,90)],BLACK,(-1050,-486,760),-1,48); box("Brake fluid bottle",(120,80,60),{"color":"#e6dfc4","roughness":.4},(-1050,-420,856),b=12)
    for i,x in enumerate(AX):
        for q in(-1,1):
            s=("front","back")[i]+(" right" if q>0 else " left"); w=(-1052,-420+q*30,690)
            if i==0: p=[w,(-1100,q*300,620),(-1200,q*520,560),(-1290,q*690,470),(x+125,q*770,430)]
            else: p=[w,(-1000,q*560,480),(-930,q*672,352),(960,q*672,352),(1080,q*640,470),(1230,q*700,480),(x-125,q*770,430)]
            pipe(f"Brake line {s}",p,3.6,CHROME)
    tube("Brake pedal arm",[(-905,-385,760),(-850,-385,640),(-800,-385,520)],8,STEEL); box("Brake pedal",(14,82,54),BLACK,(-794,-385,508),(0,-28,0),4); box("Power pedal",(14,46,150),BLACK,(-822,-255,470),(0,-32,0),4)
def interior():
    """Seats with frames, belts and airbags; dashboard, console and back seat."""
    leather={"color":"#8f6f4c","roughness":.62}; dark={"color":"#34302b","roughness":.8}
    blob("Dashboard",(380,1480,150),dark,(-690,0,948),5.); blob("Dash rail",(46,1380,40),{"color":"#a07c52","roughness":.45},(-496,0,900),4.); box("Screen",(14,330,190),GLOSS,(-470,-20,1012),(0,-8,0),8); box("Driver display",(12,260,82),GLOSS,(-560,-365,1056),(0,-14,0),6)
    c=np.array([-385,-365,925]); a=math.radians(24); add("Steering wheel",{"tube":[mm(c[0]+178*math.cos(k)*math.sin(a),c[1]+182*math.sin(k),c[2]+178*math.cos(k)*math.cos(a)) for k in np.linspace(0,2*math.pi,41)[:-1]],"radius":.015,"sides":14,"closed":True,"smooth":True},DARK); blob("Steering wheel airbag",(56,150,96),DARK,(-392,-365,920),3.); tube("Steering column",[(-425,-365,908),(-700,-365,812)],24,DARK,False)
    for q in(-1,1): tube(f"Wheel spoke {q}",[(-392,-365+q*66,922),(-386,-365+q*172,925)],11,DARK,False)
    blob("Passenger airbag",(150,320,86),{"color":"#d9d5cc","roughness":.8},(-640,365,985),4.); blob("Centre console",(760,190,220),dark,(-130,0,482),6.); box("Console top",(420,120,8),{"color":"#a07c52","roughness":.45},(-130,0,594),b=3)
    for q in(-1,1):
        s="right" if q>0 else "left"; y=q*365
        for k in(-1,1): bar(f"Seat rail {s} {k}",[(-330,y+k*180,398),(230,y+k*180,398)],34,20,STEEL); bar(f"Seat frame {s} {k}",[(-290,y+k*196,470),(160,y+k*196,460),(236,y+k*196,560),(400,y+k*190,1090)],16,46,FRAME)
        for k,x in enumerate((-250,110)): bar(f"Seat leg {s} {k+1}",[(x,y-180,436),(x,y+180,436)],40,50,STEEL)
        blob(f"Seat cushion {s}",(520,380,130),leather,(-60,y,548),4.5); blob(f"Seat back {s}",(120,370,600),leather,(262,y,880),4.,.30); blob(f"Seat headrest {s}",(92,250,160),dark,(402,y,1268),3.4,.2)
        for k in(-1,1): blob(f"Cushion side {s} {k}",(500,92,164),dark,(-60,y+k*212,560),3.6); blob(f"Back side {s} {k}",(150,84,520),dark,(236,y+k*204,880),3.4,.30); tube(f"Headrest post {s} {k}",[(368,y+k*54,1130),(388,y+k*54,1215)],6,CHROME,False)
        ys=q*640; bar(f"Belt {s}",curve([(262,ys-q*8,1330),(200,y+q*150,1120),(70,y+q*20,860),(-20,y-q*170,650)]),2.5,46,BLACK,up=(.5,q*.8,.3)); box(f"Belt reel {s}",(66,46,80),BLACK,(292,q*764,520),b=6); tube(f"Curtain airbag {s}",curve([(-560,q*618,1226),(-190,q*535,1388),(400,q*538,1418),(1200,q*536,1414),(1700,q*526,1384)]),19,{"color":"#e3bd4e","roughness":.8})
    blob("Back seat cushion",(470,1220,120),leather,(850,0,480),5.); 
    for k,(y,w) in enumerate(((-405,390),(0,390),(405,390))): blob(f"Back seat back {k+1}",(110,w,560),leather,(1108,y,900),4.4,.26); blob(f"Back seat headrest {k+1}",(80,230,130),dark,(1222,y,1240),3.4,.2)
    box("Back seat base",(420,1180,34),FRAME,(850,0,408),b=4); [box(f"Back seat foot {i}{q}",(60,60,36),FRAME,(850+i*170,q*520,372),b=3) for i in(-1,1) for q in(-1,1)]
def shell(half,clear=False):
    """The body: whole, or only its right half to look into it."""
    A,G=parts(); m=(lambda M:M) if half else mirrored
    mesh("Body",m(A["Body"]),RED); mesh("Roof",m(lipped(A["Roof"],12)),WHITE); mesh("Cladding",m(lipped(A["Cladding"],20)),CLAD); mesh("Window frame",m(lipped(inset(A["Window frame"],2.5),12)),GLOSS); mesh("Window posts",m(lipped(inset(A["Window posts"],2.5),8)),GLOSS); mesh("Cowl",m(lipped(inset(A["Cowl"],5),14)),CLAD); mesh("Screen edge",m(lipped(inset(A["Screen edge"],3),6)),GLOSS)
    t=split(A["Under skin"],lambda x,y,z:np.minimum(np.minimum(z-430,x+930),1960-x))[0]; t=split(t,lambda x,y,z:np.maximum(belt(x)-z,z-1452))[0]; mesh("Inner trim",m(inset(t,12)),TRIM); u=split(A["Under skin"],lambda x,y,z:np.minimum(np.maximum(-930-x,x-1960),z-300))[0]; mesh("Inner skin",m(u),{"color":"#4a4e51","roughness":.7})
    if half: mesh("Body lining",inset(A["Body"],5),TRIM)
    if not half: mesh("Under skin",m(A["Under skin"]),DARK)
    mesh("Windscreen",m(lipped(inset(G["Windscreen"],3),5,True)),GLASS); f,b=split(G["Side glass"],lambda x,y,z:330-x); mesh("Front windows",m(lipped(inset(f,4),4,True)),GLASS); mesh("Back windows",m(lipped(inset(b,4),4,True)),PRIV); mesh("Rear screen",m(lipped(inset(G["Rear screen"],3),4,True)),PRIV)
    lamp_,mid=split(G["Front lamp"],lambda x,y,z:y-250); mesh("Front band",m(lipped(inset(mid,3),20)),GLOSS); mesh("Lamp cover",m(lipped(inset(lamp_,1.5),4,True)),CLEAR); mesh("Lamp housing",m(join(inset(lamp_,48),wall(lamp_,6,48))),GLOSS); g=G["Tail lamp"]; mesh("Tail cover",m(lipped(inset(g,1.5),4,True)),REDGLASS); mesh("Tail housing",m(join(inset(g,40),wall(g,6,40))),GLOSS)
def camera(at,look,lens): O["Camera"]={"camera":{"lens":lens},"location":list(at),"look_at":list(look)}
def lamp(n,at,look,p,w,h,c): O[n]={"light":{"type":"area","power":p,"color":c,"size":w,"size_y":h},"location":list(at),"look_at":list(look)}
SIZE={"side":(1920,1150),"platform":(1920,1560),"apart":(1800,1840),"whole":(1920,1400)}
CAMS={"side":((-.9,-15.5,2.5),(0,0,.80),92),"platform":((-6.6,-6.9,5.4),(-.02,-.02,.36),74),"apart":((-11.5,-19.5,10.2),(0,0,2.8),114),"whole":((-7.4,-8.6,3.7),(0,0,.70),84)}
UPPER=("Windscreen pillar","Roof ","Centre pillar","Rear pillar","Front hinge","Front door","Rear door","Upper rail","Bulkhead","Dashboard","Boot floor","Strut tower")
def layer(z,f,keep=None): SHIFT[2]=z; KEEP[0]=keep; f(); SHIFT[2]=0.; KEEP[0]=None
LAYERS=dict(tray=0,cells=330,lid=700,chassis=1400,cabin=2400,frame=3950)
def apart():
    """Everything lifted off in the order it goes together."""
    z=LAYERS; low=lambda n:n.startswith(("Battery tray","Cooling plate")); lid=lambda n:n.startswith("Battery lid"); up=lambda n:n.startswith(UPPER)
    layer(z["tray"],battery,low); layer(z["cells"],battery,lambda n:not low(n) and not lid(n)); layer(z["lid"],battery,lid)
    for f in(drive,suspension,cooling,high_voltage): layer(z["chassis"],f,lambda n:not n.startswith(("Front tray","Water bottle","Water in","12 V","Air ","Gas to cabin","Gas from cabin","Steering shaft upper")))
    bag=lambda n:n.startswith("Curtain airbag"); floor=lambda n:n.startswith("Floor panel")
    layer(z["chassis"],structure,lambda n:not up(n) and not floor(n)); layer(z["cabin"],structure,floor); layer(z["cabin"],interior,lambda n:not bag(n)); layer(z["frame"],structure,up); layer(z["frame"],interior,bag); APART[0]=560; layer(z["chassis"],wheels,lambda n:not n.startswith("Arch ")); APART[0]=0
    no_doors()
def scene(view):
    MESH.clear(); O.clear(); half=view=="side"
    if view=="apart": apart()
    else: together(half,view)
    camera(*CAMS[view]); O["Backdrop"]={"make":{"backdrop":40,"depth":16,"height":16,"radius":4},"material":{"color":"#9b9994" if view=="apart" else "#cfcbc3","roughness":.95},"location":[0,0,-.9 if view=="apart" else 0]}
    k=1.7 if view=="apart" else 1; e=1.5 if view=="apart" else 1; z=3.2 if view=="apart" else .5
    lamp("Key",(-6*k,-9*k,8*k),(0,0,z),2100*k*k*e,5,5,"#fffaf2"); lamp("Fill",(7*k,-8*k,4*k),(0,0,z),1100*k*k*e,4,6,"#eef3ff"); lamp("Top",(0,1,8*k),(0,0,z),700*k*k,8,4,"#ffffff")
    if view=="apart":   # one large soft lamp
        O.pop("Key"); lamp("Front",(-9,-22,17),(0,0,5),17000,18,9,"#fffaf2");
def no_doors():
    """The beams inside the doors go with the doors."""
    MESH[:]=[e for e in MESH if not e[0].startswith(("Front_door_beam","Rear_door_beam"))]; [O.pop(n) for n in list(O) if n.startswith(("Front door beam","Rear door beam"))]
def together(half,view):
    if half: shell(True)
    if view!="platform": interior()
    whole=view=="whole"; battery(lid=half or whole); structure((1,)) if half else structure() if whole else platform(); drive(); suspension(); cooling(); high_voltage(); brakes(); wheels()
    for n in [n for n in O if n.startswith("Arch ") and not(half and n.startswith("Arch liner") and n.endswith("right"))]: O.pop(n)
    if half:
        for i,x in enumerate(AX): k=np.radians(np.linspace(-14,194,70)); add(f"Arch shield {i}",{"extrusion":[[round(r*math.cos(a)/1000,5),round(r*math.sin(a)/1000,5)] for r,K in((410,k),(330,k[::-1])) for a in K],"height":.004},DARK,(x,745,CZ),(90,0,0))
        MESH[:]=[e for e in MESH if e[0]!="Battery_side_frame_-1"]; O.pop("Motor end cap"); O.pop("Curtain airbag left")
    if half:   # the near wheels would hide what is behind them
        for n in [n for n in O if n.endswith("left") and n.startswith(("Tire","Rim","Hub cap"))]: O.pop(n)
        for n in [n for n in O if n.startswith("Wheel nut") and " left " in n]: O.pop(n)
        MESH[:]=[e for e in MESH if not(e[0].startswith("Spokes") and e[0].endswith("left"))]
    if whole: no_doors()
    elif not half: bare()
def platform():
    """The structure without its upper body."""
    structure(); up=("Windscreen_pillar","Roof_","Centre_pillar","Rear_pillar","Front_hinge","Front_door","Rear_door","Upper_rail","Dashboard_"); MESH[:]=[e for e in MESH if not e[0].startswith(up)]; [O.pop(n) for n in("Bulkhead panel","Floor panel","Boot floor") if n in O]
    MESH[:]=[e for e in MESH if e[0] not in("Bulkhead_cross_beam","Dashboard_tube")]
def bare():
    """Takes away what would hang in the air without the body, or hide the machinery."""
    for n in [n for n in O if n.startswith(("Front tray","Water bottle","Water in","12 V","Brake pedal","Power pedal","Brake unit","Brake booster","Brake fluid","Steering shaft upper","Gas to cabin","Gas from cabin"))]: O.pop(n)
    MESH[:]=[e for e in MESH if not e[0].startswith(("Air_","Strut_tower"))]
def run(view,w,h,samples,secs):
    scene(view); st=[{"tool":"apply_scene","arguments":{"objects":{},"mode":"replace","capture":False}}]+[{"tool":"import_mesh","arguments":{"path":(OUT/f"car/{f}.ply").as_posix()}} for f,_ in MESH]
    st+=[{"tool":"apply_scene","arguments":{"objects":{**O,**{f:{"material":m} for f,m in MESH}},"environment":{"sky":"studio","ambient":.85 if view=="apart" else .5,"background":"#cfcbc3","show_sky":False,"sun_strength":0},"capture":False}},{"tool":"save_scene","arguments":{"path":(OUT/f"car_in_{view}.shapeword").as_posix(),"overwrite":True}},{"tool":"render_image","arguments":{"camera":"Camera","width":w,"height":h,"samples":samples,"max_seconds":secs,"path":f"car_in_{view}.png","overwrite":True}}]
    f=OUT/f"car/steps_{view}.json"; f.write_text(json.dumps({"steps":st})); p=subprocess.run([str(EXE),"--run",str(f),"--out",str(OUT)],capture_output=True,text=True,encoding="utf-8",errors="replace"); print(view,p.returncode,len(MESH)+len(O),"parts"); print("\n".join(l[:400] for l in (p.stdout+p.stderr).splitlines() if "import_mesh: ok" not in l))
L,R="left","right"
LABELS={"whole":[(L,"Bumper beam",(-2090,-520,520)),(L,"Radiator and heat pump coil",(-2044,-60,640)),(L,"Water bottle",(-1640,372,810)),(L,"12 V battery",(-1650,-415,760)),(L,"Front strut and spring",(-1376,-630,780)),(L,"Dashboard with airbag",(-690,200,1015)),(L,"Front wheel and disc brake",(-1300,-812,400)),
 (R,"Strong centre pillar",(275,-690,1200)),(R,"Side airbag along the roof",(700,-537,1416)),(R,"Belt",(70,-385,860)),(R,"Back seat for three",(1090,-405,1000)),(R,"Hollow sill beside the battery",(500,-851,320)),(R,"Charge socket",(1640,-840,800)),(R,"Rear wheel, driven by the motor",(1420,-916,374)),(R,"Rear pillar",(1960,-740,980))],
"side":[(L,"Folding crash box behind the bumper beam",(-1935,452,505)),(L,"Radiator, and the heat pump's outer coil",(-2030,-370,560)),(L,"Heat pump compressor",(-1690,-70,430)),(L,"12 V battery",(-1650,-415,720)),(L,"Water bottle",(-1640,372,800)),(L,"Front strut and spring",(-1376,-630,780)),(L,"Brake unit",(-1050,-485,760)),(L,"Heating and cooling for the cabin",(-842,-140,640)),(L,"Steering shaft, down to the electric rack",(-1130,-260,455)),(L,"Front disc brake",(-1470,-820,290)),
 (R,"Side airbag along the roof",(900,538,1417)),(R,"Strong centre pillar",(275,680,1330)),(R,"Belt",(20,-450,800)),(R,"Back seat for three",(1160,-405,1000)),(R,"Charge socket",(1640,-840,800)),(R,"Charger and 12 V converter",(1800,-410,520)),(R,"Inverter",(1330,-178,560)),(R,"Motor: copper windings round the rotor",(1290,-170,420)),(R,"120 cells, about 60 kWh",(300,-575,285)),(R,"Cooling plate under the cells",(760,-580,239)),(R,"Seat on a steel frame",(330,-561,820))],
"platform":[(L,"Bumper beam",(-2100,-450,520)),(L,"Crash boxes fold up first",(-1930,-498,530)),(L,"Radiator and heat pump coil",(-2044,0,630)),(L,"Water valves and chiller",(-1700,190,605)),(L,"Heat pump compressor",(-1690,-40,488)),(L,"Front strut",(-1372,612,760)),(L,"Electric steering",(-1206,120,380)),(L,"Cold (blue) and warm (red) water",(-300,664,335)),(L,"Sill: three hollow rows beside the battery",(500,776,344)),
 (R,"Rear bumper beam",(2110,230,580)),(R,"Charger and 12 V converter",(1730,-260,560)),(R,"Charge socket",(1640,-840,810)),(R,"Inverter on top of the motor",(1420,20,585)),(R,"Motor, 9.4:1 gears, rear-wheel drive",(1150,-130,440)),(R,"High-voltage cables, always orange",(1090,-420,470)),(R,"Rear springs and five links a wheel",(1520,-606,742)),(R,"Cross beam: carries a side crash past the cells",(620,-400,387)),(R,"120 cells in 12 blocks, lid taken off",(300,-440,330))],
"apart":[(L,"8  Body frame: strong pillars\n    and roof rails",(-985,-800,620,"frame")),(L,"7  Seats, belts, airbags,\n    dashboard and steering wheel",(-690,-730,960,"cabin")),(L,"5  Front struts, steering,\n    cooling and heat pump",(-2040,-60,640,"chassis")),(L,"Crash boxes and sills",(-1930,-498,530,"chassis")),(R,"3  Battery lid",(880,-420,338,"lid")),(R,"2  120 cells with copper bars",(880,-420,300,"cells")),(R,"1  Tray and cooling plate",(880,-420,236,"tray")),
 (R,"Side airbags along the roof",(1150,-536,1402,"frame")),(R,"Boot floor",(1900,-200,616,"frame")),(R,"Back seat for three",(1160,-405,1100,"cabin")),(R,"4  Motor, gears and inverter,\n    five-link rear axle",(1400,-150,580,"chassis")),(R,"6  Wheels and disc brakes",(1420,-1476,374,"chassis"))]}
TITLE={"whole":"The whole car, without its outer body","side":"Cut lengthwise","platform":"The platform, with the body taken off","apart":"Taken apart"}
def project(view,p):
    w,h=SIZE[view]; at,look,lens=(CAMS[view][0],CAMS[view][1],CAMS[view][2]); at,look=np.array(at),np.array(look); f=look-at; f=f/np.linalg.norm(f); r=np.cross(f,(0,0,1)); r/=np.linalg.norm(r); u=np.cross(r,f); q=np.array(p[:3],float); q[2]+=LAYERS[p[3]] if len(p)>3 else 0; d=q/1000-at; k=max(w,h)*lens/36/(d@f); return w/2+k*(d@r),h/2-k*(d@u)
def rows(view,g,w,h,font,INK):
    """Labels in rows above and below the car, each straight over or under its place, stacked so that no line meets a text."""
    E=sorted(((*project(view,p),t.replace("\n"," ")) for _,t,p in LABELS[view]),key=lambda e:e[1]); n=len(E)//2; wide={t:g.textlength(t,font) for _,_,t in E}; W=wide.get
    for up,S in((True,E[:n]),(False,E[n:])):
        S=sorted(S); r=np.random.default_rng(1); best=None
        for _ in range(1500):   # which side each text runs to: tried at random, the flattest order without crossings wins
            X=[px-4 if q else px-W(t)+4 for (px,_,t),q in zip(S,r.random(len(S))<.5)]
            if any(a<24 or a+W(s[2])>w-24 for a,s in zip(X,S)): continue
            over={i:{k for k in range(len(S)) if k!=i and X[i]-5<S[k][0]<X[i]+W(S[i][2])+5} for i in range(len(S))}; row={}
            while len(row)<len(S):
                free=[i for i in over if i not in row and over[i]<=row.keys()]
                if not free: break
                i=free[0]; v=max([row[k]+1 for k in over[i]],default=0)
                while any(row[k]==v and X[i]<X[k]+W(S[k][2])+24 and X[k]<X[i]+W(S[i][2])+24 for k in row): v+=1
                row[i]=v
            if len(row)==len(S) and (best is None or (max(row.values()),sum(row.values()))<best[0]): best=((max(row.values()),sum(row.values())),X,[row[i] for i in range(len(S))])
        _,X,row=best
        m=max(row); print(view,"above" if up else "below",m+1,"rows")
        for (px,py,t),x,v in zip(S,X,row):
            y=96+(m-v)*40 if up else h-62-(m-v)*40; e=y+33 if up else y-4
            g.line([(px,e),(px,py)],"#ffffff",5); g.line([(px,e),(px,py)],INK,2); g.ellipse((px-6,py-6,px+6,py+6),INK,"#ffffff",2)
        for (px,py,t),x,v in zip(S,X,row): y=96+(m-v)*40 if up else h-62-(m-v)*40; g.text((x,y),t,INK,font,stroke_width=3,stroke_fill="#e2ded6")
def label(view):
    from PIL import Image,ImageDraw,ImageFont
    im=Image.open(OUT/f"car_in_{view}.png").convert("RGB"); im=im if im.size==SIZE[view] else im.resize(SIZE[view]); g=ImageDraw.Draw(im); w,h=im.size; font=ImageFont.truetype("arial.ttf",25); INK="#22262a"; g.text((40,32),TITLE[view],INK,ImageFont.truetype("arialbd.ttf",38))
    if view!="apart": rows(view,g,w,h,font,INK); im.save(OUT/f"car_in_{view}_labels.png"); return
    for side in(L,R):
        E=sorted(((project(view,p),t) for q,t,p in LABELS[view] if q==side),key=lambda e:e[0][1]); need=[31*(t.count("\n")+1)+16 for _,t in E]; y=100; ys=[]; end=h-36
        for ((_,py),_t),n in zip(E,need): y=max(y,py-n/2); ys.append(y); y+=n
        for i in range(len(ys)-1,-1,-1): ys[i]=min(ys[i],(ys[i+1] if i<len(ys)-1 else end)-need[i])
        for ((px,py),t),y,n in zip(E,ys,need):
            tw=max(g.textlength(q,font) for q in t.split("\n")); x=36 if side==L else w-36-tw; yy=y+(n-16)/2; ex=x+tw+10 if side==L else x-10; kx=ex+18 if side==L else ex-18
            g.multiline_text((x,y),t,INK,font,spacing=6); g.line([(ex,yy),(kx,yy),(px,py)],"#ffffff",5); g.line([(ex,yy),(kx,yy),(px,py)],INK,2); g.ellipse((px-6,py-6,px+6,py+6),INK,"#ffffff",2)
    im.save(OUT/f"car_in_{view}_labels.png")
if __name__=="__main__":
    a=[int(v) for v in sys.argv[1:] if v.isdigit()]; print(f"{KWH:.1f} kWh, {CELLS*3.2:.0f} V, gears {RATIO:.2f}:1")
    for v in [v for v in sys.argv[1:] if v in CAMS] or CAMS: run(v,*(a or (*[k//2 for k in SIZE[v]],24,30))); label(v)
