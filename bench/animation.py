"""Animation benchmarks: rendering a moving scene to an H.264 .mp4, Shapeword against Blender (CPU).

  python bench/animation.py path/to/shapeword.exe path/to/blender.exe [--frames 48] [--samples 16]
         [--width 320] [--height 240] [--out results.json]

The scene (balls and boxes rolling, hopping and turning over a floor for two seconds, a fixed camera) is
built in Shapeword through MCP and exported as .glb for Blender, so both render the same keyframes.

- final: Shapeword render_image over the frames with motion_blur 0.5 and video true, against Cycles
  (CPU, the same samples, its adaptive sampling and denoiser, motion blur shutter 0.5, FFMPEG H.264).
- preview: Shapeword capture_view over the frames to .mp4, against Blender's Workbench engine
  (the solid viewport look) rendering the same frames to H.264.
Times are from the request to the finished .mp4, so they include each engine's per-frame scene setup.
"""
import json, os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from ops import Shapeword, WORK  # noqa: E402

FPS = 24


def build(sw):
    sw.tool("set_environment", sky="studio", ambient=1.0, sun_strength=4, sun_direction=[-0.5, -0.6, 0.6])
    sw.tool("create_primitive", shape="plane", name="Floor", size=30, color="#b9b4aa", roughness=0.8)
    colors = ["#d2452f", "#2f7ad2", "#e8b53a", "#3aa35b", "#8d4fc2", "#e07a2a"]
    for i in range(6):
        x = -5 + 2 * i
        name = f"Ball{i}" if i % 2 == 0 else f"Box{i}"
        if i % 2 == 0:
            sw.tool("create_primitive", shape="uv_sphere", name=name, radius=0.5, segments=48, rings=24,
                    location=[x, -2, 0.5], color=colors[i], roughness=0.3)
        else:
            sw.tool("create_primitive", shape="cube", name=name, size=0.9,
                    location=[x, -2, 0.45], color=colors[i], roughness=0.4)
        # across the floor and back up, hopping and turning: fast enough to blur
        sw.tool("set_keyframe", name=name, time=0, location=[x, -2, 0.5], rotation=[0, 0, 0])
        sw.tool("set_keyframe", name=name, time=1, location=[x + 0.6, 1, 1.5 + 0.3 * i], rotation=[0, 180, 90])
        sw.tool("set_keyframe", name=name, time=2, location=[x, 3, 0.5], rotation=[0, 360, 180])
    sw.tool("create_camera", name="Camera", location=[0, -14, 5], look_at=[0, 0, 1], lens=35, active=True)


def blender_animation(blender, glb, out, cfg):
    cfg = dict(cfg, glb=glb, out=out, ambient=1.0, sun_strength=4, lights={}, lens=35)
    cfg_path = out + ".json"
    json.dump(cfg, open(cfg_path, "w"))
    text = subprocess.run([blender, "-b", "--factory-startup", "--python", os.path.join(HERE, "blender_render.py"), "--", cfg_path],
                          capture_output=True, text=True).stdout
    m = re.search(r"RESULT (\{.*\})", text)
    if not m:
        raise RuntimeError("Blender failed:\n" + text[-2000:])
    return json.loads(m.group(1))


def main(argv):
    exe, blender = (os.path.abspath(a) for a in argv[:2])
    frames, samples, width, height, out = 48, 16, 320, 240, None
    i = 2
    while i < len(argv):
        if argv[i] == "--frames": frames = int(argv[i + 1]); i += 2
        elif argv[i] == "--samples": samples = int(argv[i + 1]); i += 2
        elif argv[i] == "--width": width = int(argv[i + 1]); i += 2
        elif argv[i] == "--height": height = int(argv[i + 1]); i += 2
        elif argv[i] == "--out": out = argv[i + 1]; i += 2
        else: i += 1
    os.makedirs(WORK, exist_ok=True)
    glb = os.path.join(WORK, "animation.glb")
    sw = Shapeword(exe)
    sw.start()
    build(sw)
    sw.tool("export_gltf", path=glb, overwrite=True)

    pattern = os.path.join(WORK, "anim_sw_####.png")
    t = time.perf_counter()
    final = sw.tool("render_image", path=pattern, width=width, height=height, samples=samples, frame_start=0,
                    frame_end=frames - 1, fps=FPS, motion_blur=0.5, video=True, overwrite=True)
    t_final = time.perf_counter() - t
    t = time.perf_counter()
    sw.tool("capture_view", view="camera", width=width, height=height, frame_start=0, frame_end=frames - 1, fps=FPS,
            path=os.path.join(WORK, "anim_sw_preview.mp4"), overwrite=True)
    t_preview = time.perf_counter() - t
    sw.stop()

    common = dict(width=width, height=height, samples=samples, frames=[0, frames - 1], fps=FPS)
    bl_final = blender_animation(blender, glb, os.path.join(WORK, "anim_bl_"), dict(common, motion_blur=0.5))
    bl_preview = blender_animation(blender, glb, os.path.join(WORK, "anim_bl_preview_"),
                                   dict(common, engine="BLENDER_WORKBENCH"))
    results = {"frames": frames, "samples": samples, "size": [width, height],
               "final": {"shapeword_s": round(t_final, 2), "blender_s": bl_final["total_s"], "blender_render_s": bl_final["render_s"],
                         "moments": final.get("motion_blur", {}).get("moments"), "video": final.get("video")},
               "preview": {"shapeword_s": round(t_preview, 2), "blender_s": bl_preview["total_s"],
                           "blender_render_s": bl_preview["render_s"]}}
    print(f"final   {frames} frames {width}x{height} {samples} spp, motion blur, mp4:  Shapeword {t_final:6.2f} s   "
          f"Cycles {bl_final['render_s']:6.2f} s (whole run {bl_final['total_s']:.2f} s)", flush=True)
    print(f"preview {frames} frames {width}x{height} to mp4:                 Shapeword {t_preview:6.2f} s   "
          f"Workbench {bl_preview['render_s']:6.2f} s (whole run {bl_preview['total_s']:.2f} s)", flush=True)
    if out:
        json.dump(results, open(out, "w"), indent=1)


if __name__ == "__main__":
    main(sys.argv[1:])
