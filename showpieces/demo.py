"""Writes the models into the browser demo as build steps (wasm/demo/scenes), and the demo's pictures from renders/.
python demo.py [model ...]  needs Pillow
python demo.py animation    makes out/robot-build.gif and .webp instead: the robot from the feet up"""
import json,subprocess,sys
from pathlib import Path
from PIL import Image
ARGS=sys.argv[1:]; sys.argv=sys.argv[:1]   # the models read sys.argv too
from kit import EXE,HERE,OUT
DEMO=HERE.parent/"wasm/demo"; MODELS=("robot","noodlebar","seascape","lander","watch","camera","synth","monk"); SETTING=("Backdrop","Surroundings","Backdrop glow","Street")

def setting(o): return {k:v for k,v in o.items() if "light" in v or "camera" in v or k in SETTING}
def height(o,k):
    """About how high up a part of the robot sits; the dome goes on last."""
    m=o[k].get("make",{}); z=o[k]["location"][2]; r=o[k].get("rotation",[0,0,0])
    if abs(r[0])+abs(r[1])<1:
        if "lathe" in m: z+=sum(p[1] for p in m["lathe"])/len(m["lathe"])
        if "tube" in m: z+=sum(p[2] for p in m["tube"])/len(m["tube"])
    return z+(1 if k.startswith("Dome") else 0)
def light_synth(o):
    """The synthesizer with fewer faces, and the order to build it in: room, case, plates, controls, cables."""
    for k,v in o.items():
        m=v.get("make",{})
        if k.startswith("Cable") and "tube" in m: p=m["tube"]; m["tube"]=p[:-1:4]+[p[-1]]; m["sides"]=10
        if "lathe" in m: m["segments"]=min(m["segments"],20)
        if (k.startswith(("Knob","Fader line")) or k.endswith("plate")) and "bevel" in m: m["bevel"]=0
        if k.startswith("Knob rim"): m["extrusion"]=m["extrusion"][::2]
    return lambda k:0 if k.startswith(("Desk","Wall")) else 1 if k.startswith(("Left side","Right side","Case","Side bolt","Light strip","Bottom lip","Top rail","Behind")) else 2 if k.endswith("plate") else 4 if k.startswith(("Cable","Plug")) else 3
def split(k,n): size=-(-len(k)//n); return [k[i:i+size] for i in range(0,len(k),size)]
def apply(o,names=(),**more): return {"tool":"apply_scene","arguments":{"objects":{**more.pop("first",{}),**{x:o[x] for x in names}},**more,"capture":False}}

def write(n,d):
    t=json.dumps(d,separators=(",",":")); assert ":/" not in t, "a path of this computer is in the scene"
    (DEMO/"scenes"/f"{n}.json").write_text(t,encoding="utf-8")
    im=Image.open(HERE/"renders"/f"{n}.jpg"); w,h=im.size; e=(h-w*140/224)/2; x=max(0,-e*224/140/2); e=max(0,e)   # a wide picture loses its sides instead
    im.resize((1024,1024*h//w),Image.LANCZOS).save(DEMO/"pictures"/f"{n}.jpg",quality=84)
    im.crop((int(x),int(e),int(w-x),int(h-e))).resize((224,140),Image.LANCZOS).save(DEMO/"pictures"/f"{n}_small.jpg",quality=84)

def steps(n):
    if n=="seascape": return write(n,__import__(n).demo(DEMO/"scenes"))   # python seascape.py first
    if n=="monk": return write(n,__import__("monk_demo").demo(DEMO/"scenes"))   # python monk.py first
    s=__import__(n).s; o=json.loads(json.dumps(s.o)); first=setting(o); k=[x for x in o if x not in first]; files={}
    if n=="robot": k.sort(key=lambda x:height(o,x))
    if n=="synth": k.sort(key=light_synth(o))
    o["Camera"]["camera"]["lens"]*={"robot":.8,"lander":.92}.get(n,.88)   # the demo's view is wider than the picture
    if n=="noodlebar": o["Roof"]["material"]["color"]="#3e4149"   # its light is brighter than the night, and the sign must stand out
    for v in o.values():
        t=v.get("material") or {}
        for f in("image","emission_map"):
            if f in t: a=Path(t[f]); t[f]=files[a]=f"{n}_{a.stem}.jpg"
    for a,b in files.items(): Image.open(a).convert("RGB").save(DEMO/"scenes"/b,quality=88)
    g=split(k,9); d={"steps":[apply(o,g[0],first=first,environment=s.env)]+[apply(o,x) for x in g[1:]]}
    if files: d["files"]=sorted(files.values())
    write(n,d)

def animation():
    import robot; o=robot.s.o; first=setting(o); st=[apply(o,first=first,environment=robot.s.env)]; A=OUT/"frames"; A.mkdir(parents=True,exist_ok=True)
    for i,x in enumerate(split(sorted((k for k in o if k not in first),key=lambda k:height(o,k)),18)):
        st+=[apply(o,x),{"tool":"capture_view","arguments":{"view":"camera","width":1280,"height":960},"save_image":f"s{i:02}.png"}]
    (A/"steps.json").write_text(json.dumps({"steps":st})); subprocess.run([str(EXE),"--run",str(A/"steps.json"),"--out",str(A)],check=True,stdout=subprocess.DEVNULL)
    F=[Image.open(f).convert("RGB").resize((640,480),Image.LANCZOS) for f in sorted(A.glob("s[0-9][0-9].png"))]; k=dict(save_all=True,duration=[450]*(len(F)-1)+[3000],loop=0)
    F[0].save(OUT/"robot-build.webp",append_images=F[1:],quality=82,method=6,**k)
    P=F[-1].quantize(255); G=[f.quantize(palette=P,dither=Image.Dither.FLOYDSTEINBERG) for f in F]; G[0].save(OUT/"robot-build.gif",append_images=G[1:],**k)

if __name__=="__main__":
    if ARGS==["animation"]: animation()
    else:
        for n in ARGS or MODELS: steps(n)
