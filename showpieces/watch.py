"""A watch movement: gear train, bridges, jewels and balance. python watch.py [width height samples seconds]"""
import sys; from kit import *
s=Scene(); c=Cam(38,22,(0,.72,0)); W={"world":True}
BR={"color":"#cfae74","metallic":1,"roughness":.27}; ST={"color":"#c4c4c4","metallic":1,"roughness":.25}; DK={"color":"#4a4846","metallic":1,"roughness":.35}
BLUE={"color":"#1b3a66","metallic":1,"roughness":.2}; RUBY={"color":"#c01a68","transmission":.12,"roughness":.05,"ior":1.76,"emission":"#6a0a35","emission_strength":.3}; PLATE={"color":"#1b1a19","metallic":.6,"roughness":.32}; SLOT={"color":"#070b12","roughness":.6}
s.lathe("Plate",[[0,-.1],[4.56,-.1],[4.62,-.02],[4.62,.12],[4.48,.14],[4.48,.24],[4.32,.26],[4.32,.36],[0,.36]],PLATE,(.0,.12,0),r=.035,seg=160)
def G(n,px,py,rpx,z,h,teeth,spokes,mat=BR,hub=.2,rim=.78,tooth=.075,turn=0):
    """A wheel whose top is at height z, seen at this pixel with this radius."""
    p=c.at(px,py,z); r=rpx*c.size(p); g,ho=gear(r,teeth,tooth,spokes,hub,rim); s.ext(n,g,h,mat,(p[0],p[1],z-h),(0,0,turn),bevel=.012,holes=ho); return p,r
def T(n,px,py,rpx,z0,z1,mat,**k):
    p=c.at(px,py,z1); r=rpx*c.size(p); s.lathe(n,disc(r,z0,z1),mat,(p[0],p[1],0),**{"r":.02,"seg":48,**k}); return p,r
def screw(px,py,rpx=17,z=1.42,a=30):
    p=c.at(px,py,z); r=rpx*c.size(p); s.lathe("Screw",[[0,z-.06],[r,z-.06],[r,z+.02],[r*.86,z+.055],[0,z+.055]],BLUE,(p[0],p[1],0),seg=40,r=.01)
    s.box("Screw slot",[r*1.72,r*.22,.012],SLOT,(p[0],p[1],z+.054),(0,0,a),bevel=0)
def jewel(px,py,ring,r,z,down=.5):
    p=c.at(px,py,z); k=c.size(p); R0,r0=ring*k,r*k
    s.lathe("Jewel setting",[[r0,z-down],[R0*.86,z-down],[R0*.86,z-.12],[R0,z-.12],[R0,z],[r0*1.25,z],[r0,z-.05],[r0,z-down]],ST,(p[0],p[1],0),r=.015)
    s.lathe("Jewel",[[0,z-.2],[r0,z-.2],[r0,z-.05],[r0*.75,z-.02],[r0*.35,z-.02],[r0*.22,z-.07],[0,z-.07]],RUBY,(p[0],p[1],0),r=.01); return p
def pillar(px,py,rpx,z1,mat=DK): return T("Pillar",px,py,rpx,0,z1,mat)
def world(P,z): 
    q=[]
    for x,y,w in P: p=c.at(x,y,z); q.append([p[0],p[1],w*c.size(p)])
    return q
ZB,HB=1.42,.17
def band(n,P,dz=0,h=HB): s.ext(n,strip([(x,y,w*.93) for x,y,w in world(P,ZB)]),h,{**ST,"roughness":.3},(0,0,ZB-h-dz),bevel=.018)
# going train
G("Barrel lower wheel",462,272,172,.72,.14,84,0); p,r=G("Barrel",470,212,168,1.26,.17,84,0); 
s.lathe("Barrel drum",disc(r*.86,.72,1.1),BR,(p[0],p[1],0),seg=96); s.lathe("Barrel cover",disc(r*.79,1.26,1.30),{**ST,"preset":"brushed_steel","color":"#c9c9c9"},(p[0],p[1],0),seg=96); s.lathe("Barrel hub",disc(r*.33,1.3,1.35),BR,(p[0],p[1],0)); screw(470,209,30,1.36,25)
G("Third wheel lower",765,285,124,.55,.12,60,0); G("Third wheel",762,232,121,1.08,.13,60,5,hub=.24); T("Third hub",760,222,27,.4,1.26,ST); T("Third pivot",760,205,10,1.2,1.5,ST)
G("Centre wheel",608,373,143,.86,.13,76,5,hub=.24)
def pinion(px,py,rpx,z0,z1,t,mat=ST): p=c.at(px,py,z1); r=rpx*c.size(p); s.ext("Pinion",gear(r,t,r*.27)[0],z1-z0,mat,(p[0],p[1],z0),bevel=.012); return p
p=pinion(603,318,34,1.3,1.78,12); s.lathe("Centre arbor",disc(.13,.1,2.12),ST,(p[0],p[1],0)); s.ext("Centre lower pinion",gear(.26,12,.07)[0],.4,DK,(p[0],p[1],.4))
G("Click wheel",370,366,97,.74,.1,56,4,ST,hub=.5); T("Click plate",370,358,46,.5,.84,ST); pinion(372,340,23,.84,1.12,11); T("Click pivot",372,328,8,1.0,1.24,ST)
G("Fourth wheel lower",392,585,146,.52,.12,74,0); G("Fourth wheel",405,512,134,.92,.13,66,4,hub=.3,turn=20); T("Fourth hub",420,520,40,.3,1.12,BR); jewel(419,487,47,27,1.5,.42)
G("Escape wheel lower",590,585,58,.55,.1,30,0); G("Escape wheel",588,553,80,.78,.1,40,4,hub=.3); T("Escape arbor",590,540,12,.1,1.2,ST); jewel(591,523,34,20,1.5,.3)
T("Pallet jewel setting",697,562,33,.3,.56,DK); T("Pallet jewel",697,560,20,.3,.62,RUBY)
# balance
z=.8; p=c.at(820,520,z); R=157*c.size(p); s.lathe("Balance rim",[[R*.93,z-.12],[R,z-.12],[R,z],[R*.93,z],[R*.93,z-.12]],BR,(p[0],p[1],0),r=.015,seg=128)
for k in range(3): 
    a=math.radians(25+120*k); s.ext("Balance arm",[[0,-.09],[R*.6,-.07],[R*.94,-.22],[R*.94,.22],[R*.6,.07],[0,.09]],.07,DK,(p[0],p[1],z-.1),(0,0,25+120*k),bevel=.015)
for k in range(14):
    a=2*math.pi*(k+.4)/14; s.along("Balance screw",[[0,0],[.045,0],[.05,.05],[.1,.05],[.1,.25],[0,.25]],BR,(p[0]+R*math.cos(a),p[1]+R*math.sin(a),z-.06),(math.cos(a),math.sin(a),0),seg=20,r=.01)
def spiral(x,y,z,r0,r1,turns,rad=.012): return s.tube("Hairspring",[[(r0+(r1-r0)*i/(turns*20))*math.cos(i*math.pi/10),(r0+(r1-r0)*i/(turns*20))*math.sin(i*math.pi/10),0] for i in range(turns*20+1)],rad,BLUE,(x,y,z),sides=6)
q=c.at(806,500,1.0); spiral(q[0],q[1],1.0,.2,.98,10); s.lathe("Balance staff",disc(.09,.02,1.3),ST,(q[0],q[1],0)); q=c.at(762,248,.82); spiral(q[0],q[1],.82,.2,.62,7)
# bridges
band("Top bridge",[(512,98,6),(552,101,24),(640,99,15),(740,109,14),(830,134,14),(900,172,18),(938,206,27)]); band("Top bridge inner",[(552,112,12),(600,134,10),(640,178,12),(690,152,9),(760,143,9),(840,158,10),(912,196,14)],.004)
band("Left bridge",[(240,202,4),(236,222,25),(196,280,22),(172,352,26),(176,425,22),(219,486,28),(290,540,22),(372,582,28),(398,612,18)]); band("Left bridge link",[(182,368,10),(215,392,10),(292,412,11)],.004)
band("Jewel arm",[(372,582,18),(396,545,13),(412,512,18)],.006)
band("Centre bridge",[(228,480,16),(290,428,16),(370,384,17),(460,368,18),(560,372,26),(610,364,30),(690,340,20),(790,329,16),(890,336,17),(944,350,6)],.008); band("Centre bridge arm",[(600,378,20),(555,415,14),(540,460,12),(556,502,13),(586,520,16)],.01)
s.box("Bridge foot",[.95,.42,.62],DK,[*c.at(870,372,.9)[:2],.62],(0,0,-6),bevel=.04)
band("Lower bridge",[(474,636,7),(520,646,17),(600,652,21),(690,648,17),(750,636,6)]); band("Lower bridge leg",[(586,536,15),(562,585,12),(486,634,14)],.004); band("Lower bridge leg",[(596,536,15),(636,588,12),(734,636,14)],.006); band("Lower bridge tab",[(600,612,8),(600,634,27),(600,656,20)],.008)
band("Balance cock leg",[(815,470,18),(880,405,11),(960,345,12),(1030,296,8)]); band("Balance cock leg",[(830,492,18),(900,487,13),(980,472,13),(1046,462,10)],.004); band("Balance cock edge",[(1026,300,8),(1046,360,13),(1048,462,13)],.006); band("Balance cock rib",[(850,468,7),(910,438,6),(975,402,9)],.008); band("Balance cock rib",[(860,478,7),(910,462,6),(975,440,14)],.01); band("Balance cock pad",[(985,398,18),(1018,404,26),(1040,412,18)],.012)
p=c.at(806,478,1.55); k=c.size(p); s.lathe("Balance cock hub",[[0,1.2],[.5,1.2],[.55,1.26],[.55,1.46],[.46,1.5],[.46,1.56],[0,1.56]],ST,(p[0],p[1],0),r=.02); s.lathe("Balance jewel ring",[[.15,1.56],[.23,1.56],[.23,1.62],[.15,1.62],[.15,1.56]],BR,(p[0],p[1],0),r=.012); s.ball("Balance jewel",.16,RUBY,(p[0],p[1],1.56),scale=(1,1,.5))
for a in(35,215): s.lathe("Cock pin",disc(.05,1.5,1.58),DK,(p[0]+.35*math.cos(math.radians(a)),p[1]+.35*math.sin(math.radians(a)),0),seg=20,r=.01)
q=c.at(845,532,1.3); s.box("Regulator",[.5,.17,.12],ST,(q[0]-.05,q[1]+.1,1.28),(0,0,-42),bevel=.03); s.ball("Regulator pin",.07,BR,(q[0]+.02,q[1]+.02,1.36),seg=16); s.box("Stud",[.42,.17,.1],ST,[*c.at(738,512,1.2)[:2],1.18],(0,0,28),bevel=.04)
for x,y,a in((552,103,40),(936,205,20),(236,222,20),(174,353,35),(219,486,25),(372,581,30),(600,630,25),(1017,404,10),(958,443,30)): screw(x,y,17 if x!=600 else 20,ZB,a)
for x,y,r in((236,232,24),(936,218,29),(219,492,20),(600,652,22),(182,360,16)): pillar(x,y,r,ZB-HB)
s.box("Cock foot",[.42,.5,1.2],DK,[*c.at(1022,470,1.2)[:2],.62],(0,0,8),bevel=.04)
q=c.at(428,612,1.05); s.lathe("Hollow pillar",[[0,0],[.22,0],[.22,1.05],[.14,1.05],[.14,.7],[0,.7]],ST,(q[0],q[1],0),r=.02)
s.add("Backdrop",{"shape":"plane","size":14},{"color":"#1d1c1c","roughness":.55},(0,0,-.1))
s.env={"sky":"studio","ambient":.22,"background":"#262626","show_sky":False,"sun_strength":0}
s.camera(c.pos,c.t,c.lens)
s.light("Card",(-2,15,13),(0,0,0),24,16,7,"#ffffff"); s.light("Key",(-9,3,10),(0,0,0),17,5,5,"#fff4e8"); s.light("Side",(13,3,7),(0,0,0),12,2,9,"#eef4ff"); s.light("Front",(-3,-13,9),(0,0,0),8,8,2,"#fff2e2")
if __name__=="__main__": s.run("watch",*(int(v) for v in sys.argv[1:5]))
