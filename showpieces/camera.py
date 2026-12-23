"""A rangefinder camera with a brass lens. python camera.py [width height samples seconds]"""
import sys; from kit import *;  from PIL import Image,ImageDraw,ImageFilter
s=Scene(); c=Cam(20,60,(0,0,0),yaw=30)
F=lambda x,y,d=0:c.at(x,y,d,1); Z=lambda x,y,z:c.at(x,y,z,2); X=lambda x,y,v:c.at(x,y,v,0)
CH={"color":"#c3c6ca","metallic":1,"roughness":.27}; SAT={"color":"#b7babd","metallic":1,"roughness":.36}; DKS={"color":"#6b6d70","metallic":1,"roughness":.35}
GO={"color":"#b69a62","metallic":1,"roughness":.3}; COP={"color":"#ab8058","metallic":1,"roughness":.3}; GOD={"color":"#7d6233","metallic":1,"roughness":.38}
LE={"color":"#403f3e","roughness":.6,"pattern":"noise","pattern_color":"#383736","pattern_scale":.035,"bump":.0005}; TR={"color":"#2f3032","roughness":.45,"metallic":.3}; BK={"color":"#0c0c0d","roughness":.35}; INK={"color":"#141414","roughness":.6}
def offset(P,o):
    q=[]
    for i,b in enumerate(P):
        a,d=P[i-1],P[(i+1)%len(P)]; u=norm([b[0]-a[0],b[1]-a[1]]); v=norm([d[0]-b[0],d[1]-b[1]]); m=[u[1]+v[1],-u[0]-v[0]]; k=o*2/(m[0]**2+m[1]**2); q.append([b[0]+m[0]*k,b[1]+m[1]*k])
    return q
OCT=[[-4.98,0],[3.25,0],[4.2,.95],[4.2,2.05],[3.6,2.65],[-4.9,2.65],[-5.53,2.05],[-5.53,.55]]
def slab(n,o,z0,z1,mat,b=.03): s.ext(n,offset(OCT,o),z1-z0,mat,(0,0,z0),bevel=b)
slab("Base",.05,-3.04,-2.72,CH,.05); slab("Body",0,-2.72,1.25,SAT); slab("Top plate lower",.05,1.25,1.46,CH,.05); slab("Top plate groove",-.02,1.44,1.5,DKS,0); slab("Top plate",.03,1.49,1.75,CH,.06)
A,B=-1.79,1.91
def wrap(n,o,z0,z1,mat,b=.015):
    q=offset(OCT,o); s.ext(n+" left",[[A,-o],[A,.12],[-4.9,.12],[-5.41,.6],[-5.41,2.0],q[6],q[7],q[0]],z1-z0,mat,(0,0,z0),bevel=b)
    s.ext(n+" right",[[B,.12],[B,-o],q[1],q[2],q[3],q[4],[3.55,2.53],[4.08,2.0],[4.08,1.0],[3.2,.12]],z1-z0,mat,(0,0,z0),bevel=b)
wrap("Leather",.05,-2.58,1.12,LE); wrap("Leather trim top",.075,1.12,1.25,TR); wrap("Leather trim bottom",.075,-2.72,-2.58,TR)
for x in(A-.047,B+.047): s.box("Leather trim side",[.1,.1,3.75],TR,(x,-.035,-.73),bevel=.02)
for y in(1.42,1.52): s.box("Side seam",[.03,.03,3.6],BK,(4.25,y,-.73),bevel=0)
front=(90,0,0)
def ridge(n,p,r,h,teeth,mat,depth=.03,rot=(0,0,0),turn=0): s.ext(n,ring(r,teeth,depth),h,mat,p,(rot[0],rot[1],rot[2]+turn) if rot==(0,0,0) else rot,bevel=.004)
def knurl(n,p,r,z0,z1,teeth,mat,layers=6):
    """Small raised diamonds: thin toothed discs, every other one turned half a tooth."""
    h=(z1-z0)/layers; s.lathe(n+" core",disc(r-.03,z0,z1),mat,(p[0],p[1],0),r=0,seg=96)
    for k in range(layers): s.ext(n,ring(r,teeth,.035),h*.84,mat,(p[0],p[1],z0+h*(k+.08)),(0,0,180/teeth*(k%2)),bevel=.008)
def top(n,p,prof,mat,**k): s.lathe(n,prof,mat,(p[0],p[1],0),**{"r":.02,"seg":96,**k})
def ticks(p,z,r0,r1,n,a0,a1,mat=INK,w=.018):
    for k in range(n):
        a=math.radians(a0+(a1-a0)*k/max(1,n-1)); r=r0-(.05 if k%5==0 else 0); s.box("Mark",[r1-r,w,.012],mat,(p[0]+(r+r1)/2*math.cos(a),p[1]+(r+r1)/2*math.sin(a),z),(0,0,math.degrees(a)),bevel=0)
# top plate parts
p=Z(281,163,1.8); top("Rewind dial",p,[[0,1.75],[.98,1.75],[.98,1.8],[.94,1.83],[0,1.83]],DKS); ticks(p,1.835,.86,.92,41,-170,10,{"color":"#e8e8e8","roughness":.5})
top("Rewind knob neck",p,disc(.66,1.83,2.12),CH); knurl("Rewind knurl",p,.72,2.12,2.52,72,CH); top("Rewind cap",p,[[0,2.5],[.7,2.5],[.7,2.55],[.66,2.59],[0,2.59]],CH); a=[[p[0]+.56*math.cos(t/10),p[1]+.56*math.sin(t/10),2.592] for t in range(0,11)]; s.tube("Rewind arrow",a,.018,INK,sides=6)
p=Z(410,184,1.75); top("Release neck",p,disc(.27,1.75,2.2),CH); ridge("Release collar",(p[0],p[1],2.2),.37,.2,44,CH); top("Release cup",p,[[.27,2.2],[.36,2.2],[.36,2.45],[.32,2.47],[.27,2.45],[.25,2.32],[.25,2.2],[.27,2.2]],CH); top("Release button",p,[[0,2.2],[.19,2.2],[.19,2.46],[.15,2.5],[0,2.5]],CH)
p=Z(358,200,1.75); q=Z(386,203,1.75); top("Pin",p,[[0,1.75],[.14,1.75],[.14,2.0],[.11,2.03],[0,2.03]],CH); an=math.degrees(math.atan2(q[1]-p[1],q[0]-p[0])); s.box("Pin arm",[math.dist(p,q)+.1,.2,.07],CH,[(a+b)/2 for a,b in zip(p[:2],q[:2])]+[1.79],(0,0,an),bevel=.03); top("Pin foot",q,disc(.14,1.75,1.84),CH); top("Pin screw",q,disc(.08,1.84,1.87),DKS)
# raised housing
H=[[-2.5,1.74],[-2.42,1.78],[-2.12,2.1],[-2.02,2.15],[-1.42,2.15],[-1.34,2.2],[-1.2,2.44],[-1.1,2.5],[2.86,2.5],[2.94,2.44],[3.0,1.74]]
s.ext("Housing",H,2.15,CH,(0,2.17,0),front,bevel=.07)
p=Z(498,170,2.15); top("Shutter ring",p,[[0,2.15],[.56,2.15],[.56,2.2],[.5,2.22],[.5,2.27],[0,2.27]],CH); knurl("Shutter knurl",p,.55,2.27,2.5,60,CH,4); top("Shutter cap",p,[[0,2.48],[.54,2.48],[.54,2.52],[.51,2.55],[0,2.55]],SAT); ticks(p,2.553,.38,.45,24,0,345)
for x,y in((620,143),(727,163)):
    p=Z(x,y,2.5); s.ext("Shoe rail",[[-.2,0],[.2,0],[.2,.07],[-.1,.07],[-.1,.19],[.2,.19],[.2,.27],[-.2,.27]],1.25,CH,(p[0],p[1]+.62,2.49),front,bevel=.015)
p=Z(650,168,2.5); top("Shoe contact",p,disc(.09,2.5,2.56),DKS)
p=Z(812,188,2.5); top("Dome ring",p,[[0,2.5],[.64,2.5],[.64,2.56],[.58,2.62],[.53,2.62],[.53,2.56],[0,2.56]],CH)
n=14; out=[[.52*math.cos(k*math.pi/2/n),2.58+.52*math.sin(k*math.pi/2/n)] for k in range(n+1)]
top("Amber dome",p,[[0,2.57],[.52,2.57]]+out,{"color":"#ffc04a","transmission":.95,"roughness":.03,"ior":1.35},r=0); top("Dome lamp",p,[[0,2.58],[.42,2.58],[.4,2.62],[0,2.64]],{"color":"#ffb640","emission":"#ffa030","emission_strength":1.0},r=.01)
p=Z(950,281,1.78); top("Advance plate",p,[[0,1.75],[.68,1.75],[.68,1.82],[.64,1.85],[.5,1.85],[.5,1.92],[0,1.92]],CH); top("Advance neck",p,disc(.4,1.9,2.28),CH); knurl("Advance knurl",p,.47,2.28,2.56,52,CH,4); top("Advance cap",p,[[0,2.54],[.46,2.54],[.46,2.58],[.42,2.62],[0,2.62]],SAT)
q=Z(975,291,1.9); s.box("Advance lever",[.42,.17,.07],DKS,(q[0],q[1],1.93),(0,0,-62),bevel=.02)
# front parts
def on(n,p,prof,mat,**k): s.along(n,prof,mat,(p[0],0,p[2]),(0,-1,0),**{"r":.015,"seg":80,**k})
def screw(x,y,d=0,r=.1,a=20):
    p=F(x,y,-d); on("Screw",p,[[0,d],[r,d],[r,d+.03],[r*.8,d+.055],[0,d+.055]],CH,seg=32)
    for t in(a,a+90): s.box("Screw cross",[r*1.1,.012,.028],INK,(p[0],-d-.052,p[2]),(0,t,0),bevel=0)
for x,y,d in((232,242,.05),(505,297,.05),(868,362,.05),(752,430,0),(746,707,0)): screw(x,y,d)
p=F(538,240,-.1); s.ext("Round window ring",ring(.42,56,.03),.1,CH,(p[0],-.01,p[2]),front,bevel=.006); on("Round window rim",p,[[.27,0],[.39,0],[.39,.15],[.36,.18],[.3,.18],[.27,.14],[.27,0]],CH); on("Round window black",p,disc(.28,0,.09),BK); on("Round window glass",p,[[0,.08],[.2,.08],[.2,.13],[.16,.15],[0,.15]],{"color":"#5c6066","roughness":.08,"metallic":.6})
def quad(w,h,k=.06): return [[-w/2+k,-h/2],[w/2-k,-h/2],[w/2,-h/2+k],[w/2,h/2-k],[w/2-k,h/2],[-w/2+k,h/2],[-w/2,h/2-k],[-w/2,-h/2+k]]
def pic(name,f,w=512,h=512):
    OUT.mkdir(exist_ok=True)
    im=Image.new("RGB",(w*2,h*2),(9,8,14)); f(im,ImageDraw.Draw(im),w*2,h*2); im.resize((w,h),Image.LANCZOS).save(OUT/name); return (OUT/name).as_posix()
def window(im,d,w,h):
    d.rectangle((0,0,w,h*.5),fill=(58,24,66)); d.rectangle((0,h*.5,w,h),fill=(16,66,48)); d.polygon([(w*.55,0),(w,0),(w,h*.4),(w*.75,h*.55)],fill=(24,40,92)); im.paste(im.filter(ImageFilter.GaussianBlur(70))); d.ellipse((w*.28,h*.42,w*.78,h*.86),fill=(24,20,28)); im.paste(im.filter(ImageFilter.GaussianBlur(22))); d.polygon([(w*.05,h*.05),(w*.3,h*.05),(w*.12,h*.6),(w*.05,h*.6)],fill=(52,92,84)); im.paste(im.filter(ImageFilter.GaussianBlur(9)))
WI=pic("window.png",window)
for x,y in((657,263),(810,286)):
    p=F(x,y,-.1); s.ext("Window frame",quad(1.08,.96),.16,CH,(p[0],.02,p[2]),front,bevel=.03,holes=[quad(.86,.74,.03)]); s.ext("Window lip",quad(.9,.78,.03),.05,BK,(p[0],.02,p[2]),front,bevel=0,holes=[quad(.78,.66,.02)])
    s.box("Window glass",[.86,.03,.74],{"color":"#ffffff","image":WI,"image_mapping":"fit","roughness":.05,"emission":"#ffffff","emission_map":WI,"emission_strength":.35},(p[0],-.02,p[2]),bevel=0)
p=F(717,295,-.08); on("Window tab",p,disc(.2,0,.12),CH); on("Window tab screw",p,disc(.11,.12,.16),SAT); s.box("Window tab slot",[.2,.012,.03],INK,(p[0],-.155,p[2]),(0,30,0),bevel=0)
p=F(391,326,-.1); on("Speed plate",p,[[0,0],[.52,0],[.52,.1],[.48,.13],[0,.13]],CH); q=(p[0],p[2])
for k in range(16):
    a=math.radians(60+k*13); s.box("Speed mark",[.09 if k%3==0 else .05,.012,.018],INK,(q[0]+.42*math.cos(a),-.132,q[1]+.42*math.sin(a)),(0,-math.degrees(a),0),bevel=0)
on("Speed knob core",p,disc(.28,.1,.42),CH); s.ext("Speed knob",ring(.31,48,.025),.24,CH,(p[0],-.14,p[2]),front,bevel=.006); on("Speed cap",p,[[0,.38],[.3,.38],[.3,.42],[.27,.45],[0,.45]],SAT)
p=F(302,430,-.12); q=F(298,325,-.12); on("Lever plate",p,[[0,0],[.47,0],[.47,.1],[.43,.13],[0,.13]],CH); on("Lever hub",p,[[0,.1],[.33,.1],[.33,.26],[.29,.3],[0,.3]],SAT)
L=[[p[0]-.26,p[2]],[p[0]+.26,p[2]],[q[0]+.18,q[2]]]+[[q[0]+.18*math.cos(t*math.pi/8),q[2]+.18*math.sin(t*math.pi/8)] for t in range(1,8)]+[[q[0]-.18,q[2]]]
s.ext("Lever",L,.1,CH,(0,-.13,0),front,bevel=.025); on("Lever tip",q,[[0,.2],[.13,.2],[.13,.28],[.09,.32],[0,.33]],CH)
# side parts
p=X(1066,440,4.5); s.along("Side knob",[[0,0],[.45,0],[.45,.15],[.6,.15],[.6,.5],[.55,.54],[.46,.54],[.44,.5],[.3,.5],[.28,.53],[0,.53]],CH,(4.2,p[1],p[2]),(1,0,0),r=.02,seg=96); s.ext("Side knob grip",ring(.63,54,.035),.26,CH,(4.39,p[1],p[2]),(0,90,0),bevel=.008)
p=X(146,265,-5.7); s.along("Left knob",[[0,0],[.45,0],[.45,.36],[.4,.4],[0,.4]],CH,(-5.53,p[1],p[2]),(-1,0,0),seg=96); s.ext("Left knob grip",ring(.5,46,.04),.24,CH,(-5.62-.24,p[1],p[2]),(0,90,0),bevel=.008)
p=X(1045,717,4.25); s.along("Strap plate",disc(.24,0,.1),CH,(4.2,p[1],p[2]),(1,0,0)); s.along("Strap screw",[[0,.1],[.14,.1],[.14,.2],[.1,.24],[0,.24]],CH,(4.2,p[1],p[2]),(1,0,0))
for x,y,r in((250,658,.55),(615,732,.5),(942,786,.74)): p=Z(x,y,-3.2); top("Foot",p,[[0,-3.26],[r-.08,-3.26],[r,-3.2],[r,-3.04],[0,-3.04]],CH)
# lens, measured outward from the body
m=F(605,480); M=(m[0],0,m[2])
def turned(n,prof,mat,**k): s.along(n,prof,mat,M,(0,-1,0),**{"seg":160,"r":.025,**k})
def hole(r): return [[[r*math.cos(k*math.pi/48),r*math.sin(k*math.pi/48)] for k in range(96)]]
def teeth(n,d0,d1,r,t,mat,depth=.035): s.ext(n,ring(r,t,depth),d1-d0,mat,(M[0],-d0,M[2]),front,bevel=.008,holes=hole(1.5))
def band(n,d0,d1,r0,r1,mat,inner=1.45): turned(n,[[inner,d0],[r0,d0],[r1,d1],[inner,d1],[inner,d0]],mat)
turned("Mount",[[0,0],[1.9,0],[1.9,.12],[1.84,.18],[0,.18]],CH)
band("Barrel rear",.18,.34,1.76,1.76,GO); teeth("Focus knurl",.34,.74,1.79,150,GOD,.05); band("Focus lip",.74,.9,1.75,1.72,GO); band("Scale ring",.9,1.42,1.7,1.67,GO); band("Groove",1.42,1.5,1.6,1.6,GOD); band("Plain ring",1.5,1.8,1.69,1.69,GO); band("Pad ring",1.8,2.5,1.66,1.66,GO)
G=[]                                             # grip pads: ridges in groups, as one outline
for g in range(12):
    a0=g*30+4
    G.append([1.655*math.cos(math.radians(a0-1)),1.655*math.sin(math.radians(a0-1))])
    for k in range(8):
        for f,r in((0,1.66),(.3,1.735),(1.6,1.735),(1.9,1.66)): a=math.radians(a0+k*2.6+f); G.append([r*math.cos(a),r*math.sin(a)])
s.ext("Grip pads",G,.5,COP,(M[0],-1.9,M[2]),front,bevel=.006,holes=hole(1.5))
band("Groove two",2.5,2.58,1.58,1.58,GOD); band("Copper ring",2.58,2.98,1.68,1.66,COP); band("Groove three",2.98,3.03,1.58,1.58,GOD); band("Aperture ring",3.03,3.14,1.67,1.67,COP); teeth("Aperture knurl",3.14,3.42,1.69,150,COP,.045); band("Front ring",3.42,3.62,1.64,1.62,GO)
turned("Front lip",[[1.46,3.6],[1.66,3.6],[1.68,3.7],[1.64,3.82],[1.56,3.86],[1.48,3.84],[1.46,3.6]],GO)
for k in range(46):
    a=math.radians(20+k*3.1); l=.2 if k%5==0 else .1; s.box("Scale mark",[.014,l,.02],INK,(M[0]+1.688*math.cos(a),-1.36+l/2,M[2]+1.688*math.sin(a)),(0,90-math.degrees(a),0),bevel=0)
st=[[1.47,3.8]]
for k in range(7): r=1.46-.036*k; d=3.78-.08*k; st+=[[r,d-.08],[r-.036,d-.08]]
turned("Lens hood",[[1.5,3.8]]+st+[[1.2,3.08],[1.5,3.08],[1.5,3.8]],{"color":"#17171a","roughness":.4},r=.008)
def coat(im,d,w,h):
    def e(x,y,r,q,col): d.ellipse((w*(x-r),h*(y-q),w*(x+r),h*(y+q)),fill=col)
    e(.5,.5,.5,.5,(30,10,34)); e(.45,.3,.4,.28,(92,22,96)); e(.42,.52,.36,.3,(14,58,38)); e(.62,.72,.34,.24,(84,20,92)); e(.5,.62,.3,.2,(8,22,20)); im.paste(im.filter(ImageFilter.GaussianBlur(60))); e(.68,.36,.16,.17,(104,82,112)); im.paste(im.filter(ImageFilter.GaussianBlur(24)))
    d.arc((w*.12,h*.2,w*.86,h*.9),20,120,fill=(150,110,150),width=8); d.arc((w*.2,h*.22,w*.8,h*.84),30,110,fill=(70,130,100),width=6); im.paste(im.filter(ImageFilter.GaussianBlur(6)))
CO=pic("coat.png",coat,1024,1024); n=12; Rg=2.0; am=math.asin(1.22/Rg); cap=[[Rg*math.sin(am*(1-k/n)),3.1+Rg*(math.cos(am*(1-k/n))-math.cos(am))] for k in range(n+1)]
turned("Front glass",[[0,3.02],[1.22,3.02]]+cap,{"color":"#ffffff","image":CO,"image_mapping":"fit","roughness":.03,"emission":"#ffffff","emission_map":CO,"emission_strength":.22},r=0)
s.add("Backdrop",{"backdrop":True,"width":9,"depth":9,"height":6,"radius":2.5},{"color":"#374b5e","roughness":.75},(0,0,-3.6),(0,0,30))
s.env={"sky":"studio","ambient":.35,"background":"#33475a","show_sky":False,"sun_strength":0}
s.camera(c.pos,c.t,c.lens)
s.light("Key",(-9,-9,15),(0,0,0),42,9,9,"#ffffff"); s.light("Strip",(2,-20,4),(0,0,0),26,4,12,"#e6f0ff"); s.light("Pink",(16,3,4),(2,0,0),20,4,9,"#ffb0ba"); s.light("Back",(-3,13,12),(0,0,0),8,14,5,"#dcebff"); s.light("Warm",(-14,-6,-1),(0,-2,0),14,5,5,"#ffd9a0")
if __name__=="__main__": s.run("camera",*(int(v) for v in sys.argv[1:5]))
