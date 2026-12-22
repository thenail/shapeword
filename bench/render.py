"""Render benchmarks: Shapeword's path tracer against Blender Cycles (CPU) on the same scenes.

  python bench/render.py path/to/shapeword.exe path/to/shapeword_bench.exe path/to/blender.exe
         [--scenes bottle,room,rocks (or volumes)] [--samples 64,256] [--reference 1024] [--gpu] [--out results.json]

Each scene in bench/scenes is built in Shapeword through MCP, saved, and exported as .glb for Blender
(bench/blender_render.py matches lights, the studio surroundings and the camera). Then, for each engine:

- fixed: every pixel gets exactly N samples, no adaptive sampling, no denoiser: the tracers alone.
  Noise is the RMS difference (8-bit sRGB) from that engine's own reference render, and efficiency
  is 1 / (time x noise^2): noise falls with the square root of the samples, so it compares how long
  each needs for the same noise. 'efficiency vs Cycles' above 1 means Shapeword gets there sooner.
- default: each engine's own defaults at the largest N (adaptive sampling and its denoiser), for time
  and a side-by-side picture.
- the two references are also compared with each other, to check both engines rendered the same scene.

--gpu renders Shapeword's side on the graphics card (Vulkan; the references too); Cycles stays on the CPU.
"""
import json, math, os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from ops import Shapeword, WORK  # noqa: E402


def rms(a_path, b_path):
    from PIL import Image, ImageChops, ImageStat
    a = Image.open(a_path).convert("RGB")
    b = Image.open(b_path).convert("RGB")
    d = ImageChops.difference(a, b)
    return math.sqrt(sum(v * v for v in ImageStat.Stat(d).rms) / 3)


def mean_difference(a_path, b_path):
    from PIL import Image, ImageChops, ImageStat
    d = ImageChops.difference(Image.open(a_path).convert("RGB"), Image.open(b_path).convert("RGB"))
    return sum(ImageStat.Stat(d).mean) / 3


def side_by_side(left, right, out):
    from PIL import Image
    a, b = Image.open(left), Image.open(right)
    c = Image.new("RGB", (a.width + b.width, max(a.height, b.height)))
    c.paste(a, (0, 0))
    c.paste(b, (a.width, 0))
    c.save(out)


GPU = False


def shapeword_render(bench, scene_file, scene, samples, fixed, out):
    args = [bench, scene_file, "--samples", str(samples), "--width", str(scene["width"]), "--height", str(scene["height"]), "--out", out]
    if fixed:
        args += ["--fixed", "--raw"]
    if GPU:
        args += ["--gpu"]
    text = subprocess.run(args, capture_output=True, text=True, check=True).stdout
    if GPU and " on cpu" in text:
        print("  " + text.strip().splitlines()[-1], flush=True)
    return float(re.match(r"\s*([\d.]+) s", text).group(1))


def blender_render(blender, glb, scene, samples, fixed, out):
    cfg = dict(scene["blender"], glb=glb, out=out, width=scene["width"], height=scene["height"], samples=samples, fixed=fixed)
    cfg_path = out + ".json"
    json.dump(cfg, open(cfg_path, "w"))
    text = subprocess.run([blender, "-b", "--factory-startup", "--python", os.path.join(HERE, "blender_render.py"), "--", cfg_path],
                          capture_output=True, text=True).stdout
    m = re.search(r"RESULT (\{.*\})", text)
    if not m:
        raise RuntimeError("Blender failed:\n" + text[-2000:])
    return json.loads(m.group(1))["render_s"]


def main(argv):
    exe, bench, blender = (os.path.abspath(a) for a in argv[:3])
    names, samples, reference, out = ["bottle", "room", "rocks"], [64, 256], 1024, None
    i = 3
    while i < len(argv):
        if argv[i] == "--scenes": names = argv[i + 1].split(","); i += 2
        elif argv[i] == "--samples": samples = [int(s) for s in argv[i + 1].split(",")]; i += 2
        elif argv[i] == "--reference": reference = int(argv[i + 1]); i += 2
        elif argv[i] == "--out": out = argv[i + 1]; i += 2
        elif argv[i] == "--gpu":
            global GPU
            GPU = True
            i += 1
        else: i += 1
    os.makedirs(WORK, exist_ok=True)
    results = {}
    for name in names:
        scene = json.load(open(os.path.join(HERE, "scenes", name + ".json")))
        sw = Shapeword(exe)
        sw.start()
        for command, args in scene["commands"]:
            sw.tool(command, **args)
        scene_file = os.path.join(WORK, name + ".shapeword")
        glb = os.path.join(WORK, name + ".glb")
        sw.tool("save_scene", path=scene_file, overwrite=True)
        sw.tool("export_gltf", path=glb, overwrite=True)
        sw.stop()

        def png(engine, tag):
            return os.path.join(WORK, f"{name}_{engine}_{tag}.png")

        r = {"fixed": {}, "default": {}}
        ref_sw = png("shapeword", f"ref{reference}")
        ref_bl = png("blender", f"ref{reference}")
        r["reference_seconds"] = {"shapeword": shapeword_render(bench, scene_file, scene, reference, True, ref_sw),
                                  "blender": blender_render(blender, glb, scene, reference, True, ref_bl)}
        r["references_differ_by"] = round(mean_difference(ref_sw, ref_bl), 2)
        for n in samples:
            t_sw = shapeword_render(bench, scene_file, scene, n, True, png("shapeword", f"fixed{n}"))
            t_bl = blender_render(blender, glb, scene, n, True, png("blender", f"fixed{n}"))
            n_sw = rms(png("shapeword", f"fixed{n}"), ref_sw)
            n_bl = rms(png("blender", f"fixed{n}"), ref_bl)
            eff = (t_bl * n_bl ** 2) / max(1e-9, t_sw * n_sw ** 2)
            r["fixed"][n] = {"shapeword_s": t_sw, "blender_s": t_bl, "shapeword_noise": round(n_sw, 2),
                             "blender_noise": round(n_bl, 2), "efficiency_vs_cycles": round(eff, 2)}
            print(f"{name:7s} fixed {n:5d} spp  Shapeword {t_sw:7.2f} s noise {n_sw:5.2f}   Cycles {t_bl:7.2f} s noise {n_bl:5.2f}"
                  f"   efficiency vs Cycles {eff:5.2f}x", flush=True)
        n = max(samples)
        t_sw = shapeword_render(bench, scene_file, scene, n, False, png("shapeword", f"default{n}"))
        t_bl = blender_render(blender, glb, scene, n, False, png("blender", f"default{n}"))
        r["default"][n] = {"shapeword_s": t_sw, "blender_s": t_bl}
        side_by_side(png("shapeword", f"default{n}"), png("blender", f"default{n}"), os.path.join(WORK, f"{name}_compare.png"))
        print(f"{name:7s} default {n} spp  Shapeword {t_sw:7.2f} s   Cycles {t_bl:7.2f} s   "
              f"(references differ by {r['references_differ_by']} / 255 on average)", flush=True)
        results[name] = r
    if out:
        json.dump(results, open(out, "w"), indent=1)


if __name__ == "__main__":
    main(sys.argv[1:])
