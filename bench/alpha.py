"""Cut-out benchmark: a tree whose crown is thousands of leaf cards, a PNG leaf with transparent
surroundings (alpha_mode mask), Shapeword against Blender (CPU).

  python bench/alpha.py path/to/shapeword.exe path/to/blender.exe [--leaves 4000] [--samples 64] [--out results.json]

A leaf picture is painted with numpy (a pointed oval with a midrib and veins, transparent around it),
put on a small plane and scattered over a hidden ball as the crown, tilted out from it, above a trunk
and a ground, and the scene is exported as .glb (the leaves share one mesh). Then:

- import: the .glb read into an empty scene, import_gltf against Blender's glTF importer.
- render: that imported scene at 640x480, render_image against Cycles (CPU, the same samples,
  adaptive sampling and denoising on both), and how far the two pictures are apart.
Needs numpy and Pillow.
"""
import json, os, re, subprocess, sys, time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from ops import Shapeword, WORK  # noqa: E402


def leaf(size=512):
    y, x = np.mgrid[0:size, 0:size].astype(np.float32) / (size - 1)
    u, v = x - 0.5, 1.0 - y  # across, and up from the stem
    half_width = 0.42 * np.maximum(np.sin(np.pi * np.clip(v, 0, 1)), 0) ** 0.8 * (1.0 - 0.35 * v)
    inside = np.clip((half_width - np.abs(u)) * size / 3.0, 0, 1) * (v > 0.02) * (v < 0.98)
    vein = np.exp(-(np.abs(u) * size / 2.5) ** 2) + 0.6 * np.exp(-(np.abs(np.sin((v - 1.6 * np.abs(u)) * 22.0)) * 6.0) ** 2) * (np.abs(u) < half_width * 0.9)
    shade = 0.75 + 0.25 * np.sin(u * 9.0) * np.cos(v * 7.0)
    color = np.stack([0.20 * shade, 0.45 * shade, 0.12 * shade], -1) + vein[..., None] * np.array([0.25, 0.25, 0.10])
    rgba = np.concatenate([np.clip(color, 0, 1), inside[..., None]], -1)
    path = os.path.join(WORK, "alpha_leaf.png")
    Image.fromarray((rgba * 255 + 0.5).astype(np.uint8), "RGBA").save(path)
    return path


def build(sw, leaf_png, leaves):
    sw.tool("set_environment", sky="studio", ambient=1.0, sun_strength=3, sun_direction=[-0.5, -0.7, 0.55])
    sw.tool("create_primitive", shape="plane", name="Ground", size=12, color="#7a6a50", roughness=1)
    sw.tool("create_primitive", shape="cylinder", name="Trunk", radius=0.12, depth=2.0, location=[0, 0, 1.0], color="#5a4030", roughness=0.9)
    sw.tool("create_primitive", shape="uv_sphere", name="Crown", radius=1.1, location=[0, 0, 2.6])
    sw.tool("create_primitive", shape="plane", name="Leaf", size=0.22, rotation=[65, 0, 0], location=[0, 0, -5])
    sw.tool("set_material", name="Leaf", image=leaf_png, image_mapping="fit", roughness=0.6)
    sw.tool("scatter_objects", source="Leaf", target="Crown", count=leaves, max_slope=180, align_to_normal=True,
            uncovered_only=False, avoid_objects=False, scale_range=[0.7, 1.3], hide_source=True)
    sw.tool("delete_objects", names=["Crown"])
    sw.tool("create_camera", name="Camera", location=[4.4, -6.4, 2.6], look_at=[0, 0, 2.0], lens=40, active=True)


def blender(blender_exe, glb, out, width, height, samples):
    cfg = dict(glb=glb, out=out, width=width, height=height, samples=samples, ambient=1.0, sun_strength=3, lights={}, lens=40)
    cfg_path = out + ".json"
    json.dump(cfg, open(cfg_path, "w"))
    text = subprocess.run([blender_exe, "-b", "--factory-startup", "--python", os.path.join(HERE, "blender_render.py"), "--", cfg_path],
                          capture_output=True, text=True).stdout
    m = re.search(r"RESULT (\{.*\})", text)
    if not m:
        raise RuntimeError("Blender failed:\n" + text[-2000:])
    return json.loads(m.group(1))


def main(argv):
    exe, blender_exe = (os.path.abspath(a) for a in argv[:2])
    leaves, samples, width, height, out = 4000, 64, 640, 480, None
    i = 2
    while i < len(argv):
        if argv[i] == "--leaves": leaves = int(argv[i + 1]); i += 2
        elif argv[i] == "--samples": samples = int(argv[i + 1]); i += 2
        elif argv[i] == "--out": out = argv[i + 1]; i += 2
        else: i += 1
    os.makedirs(WORK, exist_ok=True)
    glb = os.path.join(WORK, "alpha.glb")
    sw = Shapeword(exe)
    sw.start()
    build(sw, leaf(), leaves)
    placed = sw.tool("get_scene", summary=True)["object_count"]
    sw.tool("export_gltf", path=glb, overwrite=True)
    sw.stop()

    sw = Shapeword(exe)
    sw.start()
    t = time.perf_counter()
    sw.tool("import_gltf", path=glb)
    t_import = time.perf_counter() - t
    sw.tool("set_environment", sky="studio", ambient=1.0, sun_strength=3, sun_direction=[-0.5, -0.7, 0.55])
    sw.tool("create_camera", name="View", location=[4.4, -6.4, 2.6], look_at=[0, 0, 2.0], lens=40, active=True)
    png_sw = os.path.join(WORK, "alpha_shapeword.png")
    t = time.perf_counter()
    sw.tool("render_image", path=png_sw, width=width, height=height, samples=samples, overwrite=True)
    t_render = time.perf_counter() - t
    sw.stop()

    png_bl = os.path.join(WORK, "alpha_blender.png")
    bl = blender(blender_exe, glb, png_bl, width, height, samples)
    a = np.asarray(Image.open(png_sw).convert("RGB"), np.float32)
    b = np.asarray(Image.open(png_bl).convert("RGB"), np.float32)
    apart = float(np.abs(a - b).mean())
    side = Image.new("RGB", (2 * width, height))
    side.paste(Image.open(png_sw), (0, 0))
    side.paste(Image.open(png_bl), (width, 0))
    side.save(os.path.join(WORK, "alpha_compare.png"))
    results = {"objects": placed, "samples": samples, "import": {"shapeword_s": round(t_import, 3), "blender_s": bl["import_s"]},
               "render": {"shapeword_s": round(t_render, 2), "blender_s": bl["render_s"], "apart": round(apart, 2)}}
    print(f"import  tree of {placed} objects (leaf cards cut out of a PNG):  Shapeword {t_import:6.3f} s   Blender {bl['import_s']:6.3f} s", flush=True)
    print(f"render  {width}x{height}, {samples} spp:                    Shapeword {t_render:6.2f} s   Cycles  {bl['render_s']:6.2f} s"
          f"   (pictures {apart:.1f} / 255 apart on average)", flush=True)
    if out:
        json.dump(results, open(out, "w"), indent=1)


if __name__ == "__main__":
    main(sys.argv[1:])
