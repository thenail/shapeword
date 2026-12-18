"""Texture map benchmarks: a scene with color, normal, roughness, metallic, occlusion and emission maps,
Shapeword against Blender (CPU).

  python bench/maps.py path/to/shapeword.exe path/to/blender.exe [--size 2048] [--samples 64] [--out results.json]

Five pictures of `size` pixels (painted metal panels with grooves and rivets, worn edges, glowing
strips) are made with numpy, laid on a ball (UVs from uv_project sphere) and tiled on a floor with
set_material, and the scene is exported as .glb. Then:

- import: the .glb read into an empty scene, import_gltf against Blender's glTF importer.
- render: that imported scene at 640x480, render_image against Cycles (CPU, the same samples, both
  with adaptive sampling and denoising), and how far the two pictures are apart.
Needs numpy and Pillow.
"""
import json, os, re, subprocess, sys, time

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from ops import Shapeword, WORK  # noqa: E402


def maps(size):
    """The five pictures, as files in WORK. Returns their paths."""
    y, x = np.mgrid[0:size, 0:size].astype(np.float32) / size
    rng = np.random.default_rng(7)
    panels = 4
    px, py = (x * panels) % 1.0, (y * panels) % 1.0
    edge = np.minimum(np.minimum(px, 1 - px), np.minimum(py, 1 - py))  # distance to the panel's border
    groove = np.clip(edge / 0.012, 0, 1)  # 0 in the groove between panels
    # rivets in each panel's corners
    rx, ry = np.minimum(px, 1 - px), np.minimum(py, 1 - py)
    rivet = np.clip(1 - np.hypot(rx - 0.06, ry - 0.06) / 0.025, 0, 1)
    noise = rng.random((size // 16, size // 16)).astype(np.float32)
    grain = np.array(Image.fromarray((noise * 255).astype(np.uint8)).resize((size, size), Image.BICUBIC), dtype=np.float32) / 255
    height = 0.6 * groove + 0.5 * np.sqrt(rivet) + 0.04 * grain
    wear = np.clip((0.03 - edge) / 0.03, 0, 1) * (grain > 0.45)  # paint worn off along the edges: bare metal

    paint = np.array([0.18, 0.36, 0.52], np.float32)
    metal = np.array([0.62, 0.62, 0.64], np.float32)
    color = paint * (0.85 + 0.3 * grain)[..., None]
    color = color * (1 - wear[..., None]) + metal * wear[..., None]
    color = color * (0.35 + 0.65 * groove)[..., None]
    dx = np.gradient(height, axis=1) * size / panels * 0.08
    dy = np.gradient(height, axis=0) * size / panels * 0.08
    normal = np.stack([-dx, dy, np.ones_like(dx)], -1)  # green up the picture (rows run down)
    normal /= np.linalg.norm(normal, axis=-1, keepdims=True)
    roughness = 0.35 + 0.3 * grain - 0.2 * wear + 0.3 * (1 - groove)
    metallic = wear
    occlusion = 0.4 + 0.6 * groove
    glow_strip = ((py > 0.45) & (py < 0.5) & (px > 0.2) & (px < 0.8)).astype(np.float32)
    emission = glow_strip[..., None] * np.array([1.0, 0.55, 0.15], np.float32)

    def save(name, rgb, srgb):
        rgb = np.clip(rgb, 0, 1)
        if srgb:
            rgb = np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * np.power(rgb, 1 / 2.4) - 0.055)
        if rgb.ndim == 2:
            rgb = np.repeat(rgb[..., None], 3, -1)
        path = os.path.join(WORK, f"maps_{name}.png")
        Image.fromarray((rgb * 255 + 0.5).astype(np.uint8)).save(path)
        return path

    return {"image": save("color", color, True), "normal_map": save("normal", normal * 0.5 + 0.5, False),
            "roughness_map": save("roughness", roughness, False), "metallic_map": save("metallic", metallic, False),
            "occlusion_map": save("occlusion", occlusion, False), "emission_map": save("emission", emission, True)}


def build(sw, files):
    sw.tool("set_environment", sky="studio", ambient=1.0, sun_strength=3, sun_direction=[-0.5, -0.7, 0.55])
    sw.tool("create_primitive", shape="plane", name="Floor", size=12, roughness=1)
    sw.tool("set_material", name="Floor", image_mapping="tile", image_scale=3, **files)
    sw.tool("create_primitive", shape="uv_sphere", name="Ball", radius=1.2, segments=128, rings=64, location=[0, 0, 1.2])
    sw.tool("add_modifier", name="Ball", type="uv_project", projection="sphere")
    sw.tool("set_material", name="Ball", emission_strength=6, **files)
    sw.tool("create_camera", name="Camera", location=[3.2, -5.2, 2.6], look_at=[0, 0, 0.9], lens=40, active=True)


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
    size, samples, width, height, out = 2048, 64, 640, 480, None
    i = 2
    while i < len(argv):
        if argv[i] == "--size": size = int(argv[i + 1]); i += 2
        elif argv[i] == "--samples": samples = int(argv[i + 1]); i += 2
        elif argv[i] == "--out": out = argv[i + 1]; i += 2
        else: i += 1
    os.makedirs(WORK, exist_ok=True)
    files = maps(size)
    glb = os.path.join(WORK, "maps.glb")
    sw = Shapeword(exe)
    sw.start()
    build(sw, files)
    sw.tool("export_gltf", path=glb, overwrite=True)
    sw.stop()

    sw = Shapeword(exe)
    sw.start()
    t = time.perf_counter()
    sw.tool("import_gltf", path=glb)
    t_import = time.perf_counter() - t
    sw.tool("set_environment", sky="studio", ambient=1.0, sun_strength=3, sun_direction=[-0.5, -0.7, 0.55])
    sw.tool("create_camera", name="View", location=[3.2, -5.2, 2.6], look_at=[0, 0, 0.9], lens=40, active=True)
    png_sw = os.path.join(WORK, "maps_shapeword.png")
    t = time.perf_counter()
    sw.tool("render_image", path=png_sw, width=width, height=height, samples=samples, overwrite=True)
    t_render = time.perf_counter() - t
    sw.stop()

    png_bl = os.path.join(WORK, "maps_blender.png")
    bl = blender(blender_exe, glb, png_bl, width, height, samples)
    a = np.asarray(Image.open(png_sw).convert("RGB"), np.float32)
    b = np.asarray(Image.open(png_bl).convert("RGB"), np.float32)
    apart = float(np.abs(a - b).mean())
    side = Image.new("RGB", (2 * width, height))
    side.paste(Image.open(png_sw), (0, 0))
    side.paste(Image.open(png_bl), (width, 0))
    side.save(os.path.join(WORK, "maps_compare.png"))
    results = {"size": size, "samples": samples, "import": {"shapeword_s": round(t_import, 3), "blender_s": bl["import_s"]},
               "render": {"shapeword_s": round(t_render, 2), "blender_s": bl["render_s"], "apart": round(apart, 2)}}
    print(f"import  5 maps of {size}x{size}, 16k-triangle ball:  Shapeword {t_import:6.3f} s   Blender {bl['import_s']:6.3f} s", flush=True)
    print(f"render  {width}x{height}, {samples} spp:               Shapeword {t_render:6.2f} s   Cycles  {bl['render_s']:6.2f} s"
          f"   (pictures {apart:.1f} / 255 apart on average)", flush=True)
    if out:
        json.dump(results, open(out, "w"), indent=1)


if __name__ == "__main__":
    main(sys.argv[1:])
