"""Import Blender's own importer test files in Shapeword and in Blender, and compare what each made.

Blender keeps its importer test files (FBX, OBJ, STL, PLY, each with the reference dump Blender's
tests compare against) in https://projects.blender.org/blender/blender-test-data, folder io_tests.
Only that folder is needed (about 15 MB):

  git clone --filter=blob:none --no-checkout --depth 1 https://projects.blender.org/blender/blender-test-data.git
  cd blender-test-data
  git sparse-checkout set --no-cone /io_tests/fbx/ /io_tests/obj/ /io_tests/stl/ /io_tests/ply/
  git checkout && git lfs pull --include="io_tests/**"

(In Git Bash, set MSYS_NO_PATHCONV=1 first, or the leading slashes become Windows paths.)

Then:

  blender -b --factory-startup --python bench/blender_io.py -- blender DATA/io_tests --out bl.json
  python bench/blender_io.py shapeword path/to/shapeword.exe DATA/io_tests --out sw.json
  python bench/blender_io.py compare bl.json sw.json [--html report.html]

Shapeword's objects are not Blender's (an OBJ is split where its material changes, origins sit at the
middle of each shape, skinned meshes keep their bones as objects), so files are compared by what does
not depend on that: world-space triangles, bounds and surface area of all meshes, bone, camera and
light counts, the length of the longest animation and the set of base colors. Both sides import with default
options, at the first frame of the first animation (what each shows right after import). Where they
differ on an FBX file, Shapeword's shapes at rest are checked against fbx_spec.py, the format's own
answer: 'spec-match' means Shapeword has it right and Blender does not (or shows a pose).
"""
import json, math, os, struct, subprocess, sys, tempfile

FORMATS = ("fbx", "obj", "stl", "ply")


def test_files(root):
    out = []
    for fmt in FORMATS:
        d = os.path.join(root, fmt)
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            if f.lower().endswith("." + fmt):
                out.append((fmt, os.path.join(d, f)))
    return out


def tri_facts(tris):
    """tris: iterable of three (x, y, z) points in meters, world space."""
    n, area = 0, 0.0
    lo, hi = [math.inf] * 3, [-math.inf] * 3
    for a, b, c in tris:
        n += 1
        u = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
        v = (c[0] - a[0], c[1] - a[1], c[2] - a[2])
        cx, cy, cz = u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]
        area += 0.5 * math.sqrt(cx * cx + cy * cy + cz * cz)
        for p in (a, b, c):
            for i in range(3):
                lo[i] = min(lo[i], p[i])
                hi[i] = max(hi[i], p[i])
    if n == 0:
        return {"triangles": 0, "area": 0.0, "min": None, "max": None}
    return {"triangles": n, "area": area, "min": lo, "max": hi}


def color_hex(rgb):
    def srgb(c):
        c = max(0.0, min(1.0, c))
        return 12.92 * c if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055
    return "#" + "".join(f"{round(srgb(c) * 255):02x}" for c in rgb[:3])


# ---------------------------------------------------------------- Blender
def run_blender(root, out):
    import bpy

    results = {}
    for fmt, path in test_files(root):
        name = f"{fmt}/{os.path.basename(path)}"
        bpy.ops.wm.read_factory_settings(use_empty=True)
        try:
            if fmt == "fbx":
                bpy.ops.import_scene.fbx(filepath=path)
            elif fmt == "obj":
                bpy.ops.wm.obj_import(filepath=path)
            elif fmt == "stl":
                bpy.ops.wm.stl_import(filepath=path)
            else:
                bpy.ops.wm.ply_import(filepath=path)
        except Exception as e:  # noqa: BLE001 - a failed import is a result too
            results[name] = {"error": str(e).strip().splitlines()[-1][:300]}
            continue
        scene = bpy.context.scene
        # The length of the longest animation; then the scene at its first frame, as Shapeword shows a
        # file right after import (its first animation playing from time 0).
        end = 0.0
        fps = scene.render.fps / scene.render.fps_base
        for act in bpy.data.actions:
            r = act.curve_frame_range
            end = max(end, (r[1] - r[0]) / fps)
        scene.frame_set(scene.frame_start)
        dg = bpy.context.evaluated_depsgraph_get()

        tris, colors = [], set()
        bones = cameras = lights = 0
        for obj in bpy.data.objects:
            if obj.type == "ARMATURE":
                bones += len(obj.data.bones)
            elif obj.type == "CAMERA":
                cameras += 1
            elif obj.type == "LIGHT" and obj.data.type != "SUN":
                lights += 1
            elif obj.type == "MESH":
                ev = obj.evaluated_get(dg)
                me = ev.to_mesh()
                me.calc_loop_triangles()
                mw = ev.matrix_world
                co = [mw @ v.co for v in me.vertices]
                for lt in me.loop_triangles:
                    a, b, c = lt.vertices
                    tris.append((tuple(co[a]), tuple(co[b]), tuple(co[c])))
                ev.to_mesh_clear()
                for slot in obj.material_slots:
                    m = slot.material
                    if m is None:
                        continue
                    col = m.diffuse_color
                    if m.use_nodes and m.node_tree:
                        for n in m.node_tree.nodes:
                            if n.type == "BSDF_PRINCIPLED":
                                col = n.inputs["Base Color"].default_value
                                break
                    colors.add(color_hex(col))
        f = tri_facts(tris)
        f.update(bones=bones, cameras=cameras, lights=lights, animation=round(end, 3), colors=sorted(colors))
        results[name] = f
        print(name, f["triangles"], flush=True)
    with open(out, "w") as fh:
        json.dump(results, fh, indent=1)


# ---------------------------------------------------------------- Shapeword over MCP
def read_stl(path):
    with open(path, "rb") as fh:
        data = fh.read()
    if not data.lstrip().startswith(b"solid") or len(data) == 84 + 50 * struct.unpack_from("<I", data, 80)[0]:
        n = struct.unpack_from("<I", data, 80)[0]
        for i in range(n):
            v = struct.unpack_from("<12f", data, 84 + 50 * i)
            yield (v[3:6], v[6:9], v[9:12])
    else:
        pts = [tuple(map(float, line.split()[1:4])) for line in data.decode(errors="replace").splitlines()
               if line.strip().startswith("vertex")]
        for i in range(0, len(pts) - 2, 3):
            yield pts[i], pts[i + 1], pts[i + 2]


def run_shapeword(exe, root, out):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from ops import Shapeword

    work = os.path.join(tempfile.gettempdir(), "shapeword_blender_io")
    os.makedirs(work, exist_ok=True)
    stl = os.path.join(work, "all.stl")
    s = Shapeword(exe)
    s.start()
    results = {}
    for fmt, path in test_files(root):
        name = f"{fmt}/{os.path.basename(path)}"
        if fmt == "ply":
            results[name] = {"error": "Shapeword does not read PLY"}
            continue
        try:
            s.tool("clear_scene")
            if fmt == "fbx":
                r = s.tool("import_gltf", path=path)
            elif fmt == "stl":
                r = s.tool("import_mesh", path=path, scale=1)  # Blender reads STL as meters
            else:
                r = s.tool("import_mesh", path=path)
        except Exception as e:  # noqa: BLE001
            results[name] = {"error": str(e)[:300]}
            print(name, "error", flush=True)
            if s.p.poll() is not None:  # crashed: start again for the next file
                results[name]["error"] = "crashed: " + results[name]["error"]
                s.start()
            continue
        created = r.get("created", [])
        objs = s.tool("get_scene", names=created)["objects"] if created else []
        tris = []
        if any(o.get("triangles") for o in objs):
            if os.path.exists(stl):
                os.remove(stl)
            s.tool("export_mesh", path=stl, units="m", overwrite=True)
            tris = list(read_stl(stl))
        f = tri_facts(tris)
        if fmt == "fbx":
            # At rest too, with the FBX format's own answer (fbx_spec.py), for when Blender disagrees.
            import fbx_spec
            try:
                f["spec"] = fbx_spec.facts(path)
            except Exception as e:  # noqa: BLE001
                f["spec"] = {"error": str(e)}
            s.tool("clear_scene")
            s.tool("import_gltf", path=path, animation="none")
            if os.path.exists(stl):
                os.remove(stl)
            f["rest"] = None
            if tris:
                s.tool("export_mesh", path=stl, units="m", overwrite=True)
                f["rest"] = tri_facts(list(read_stl(stl)))
        f.update(bones=sum(1 for o in objs if o.get("kind") == "bone"),
                 cameras=sum(1 for o in objs if o.get("kind") == "camera"),
                 lights=sum(1 for o in objs if str(o.get("kind", "")).endswith("light")),
                 animation=round(max([c.get("length", 0.0) for c in r.get("clips", [])] or [0.0]), 3),
                 colors=sorted({o["color"] for o in objs if o.get("triangles") and "color" in o}))
        results[name] = f
        print(name, f["triangles"], flush=True)
    s.stop()
    with open(out, "w") as fh:
        json.dump(results, fh, indent=1)


# ---------------------------------------------------------------- comparison
def shape_diffs(w, b, area_only_and_bounds=False):
    """How two sets of facts differ in shape: triangles (unless left out), bounds and area."""
    diffs = []
    if not area_only_and_bounds and b["triangles"] != w["triangles"]:
        diffs.append(f"triangles {w['triangles']} vs {b['triangles']}")
    if b["triangles"] and w["triangles"]:
        size = max(max(hb - lb for hb, lb in zip(b["max"], b["min"])), 1e-9)
        off = max(max(abs(x - y) for x, y in zip(w["min"], b["min"])), max(abs(x - y) for x, y in zip(w["max"], b["max"])))
        if off > 1e-3 * size + 1e-6:
            fmt = lambda v: "[" + ", ".join(f"{x:.3f}" for x in v) + "]"
            diffs.append(f"bounds {fmt(w['min'])}..{fmt(w['max'])} vs {fmt(b['min'])}..{fmt(b['max'])}")
        if abs(w["area"] - b["area"]) > 5e-3 * b["area"] + 1e-9:
            diffs.append(f"area {w['area']:.4g} vs {b['area']:.4g} m2")
    return diffs


def compare(bl, sw):
    rows = []
    for name in sorted(set(bl) | set(sw)):
        b, w = bl.get(name, {"error": "missing"}), sw.get(name, {"error": "missing"})
        diffs = []
        if "error" in b or "error" in w:
            if "error" in w and "error" not in b:
                status = "unsupported" if "does not read" in w["error"] else "fail"
                diffs.append("Shapeword: " + w["error"])
            elif "error" in b and "error" not in w:
                status, _ = "blender-fails", diffs.append("Blender: " + b["error"])
            else:
                status = "both-fail"
                diffs.append(f"Blender: {b['error']}; Shapeword: {w['error']}")
            rows.append((name, status, diffs, b, w))
            continue
        diffs += shape_diffs(w, b)
        status = "match"
        spec, rest = w.get("spec"), w.get("rest")
        if diffs and spec and rest and "error" not in spec:
            # Shapeword's shapes at rest against the format's own answer: when they agree, the
            # difference is Blender's (or Blender shows the file posed by an animation).
            against = shape_diffs(rest, spec, area_only_and_bounds=True)
            if against:
                diffs.append("and from the FBX spec at rest: " + "; ".join(against))
            else:
                status = "spec-match"
                diffs = [d + " (Shapeword matches the FBX spec at rest)" for d in diffs]
        if abs(b["animation"] - w["animation"]) > 0.05:
            diffs.append(f"animation {w['animation']} vs {b['animation']} s")
        # Known and chosen differences, reported but not counted: FBX lights and cameras are skipped,
        # leaf bones that move nothing (Blender's '_end' bones) are dropped.
        notes = [f"{key} {w[key]} vs {b[key]}" for key in ("bones", "cameras", "lights") if b[key] != w[key]]
        if b["colors"] and set(w["colors"]) != set(b["colors"]):
            notes.append(f"colors {' '.join(w['colors'])} vs {' '.join(b['colors'])}")
        if diffs and status == "match":
            status = "differs"
        rows.append((name, status, diffs + notes, b, w))
    return rows


def write_html(rows, path):
    import html
    colors = {"match": "#d4edda", "spec-match": "#d1ecf1", "differs": "#fff3cd", "fail": "#f8d7da", "unsupported": "#e2e3e5",
              "blender-fails": "#d1ecf1", "both-fail": "#e2e3e5"}
    body = "".join(f"<tr style='background:{colors[s]}'><td>{html.escape(n)}</td><td>{s}</td>"
                   f"<td>{'<br>'.join(html.escape(d) for d in ds)}</td></tr>" for n, s, ds, _, _ in rows)
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("<html><head><meta charset='utf-8'><title>Shapeword vs Blender importers</title>"
                 "<style>body{font:14px sans-serif}td{padding:3px 8px;vertical-align:top}</style></head><body>"
                 "<h1>Shapeword vs Blender importers</h1><p>Shapeword value first, then Blender's.</p>"
                 f"<table><tr><th>File</th><th>Result</th><th>Differences</th></tr>{body}</table></body></html>")


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    out = argv[argv.index("--out") + 1] if "--out" in argv else None
    if argv[0] == "blender":
        run_blender(os.path.abspath(argv[1]), out or "bl_io.json")
    elif argv[0] == "shapeword":
        run_shapeword(argv[1], os.path.abspath(argv[2]), out or "sw_io.json")
    elif argv[0] == "compare":
        with open(argv[1]) as fb, open(argv[2]) as fw:
            rows = compare(json.load(fb), json.load(fw))
        counts = {}
        for name, status, diffs, _, _ in rows:
            counts[status] = counts.get(status, 0) + 1
            if status != "match" or diffs:
                print(f"{status:12} {name}: " + "; ".join(diffs))
        print(", ".join(f"{v} {k}" for k, v in sorted(counts.items())))
        if "--html" in argv:
            write_html(rows, argv[argv.index("--html") + 1])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
