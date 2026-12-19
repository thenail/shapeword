# Render a Shapeword glTF export in Blender Cycles with settings matched to Shapeword's render_image.
# usage: blender -b --factory-startup --python blender_render.py -- <settings.json>
import json, math, sys, time
import bpy

t_start = time.perf_counter()
cfg = json.load(open(sys.argv[sys.argv.index("--") + 1]))
LIGHT_SCALE = 0.2 * math.pi  # Shapeword's lamp and sun units are this fraction of Blender's

bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete()
bpy.ops.import_scene.gltf(filepath=cfg["glb"])
t_imported = time.perf_counter()

scene = bpy.context.scene
if cfg.get("lift"):  # raise everything except the named supports, to test coplanar contact
    keep = set(cfg.get("lift_keep", []))
    for obj in scene.objects:
        if obj.parent is None and obj.name.split(".")[0] not in keep and obj.type == "MESH":
            obj.location.z += cfg["lift"]
for obj in scene.objects:
    if obj.type == "LIGHT":
        light = obj.data
        base = obj.name.split(".")[0]
        area = obj.get("shapeword_area_light")
        if area is not None:  # exported as a stand-in spot: make it the real rectangle again
            light.type = "AREA"
            light = obj.data
            light.shape = "RECTANGLE"
            light.size = float(area["size_x"])
            light.size_y = float(area["size_y"])
            light.energy = float(area["power"]) * LIGHT_SCALE
            continue
        if light.type == "SUN":
            light.energy = cfg["sun_strength"] * LIGHT_SCALE
            light.angle = math.radians(1.5)
        else:
            power = cfg["lights"].get(base)
            if power is None:
                print("unknown light", obj.name)
                continue
            light.energy = power * LIGHT_SCALE
            light.shadow_soft_size = 0.1
    if obj.type == "CAMERA":
        scene.camera = obj
        if "lens" in cfg:
            obj.data.lens = cfg["lens"]
            obj.data.sensor_width = 36.0
            obj.data.sensor_fit = "AUTO"
        if cfg.get("focus_distance"):
            obj.data.dof.use_dof = True
            obj.data.dof.focus_distance = cfg["focus_distance"]
            obj.data.dof.aperture_fstop = cfg["fstop"]

# Shapeword's studio: a floor / horizon / sky gradient, scaled by ambient; the camera sees the
# plain background color.
world = bpy.data.worlds.new("Studio")
scene.world = world
world.use_nodes = True
nt = world.node_tree
nt.nodes.clear()
coord = nt.nodes.new("ShaderNodeTexCoord")
sep = nt.nodes.new("ShaderNodeSeparateXYZ")
ramp = nt.nodes.new("ShaderNodeValToRGB")
mapr = nt.nodes.new("ShaderNodeMapRange")
mapr.inputs["From Min"].default_value = -1.0
mapr.inputs["From Max"].default_value = 1.0
studio = nt.nodes.new("ShaderNodeBackground")
plain = nt.nodes.new("ShaderNodeBackground")
path = nt.nodes.new("ShaderNodeLightPath")
mix = nt.nodes.new("ShaderNodeMixShader")
out = nt.nodes.new("ShaderNodeOutputWorld")
r = ramp.color_ramp
r.interpolation = "EASE"
r.elements[0].position = 0.425
r.elements[0].color = (0.16, 0.155, 0.15, 1)
r.elements[1].position = 0.575
r.elements[1].color = (0.55, 0.60, 0.68, 1)
mid = r.elements.new(0.5)
mid.color = (0.85, 0.85, 0.85, 1)
studio.inputs["Strength"].default_value = cfg["ambient"]
plain.inputs["Color"].default_value = (0.0222, 0.0222, 0.0222, 1)  # #292929
nt.links.new(coord.outputs["Generated"], sep.inputs[0])
nt.links.new(sep.outputs["Z"], mapr.inputs["Value"])
nt.links.new(mapr.outputs["Result"], ramp.inputs["Fac"])
nt.links.new(ramp.outputs["Color"], studio.inputs["Color"])
nt.links.new(path.outputs["Is Camera Ray"], mix.inputs["Fac"])
nt.links.new(studio.outputs[0], mix.inputs[1])
nt.links.new(plain.outputs[0], mix.inputs[2])
nt.links.new(mix.outputs[0], out.inputs["Surface"])

if cfg.get("fog"):  # Shapeword's fog: a scattering volume filling the box around meshes and lamp positions
    import mathutils
    lo = [1e30] * 3
    hi = [-1e30] * 3
    def grow(p):
        for k in range(3):
            lo[k] = min(lo[k], p[k]); hi[k] = max(hi[k], p[k])
    for obj in scene.objects:
        if obj.type == "MESH" and not obj.hide_render:
            for c in obj.bound_box:
                grow(obj.matrix_world @ mathutils.Vector(c))
        elif obj.type == "LIGHT":
            grow(obj.matrix_world.translation)
    bpy.ops.mesh.primitive_cube_add(location=[(lo[k] + hi[k]) / 2 for k in range(3)])
    box = bpy.context.active_object
    box.name = "Fog"
    box.scale = [max(hi[k] - lo[k], 1e-4) / 2 for k in range(3)]
    fm = bpy.data.materials.new("Fog")
    fm.use_nodes = True
    fnt = fm.node_tree
    fnt.nodes.clear()
    vs = fnt.nodes.new("ShaderNodeVolumeScatter")
    vs.inputs["Density"].default_value = cfg["fog"]
    vs.inputs["Color"].default_value = (*cfg.get("fog_color", [1, 1, 1]), 1)
    if "Anisotropy" in vs.inputs:
        vs.inputs["Anisotropy"].default_value = cfg.get("fog_anisotropy", 0.0)
    if cfg.get("fog_height"):  # thinning with height: fog * exp(-max(z, 0) / height)
        geo = fnt.nodes.new("ShaderNodeNewGeometry")
        sz = fnt.nodes.new("ShaderNodeSeparateXYZ")
        above = fnt.nodes.new("ShaderNodeMath"); above.operation = "MAXIMUM"; above.inputs[1].default_value = 0.0
        scale = fnt.nodes.new("ShaderNodeMath"); scale.operation = "MULTIPLY"; scale.inputs[1].default_value = -1.0 / cfg["fog_height"]
        ex = fnt.nodes.new("ShaderNodeMath"); ex.operation = "EXPONENT"
        times = fnt.nodes.new("ShaderNodeMath"); times.operation = "MULTIPLY"; times.inputs[1].default_value = cfg["fog"]
        fnt.links.new(geo.outputs["Position"], sz.inputs[0])
        fnt.links.new(sz.outputs["Z"], above.inputs[0])
        fnt.links.new(above.outputs[0], scale.inputs[0])
        fnt.links.new(scale.outputs[0], ex.inputs[0])
        fnt.links.new(ex.outputs[0], times.inputs[0])
        fnt.links.new(times.outputs[0], vs.inputs["Density"])
    fo = fnt.nodes.new("ShaderNodeOutputMaterial")
    fnt.links.new(vs.outputs[0], fo.inputs["Volume"])
    box.data.materials.append(fm)
    scene.cycles.volume_bounces = cfg.get("volume_bounces", 0)

for obj in scene.objects:  # volumes: glTF has none, so the cfg names the objects
    vol = cfg.get("volumes", {}).get(obj.name.split(".")[0])
    if vol and obj.type == "MESH":
        for slot in obj.material_slots:
            mnt = slot.material.node_tree
            pv = mnt.nodes.new("ShaderNodeVolumePrincipled")
            pv.inputs["Density"].default_value = vol["density"]
            pv.inputs["Color"].default_value = (*vol.get("color", [1, 1, 1]), 1)
            pv.inputs["Anisotropy"].default_value = vol.get("anisotropy", 0.0)
            if vol.get("emission"):
                pv.inputs["Emission Color"].default_value = (*vol["emission"], 1)
                pv.inputs["Emission Strength"].default_value = vol.get("strength", 1.0)
            mo = next(nd for nd in mnt.nodes if nd.type == "OUTPUT_MATERIAL")
            if not vol.get("glass"):  # only the inside shows
                for link in list(mo.inputs["Surface"].links):
                    mnt.links.remove(link)
            mnt.links.new(pv.outputs[0], mo.inputs["Volume"])
    if cfg.get("volumes"):
        scene.cycles.volume_bounces = cfg.get("volume_bounces", 0)

for obj in scene.objects:  # subsurface: glTF has none, so the cfg names the objects
    sss = cfg.get("subsurface", {}).get(obj.name.split(".")[0])
    if sss and obj.type == "MESH":
        for slot in obj.material_slots:
            bsdf = next(nd for nd in slot.material.node_tree.nodes if nd.type == "BSDF_PRINCIPLED")
            bsdf.subsurface_method = "RANDOM_WALK"
            bsdf.inputs["Subsurface Weight"].default_value = sss[0]
            bsdf.inputs["Subsurface Radius"].default_value = (1.0, 1.0, 1.0)
            bsdf.inputs["Subsurface Scale"].default_value = sss[1]

scene.render.engine = cfg.get("engine", "CYCLES")
scene.cycles.device = "CPU"
scene.cycles.samples = cfg["samples"]
# "fixed": every pixel gets every sample and nothing is denoised, to compare the tracers alone.
scene.cycles.use_adaptive_sampling = not cfg.get("fixed", False)
scene.cycles.use_denoising = not cfg.get("fixed", False)
scene.cycles.seed = cfg.get("seed", 0)
scene.render.resolution_x = cfg["width"]
scene.render.resolution_y = cfg["height"]
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.render.image_settings.file_format = "PNG"
scene.render.filepath = cfg["out"]

if cfg.get("frames"):  # an animation: frames at fps, optionally motion blurred, into an H.264 .mp4
    scene.frame_start, scene.frame_end = cfg["frames"]
    scene.render.fps = int(cfg.get("fps", 24))
    scene.render.fps_base = 1.0
    scene.render.use_motion_blur = cfg.get("motion_blur", 0) > 0
    scene.render.motion_blur_shutter = cfg.get("motion_blur", 0.5) or 0.5
    if scene.render.engine == "BLENDER_EEVEE_NEXT" or scene.render.engine == "BLENDER_EEVEE":
        scene.eevee.taa_render_samples = cfg["samples"]
    if hasattr(scene.render.image_settings, "media_type"):  # Blender 5: pick video before the format
        scene.render.image_settings.media_type = "VIDEO"
    scene.render.image_settings.file_format = "FFMPEG"
    scene.render.ffmpeg.format = "MPEG4"
    scene.render.ffmpeg.codec = "H264"
    scene.render.ffmpeg.constant_rate_factor = "MEDIUM"
    scene.render.filepath = cfg["out"]
    print("FRAMES", scene.frame_start, scene.frame_end)

t_render = time.perf_counter()
if cfg.get("frames"):
    bpy.ops.render.render(animation=True)
else:
    bpy.ops.render.render(write_still=True)
t_done = time.perf_counter()
print("RESULT", json.dumps({"import_s": round(t_imported - t_start, 2), "render_s": round(t_done - t_render, 2),
                            "total_s": round(t_done - t_start, 2), "samples": cfg["samples"],
                            "threads": scene.render.threads}))
