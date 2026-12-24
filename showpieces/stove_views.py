"""Rooms, lamps, cameras, air arrows and labels for the views of stove.py.
python stove_views.py     puts the labels on the finished renders in out/ (needs Pillow)"""
import sys; from kit import *
SIZE={"room":(1200,1500),"side":(1700,1500),"front":(1700,1500),"exploded":(1500,2000)}
CAMS={"room":((-6.2,-27,9.6),(0,0,7.0),54),"side":((40,-7,10.2),(0,0,7.5),76),"front":((4,-40,10.2),(0,0,7.5),76),"exploded":((-20,-78,24),(2.6,0,11.9),72)}
COLD="#2f86d6"; WARM="#f0a51e"; SMOKE="#d8402a"; OUTGO="#8a4bb0"; ROOM="#35b5a2"
def studio(s,view):
    s.add("Backdrop",{"backdrop":30,"depth":9,"height":12,"radius":3},{"color":"#cbc7be","roughness":.95},(0,0,-7 if view=="exploded" else -.16),(0,0,90 if view=="side" else 0))
    s.env={"sky":"studio","ambient":.55,"background":"#cbc7be","show_sky":False,"sun_strength":0}
def flow(s,n,pts,color,side):
    """Air along points (across, height) in mm, just in front of the cut, with an arrow head."""
    f=(lambda p:(.09,p[0]*.01,p[1]*.01)) if side else (lambda p:(p[0]*.01,-.09,p[1]*.01))
    m={"color":color,"roughness":.6,"emission":color,"emission_strength":.35}; q=[f(p) for p in smooth(pts,6)]; q=[a for i,a in enumerate(q) if not i or math.dist(a,q[i-1])>.02]
    s.tube(n,q,.042,m,sides=10); a,b=q[-2],q[-1]; s.along(n+" head",[[0,0],[.12,0],[0,.26]],m,b,[v-u for u,v in zip(a,b)],r=0,seg=20)
def dress(s,view):
    s.camera(*CAMS.get(view,CAMS["room"]))
    if view=="room":
        s.env={"sky":"studio","ambient":.2,"background":"#6f7a72","show_sky":False,"sun_strength":0}
        s.box("Wall",[80,.4,34],{"color":"#66736b","roughness":.92},(0,5.2,17),bevel=0); s.box("Skirting",[80,.18,1.4],{"color":"#d8d3c6","roughness":.5},(0,4.91,.55),bevel=.03)
        for i in range(-16,17):
            c=("#a5794e","#b0855a","#9c7147","#ab8053")[(i*7)%4]; s.box("Floor board",[1.76,60,.3],{"color":c,"roughness":.42},(i*1.78,-20,-.31),bevel=.015)
        s.light("Window",(-24,-14,15),(0,0,6),150,14,14,"#dfe9ff"); s.light("Lamp",(14,-16,18),(0,0,6),30,6,6,"#ffdcb0")
        return
    studio(s,view)
    if view=="exploded": s.light("Key",(-34,-44,46),(0,0,12),420,18,18,"#fffaf2"); s.light("Fill",(34,-40,16),(0,0,12),230,14,24,"#eef3ff"); return
    if view=="side": s.light("Key",(30,-24,24),(0,0,6),170,12,12,"#fffaf2"); s.light("Fill",(30,18,10),(0,0,7),110,10,14,"#eef3ff")
    else: s.light("Key",(-24,-30,24),(0,0,6),170,12,12,"#fffaf2"); s.light("Fill",(24,-30,10),(0,0,7),110,10,14,"#eef3ff")
    F=lambda n,p,c:flow(s,n,p,c,view=="side")
    if view=="side":
        F("Cold air",[(150,20),(150,150),(150,285)],COLD); F("Primary air",[(130,317),(60,317),(5,325),(0,350),(0,400)],COLD); F("Second air",[(214,320),(214,480),(214,660)],WARM)
        for z in(624,694): F("Jet",[(205,z),(165,z),(110,z+4)],WARM)
        F("Air wash",[(-216,815),(-217,700),(-214,560),(-180,470)],WARM)
        F("Flame path",[(-30,600),(-70,690),(-150,735),(-155,775),(-110,796),(0,796),(100,798),(150,822),(120,845)],SMOKE); F("Riser",[(140,870),(140,960),(140,1070),(105,1104)],SMOKE); F("Out",[(0,882),(0,1000),(0,1250),(0,1500)],OUTGO)
        F("Room air",[(330,317),(255,317),(237,350),(237,600),(237,1000),(237,1220)],ROOM)
    else:
        for q in(-1,1): F("Down",[(q*88,1102),(q*132,1098),(q*140,1050),(q*140,950),(q*132,886),(q*45,884)],SMOKE); F("Room air",[(q*330,317),(q*255,317),(q*237,350),(q*237,700),(q*237,1220)],ROOM)
        F("Out",[(0,884),(0,1000),(0,1250),(0,1500)],OUTGO)
# labels: text, then the place it points at (x, y, height in mm), sorted by height on each side of the picture
R="right"; L="left"
LABELS={"side":[(L,"Curved ceramic glass door, 4 mm",(0,-238,600)),(L,"Air wash: warm air falls along the glass\nand keeps it clear",(9,-217,740)),(L,"Vermiculite baffle, then a steel deflector:\nthe flame path is folded twice",(0,-105,763)),(L,"Reeded glazed tiles, hung on hoops",(0,-255,1000)),(L,"Starting damper: opens the top chamber\nstraight to the flue for a cold start",(0,-84,1178)),(L,"Ash drawer",(0,-258,357)),(L,"One lever turns one valve plate:\nprimary, second and glass air",(0,-290,317)),(L,"Wood store, 29 cm birch",(-40,-120,180)),
 (R,"Flue, 150 mm",(0,75,1420)),(R,"Soapstone hot plate, 30 mm",(0,150,1147)),(R,"Hot air grille and room-air gap",(9,237,1080)),(R,"Soapstone core: smoke climbs at the back",(9,140,1000)),(R,"Second air, warmed in the back wall,\n24 jets above the fire",(9,150,694)),(R,"Vermiculite lining, 27 mm",(0,200,520)),(R,"Cast iron grate",(0,60,392)),(R,"Room air in",(9,300,317)),(R,"Air from outdoors, 80 mm pipe",(9,150,140))],
"front":[(L,"Top chamber",(-150,0,1102)),(L,"Smoke falls through both side channels\nand gives its heat to the stone",(-140,-9,1000)),(L,"Deflector",(-120,0,818)),(L,"Second-air jets",(-90,190,694)),(L,"Lining, a dry-laid set of loose plates",(-205,0,560)),(L,"Ash drawer",(-125,0,355)),
 (R,"Flue, 150 mm",(75,0,1420)),(R,"Tiled jacket, 540 mm across",(258,0,1050)),(R,"Middle channel, 130 mm: up to the flue",(9,-9,985)),(R,"Bottom chamber",(110,0,880)),(R,"Warm room air rises behind the tiles",(237,-9,660)),(R,"Grate, floor and air box",(60,0,392))],
"exploded":[(L,"8  Crown: cornice, grille, hot plate",(-250,-60,2900)),(L,"7  Flue collar and starting damper",(-76,0,2790)),(L,"6  Soapstone core, 3 rings",(-212,0,2335)),(L,"    Steel jacket and firebox roof",(-225,0,2150)),(L,"5  Deflector",(-190,0,1898)),(L,"    Vermiculite baffle",(-205,0,1722)),(L,"4  Lining with second-air jets",(-215,0,1300)),(L,"10  Door: curved glass\n      in two iron frames",(-486,-650,900)),(R,"3  Ash drawer",(940,-225,377)),(L,"1  Wood store and air pipe",(-262,0,-90)),(R,"Birch, 29 cm",(985,0,-100)),(L,"    Hearth slab",(-425,0,-330)),(L,"    Cap plate with sweeping lids",(-222,0,2624)),
 (R,"9  62 reeded tiles,\n     hung on hoops",(1078,0,1420)),(L,"    Firebox body, grate, floor",(-222,0,985)),(L,"2  Air valve plate and lever",(-217,0,170))]}
def project(view,p):
    w,h=SIZE[view]; pos,look,lens=CAMS[view]; f=norm([b-a for a,b in zip(pos,look)]); r=norm(cross(f,(0,0,1))); u=cross(r,f); d=[a*.01-b for a,b in zip(p,pos)]
    k=max(w,h)*lens/36/sum(a*b for a,b in zip(d,f))   # the lens spans the longer side
    return w/2+k*sum(a*b for a,b in zip(d,r)),h/2-k*sum(a*b for a,b in zip(d,u))
def label(view):
    from PIL import Image,ImageDraw,ImageFont
    im=Image.open(OUT/f"stove_{view}.png").convert("RGB"); assert im.size==SIZE[view]; g=ImageDraw.Draw(im); w,h=im.size
    font=ImageFont.truetype("arial.ttf",25); big=ImageFont.truetype("arialbd.ttf",38); INK="#22262a"
    title={"side":"Cut through, from the side","front":"Cut across, from the front","exploded":"Taken apart"}[view]; g.text((40,34),title,INK,big)
    for side in(L,R):
        E=sorted(((project(view,p),t) for q,t,p in LABELS[view] if q==side),key=lambda e:e[0][1]); y=100 if view!="exploded" else 110; ys=[]
        need=[31*(t.count("\n")+1)+16 for _,t in E]
        for ((_,py),t),n in zip(E,need): y=max(y,py-n/2); ys.append(y); y+=n
        over=ys[-1]+need[-1]-(h-(150 if view!="exploded" else 40))
        for i in range(len(ys)-1,-1,-1):   # push back up what ran past the bottom
            lim=(ys[i+1] if i<len(ys)-1 else h-(150 if view!="exploded" else 40))-need[i]; ys[i]=min(ys[i],lim)
        for ((px,py),t),y,n in zip(E,ys,need):
            tw=max(g.textlength(q,font) for q in t.split("\n")); x=40 if side==L else w-40-tw; g.multiline_text((x,y),t,INK,font,spacing=6); yy=y+(n-16)/2; ex=x+tw+10 if side==L else x-10
            kx=ex+18 if side==L else ex-18; g.line([(ex,yy),(kx,yy),(px,py)],"#ffffff",5); g.line([(ex,yy),(kx,yy),(px,py)],INK,2); g.ellipse((px-6,py-6,px+6,py+6),INK,"#ffffff",2)
    if view!="exploded":
        x=40; y=h-62
        for c,t in((COLD,"cold outdoor air"),(WARM,"preheated air"),(SMOKE,"flame and smoke"),(OUTGO,"out to the chimney"),(ROOM,"room air")): g.rounded_rectangle((x,y,x+44,y+14),7,c); g.text((x+56,y-9),t,INK,font); x+=56+g.textlength(t,font)+44
    im.save(OUT/f"stove_{view}_labels.png")
if __name__=="__main__":
    for v in sys.argv[1:] or LABELS: label(v)
