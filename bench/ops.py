"""Modeling benchmarks, the same workloads in Shapeword and in Blender.

  python bench/ops.py shapeword path/to/shapeword.exe [--repeat N] [--out results.json]
  blender -b --factory-startup --python bench/ops.py -- blender [--repeat N] [--out results.json]

Shapeword is driven over MCP, as an AI client drives it, so each time includes the JSON round trip
(well under a millisecond). Blender runs the same operations through bpy without a window; modifier
results are timed by evaluating the dependency graph. Every case runs on a fresh scene and reports the
median of --repeat runs (default 3) in seconds, with the triangle count of the result so the two sides
can be checked for doing the same work.
"""
import json, math, os, statistics, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))


def ray_directions(n):
    """n directions spread evenly over a sphere (a Fibonacci spiral), the same on both sides."""
    out = []
    for i in range(n):
        z = 1 - 2 * (i + 0.5) / n
        r = math.sqrt(1 - z * z)
        a = i * math.pi * (3 - math.sqrt(5))
        out.append((r * math.cos(a), r * math.sin(a), z))
    return out


def euler_to(d):
    """XYZ Euler degrees that turn +Z onto direction d."""
    x, y, z = d
    pitch = math.degrees(math.acos(max(-1.0, min(1.0, z))))
    yaw = math.degrees(math.atan2(y, x))
    return [0.0, pitch, yaw]


# A chain of 16 bones up the middle of a 4 m capsule, for skin_bind and skin_pose.
SPINE = [{"name": f"Bone{i}", "head": [0, 0, -2 + i * 0.25], "tail": [0, 0, -2 + (i + 1) * 0.25]} for i in range(16)]
for _i in range(1, 16):
    SPINE[_i]["parent"] = f"Bone{_i - 1}"

HOLES = [(tuple(0.9 * c for c in d), euler_to(d)) for d in ray_directions(40)]
WORK = os.path.join(tempfile.gettempdir(), "shapeword_bench")
RIG = os.path.join(WORK, "rig.glb")  # rig_import: written by the Shapeword run, read by both
SEQUENCE = os.path.join(WORK, "sequence.glb")  # clip_sequence's result
MORPH = os.path.join(WORK, "morph.glb")  # morph_import: written by the Shapeword run, read by both


# cloth_drape: a table (a top on four legs) and a 2 m cloth above it, 65 x 65 vertices.
TABLE = [("Top", (1.2, 0.8, 0.05), (0, 0, 0.75))] + [
    (f"Leg{i}", (0.05, 0.05, 0.725), (x, y, 0.3625)) for i, (x, y) in enumerate([(-0.55, -0.35), (0.55, -0.35), (-0.55, 0.35), (0.55, 0.35)])]


# 100 things for drop_pile: cubes and balls in a loose 5 x 5 x 4 block, turned every which way.
PILE = [{"cube": i % 3 != 0,
         "location": [(i % 5) * 0.8 - 1.6, ((i // 5) % 5) * 0.8 - 1.6, 1.0 + (i // 25) * 0.8],
         "rotation": [i * 37 % 90, i * 53 % 90, i * 71 % 90]} for i in range(100)]


# table_edit: where the 199 things stand on a 6 x 3 m table.
ON_TABLE = [((i % 20) * 0.28 - 2.66, (i // 20) * 0.28 - 1.26) for i in range(199)]


# ---------------------------------------------------------------- Shapeword over MCP
class Shapeword:
    name = "shapeword"

    def __init__(self, exe):
        self.exe = os.path.abspath(exe)
        self.p = None

    def start(self):
        os.makedirs(WORK, exist_ok=True)
        self.p = subprocess.Popen([self.exe, "--mcp", "--headless"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, cwd=WORK)
        self.n = 0
        self.call("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "bench", "version": "1"}})

    def stop(self):
        self.p.stdin.close()
        self.p.wait()

    def call(self, method, params):
        self.n += 1
        self.p.stdin.write((json.dumps({"jsonrpc": "2.0", "id": self.n, "method": method, "params": params}) + "\n").encode())
        self.p.stdin.flush()
        while True:
            m = json.loads(self.p.stdout.readline())
            if m.get("id") == self.n:
                return m

    def tool(self, tool_name, **args):
        r = self.call("tools/call", {"name": tool_name, "arguments": args})["result"]
        text = r["content"][0]["text"] if r.get("content") and r["content"][0]["type"] == "text" else "{}"
        if r.get("isError"):
            raise RuntimeError(f"{tool_name}: {text[:300]}")
        return json.loads(text)

    def timed(self, tool_name, **args):
        t = time.perf_counter()
        self.tool(tool_name, **args)
        return time.perf_counter() - t

    def triangles(self, obj):
        d = self.tool("get_scene", names=[obj])
        o = d["objects"][0]
        return o.get("triangles") or o.get("shown_triangles") or 0

    def reset(self):
        self.tool("clear_scene")

    # The cases. Each returns (seconds, triangles of the result).
    def boolean_40(self):
        self.tool("create_primitive", shape="uv_sphere", name="Ball", radius=1, segments=64, rings=32)
        names = []
        for i, (loc, rot) in enumerate(HOLES):
            names.append(f"Hole{i}")
            self.tool("create_primitive", shape="cylinder", name=names[-1], radius=0.08, depth=1.0, segments=32, location=list(loc), rotation=rot)
        dt = self.timed("boolean", target="Ball", tools=names, operation="difference")
        return dt, self.triangles("Ball")

    def boolean_live_edit(self):
        """40 holes kept as boolean modifiers; the time to move one hole (the whole stack re-cuts)."""
        self.tool("create_primitive", shape="uv_sphere", name="Ball", radius=1, segments=64, rings=32)
        for i, (loc, rot) in enumerate(HOLES):
            self.tool("create_primitive", shape="cylinder", name=f"Hole{i}", radius=0.08, depth=1.0, segments=32, location=list(loc), rotation=rot)
            self.tool("add_modifier", name="Ball", type="boolean", object=f"Hole{i}")
        loc = [c * 1.02 for c in HOLES[0][0]]
        dt = self.timed("set_transform", name="Hole0", location=loc)
        return dt, self.triangles("Ball")

    def bevel_after_boolean(self):
        self.boolean_40()
        dt = self.timed("add_modifier", name="Ball", type="bevel", width=0.01, segments=3)
        return dt, self.triangles("Ball")

    def decimate_sphere(self):
        """A subdivided ball (131k triangles) cut to a tenth of its triangles."""
        self.tool("create_primitive", shape="uv_sphere", name="Ball", radius=1, segments=64, rings=32)
        self.tool("add_modifier", name="Ball", type="subdivision", levels=3)
        dt = self.timed("add_modifier", name="Ball", type="decimate", ratio=0.1)
        return dt, self.triangles("Ball")

    def weld_array(self):
        """1000 cubes in a row, touching: welding joins them into one bar."""
        self.tool("create_primitive", shape="cube", name="Bar")
        self.tool("add_modifier", name="Bar", type="array", count=1000, offset=[2, 0, 0])
        dt = self.timed("add_modifier", name="Bar", type="weld", distance=0.0001)
        return dt, self.triangles("Bar")

    def remesh_boolean(self):
        """The 40-hole ball rebuilt from 2 cm voxels into one watertight shell."""
        self.boolean_40()
        dt = self.timed("add_modifier", name="Ball", type="remesh", voxel_size=0.02)
        return dt, self.triangles("Ball")

    def extrude_cap(self):
        """The top cap of a 64k-triangle ball (faces within 40 degrees of up) inset 2 cm and pulled out 10 cm."""
        self.tool("create_primitive", shape="uv_sphere", name="Ball", radius=1, segments=256, rings=128)
        dt = self.timed("edit_faces", name="Ball", facing="up", angle=40, inset=0.02, extrude=0.1)
        return dt, self.triangles("Ball")

    def skin_setup(self):
        self.tool("create_primitive", shape="uv_sphere", name="Body", radius=1, segments=256, rings=128, scale=[0.3, 0.3, 2])
        self.tool("create_bones", bones=SPINE)

    def skin_bind(self):
        """A 4 m capsule of 32k vertices bound to a chain of 16 bones with automatic weights."""
        self.skin_setup()
        dt = self.timed("bind_skin", names=["Body"])
        return dt, self.triangles("Body")

    def skin_pose(self):
        """Then every joint of the chain bent by 10 degrees: the capsule bent with them."""
        self.skin_setup()
        self.tool("bind_skin", names=["Body"])
        dt = self.timed("pose_bones", pose={b["name"]: [10, 0, 0] for b in SPINE})
        return dt, self.triangles("Body")

    def rig_import(self):
        """The bound capsule with two seconds of keys on every bone, written as .glb (shared with the
        Blender run, which reads the same file) and imported: bones, weights and animation."""
        self.skin_setup()
        self.tool("bind_skin", names=["Body"])
        for t, angle in ((0, 0), (1, 12), (2, -8)):
            self.tool("pose_bones", time=t, pose={b["name"]: [angle, angle / 2, 0] for b in SPINE})
        self.tool("export_gltf", path=RIG, overwrite=True)
        self.reset()
        return self.timed("import_gltf", path=RIG), self.triangles("Body")

    def clip_sequence(self):
        """That file's animation as a clip, played four times through and then four times at double
        speed, blended in over 0.3 s: the 6-second sequence baked into a .glb."""
        if not os.path.exists(RIG):
            raise RuntimeError("run rig_import first: it writes " + RIG)
        self.tool("import_gltf", path=RIG, animation="none")
        self.tool("play_clip", clip="Animation", repeat=4)
        self.tool("play_clip", clip="Animation", repeat=4, speed=2, blend=0.3)
        return self.timed("export_gltf", path=SEQUENCE, overwrite=True), self.triangles("Body")

    def morph_import(self):
        """A smooth ball (about 32,000 vertices) with eight shape keys pulled out of it, their weights
        keyed over two seconds, written as .glb (morph targets, shared with the Blender run) and imported."""
        self.tool("create_primitive", shape="uv_sphere", name="Blob", segments=64, rings=32)
        self.tool("add_modifier", name="Blob", type="subdivision", levels=2)
        for i in range(8):
            a = 2 * math.pi * i / 8
            at = [math.cos(a), math.sin(a), 0.3 * math.sin(3 * a)]
            self.tool("create_shape_key", name="Blob", key=f"Pull{i}", pull={"at": at, "radius": 0.6, "by": [0.4 * at[0], 0.4 * at[1], 0.2]})
            self.tool("set_shape_key", name="Blob", values={f"Pull{i}": 0}, time=0)
            self.tool("set_shape_key", name="Blob", values={f"Pull{i}": 1}, time=0.25 * (i + 1))
        self.tool("export_gltf", path=MORPH, overwrite=True)
        self.reset()
        return self.timed("import_gltf", path=MORPH), self.triangles("Blob")

    def drop_pile(self):
        """100 cubes and balls dropped onto the ground and each other, five seconds at most."""
        names = []
        for i, thing in enumerate(PILE):
            names.append(f"Thing{i}")
            if thing["cube"]:
                self.tool("create_primitive", shape="cube", name=names[-1], size=0.5, location=thing["location"], rotation=thing["rotation"])
            else:
                self.tool("create_primitive", shape="uv_sphere", name=names[-1], radius=0.25, segments=24, rings=12,
                          location=thing["location"], rotation=thing["rotation"])
        t = time.perf_counter()
        r = self.tool("drop_objects", names=names, time=5)
        dt = time.perf_counter() - t
        return dt, sum(1 for o in r["dropped"] if "still_moving" not in o)

    def cloth_drape(self):
        """A cotton tablecloth falls over a table and settles, five seconds at most."""
        for name, size, at in TABLE:
            self.tool("create_primitive", shape="box", name=name, dimensions=list(size), location=list(at))
        self.tool("create_primitive", shape="plane", name="Cloth", size=2.0, location=[0, 0, 1.0])
        t = time.perf_counter()
        r = self.tool("simulate_cloth", names=["Cloth"], fabric="cotton", resolution=2.0 / 64, time=5)
        dt = time.perf_counter() - t
        return dt, r["cloth"][0]["vertices"]

    def subdivision_torus(self):
        self.tool("create_primitive", shape="torus", name="Ring", major_segments=48, minor_segments=12)
        dt = self.timed("add_modifier", name="Ring", type="subdivision", levels=4)
        return dt, self.triangles("Ring")

    def array_1000(self):
        self.tool("create_primitive", shape="uv_sphere", name="Bead", radius=1, segments=32, rings=16)
        dt = self.timed("add_modifier", name="Bead", type="array", count=1000, offset=[2.5, 0, 0])
        return dt, self.triangles("Bead")

    def terrain(self):
        self.tool("create_primitive", shape="plane", name="Land", size=200)
        t = time.perf_counter()
        self.tool("add_modifier", name="Land", type="subdivision", levels=5)
        self.tool("add_modifier", name="Land", type="displace", strength=6, size=40)
        return time.perf_counter() - t, self.triangles("Land")

    def gltf_export_import(self):
        self.array_1000()
        path = os.path.join(WORK, "array.glb")
        t = time.perf_counter()
        self.tool("export_gltf", path=path, overwrite=True)
        export = time.perf_counter() - t
        self.reset()
        t = time.perf_counter()
        self.tool("import_gltf", path=path)
        return export + (time.perf_counter() - t), 0

    # Shapeword-only cases: things an AI does that Blender has no single operation for.
    def scatter_5000(self):
        self.tool("create_primitive", shape="plane", name="Field", size=200)
        self.tool("create_primitive", shape="uv_sphere", name="Stone", radius=0.3, location=[0, 0, 50])
        return self.timed("scatter_objects", source="Stone", target="Field", count=5000, uncovered_only=False), 0

    def table_edit(self):
        """A table with 199 things on it made 20 cm taller: one field, and everything on it follows."""
        objects = {"Table": {"make": {"shape": "box", "dimensions": [6, 3, 0.7]}, "on": "ground"}}
        for i, (x, y) in enumerate(ON_TABLE):
            objects[f"Thing{i}"] = {"make": {"shape": "box", "dimensions": [0.1, 0.1, 0.1]}, "on": "Table", "location": [x, y]}
        self.tool("apply_scene", objects=objects, capture=False)
        dt = self.timed("apply_scene", objects={"Table": {"make": {"dimensions": [6, 3, 0.9]}}}, capture=False)
        for i in (0, 198):
            thing = self.tool("get_scene", names=[f"Thing{i}"])["objects"][0]
            assert abs(thing["location"][2] - 0.95) < 1e-3, thing
        return dt, 200 * 12

    def command_latency(self):
        """200 small edits in a 5000-object scene: the cost of one AI step."""
        self.scatter_5000()
        self.tool("create_primitive", shape="cube", name="Box", size=1, location=[0, 0, 3])
        t = time.perf_counter()
        for i in range(200):
            self.tool("set_transform", name="Box", location=[i * 0.01, 0, 3])
        return (time.perf_counter() - t) / 200, 0

    def check_scene_5000(self):
        self.scatter_5000()
        return self.timed("check_scene"), 0

    def capture_5000(self):
        self.scatter_5000()
        self.tool("capture_view", width=640, height=400)  # the first one sets up OpenGL
        return self.timed("capture_view", width=1024, height=768), 0


# ---------------------------------------------------------------- Blender through bpy
class Blender:
    name = "blender"

    def start(self):
        import bpy
        self.bpy = bpy
        os.makedirs(WORK, exist_ok=True)

    def stop(self):
        pass

    def reset(self):
        bpy = self.bpy
        bpy.ops.wm.read_factory_settings(use_empty=True)

    def evaluated_triangles(self, obj):
        bpy = self.bpy
        dg = bpy.context.evaluated_depsgraph_get()
        mesh = obj.evaluated_get(dg).to_mesh()
        mesh.calc_loop_triangles()
        n = len(mesh.loop_triangles)
        obj.evaluated_get(dg).to_mesh_clear()
        return n

    def evaluate(self, obj):
        """Time the modifier stack by evaluating the depsgraph and reading the result."""
        bpy = self.bpy
        t = time.perf_counter()
        dg = bpy.context.evaluated_depsgraph_get()
        dg.update()
        mesh = obj.evaluated_get(dg).to_mesh()
        mesh.calc_loop_triangles()
        n = len(mesh.loop_triangles)
        dt = time.perf_counter() - t
        obj.evaluated_get(dg).to_mesh_clear()
        return dt, n

    def boolean_setup(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_uv_sphere_add(radius=1, segments=64, ring_count=32)
        ball = bpy.context.object
        holes = bpy.data.collections.new("Holes")
        bpy.context.scene.collection.children.link(holes)
        for loc, rot in HOLES:
            bpy.ops.mesh.primitive_cylinder_add(radius=0.08, depth=1.0, vertices=32, location=loc, rotation=[math.radians(a) for a in rot])
            c = bpy.context.object
            for coll in c.users_collection:
                coll.objects.unlink(c)
            holes.objects.link(c)
            c.hide_set(True)
        m = ball.modifiers.new("Boolean", "BOOLEAN")
        m.operation = "DIFFERENCE"
        m.operand_type = "COLLECTION"
        m.collection = holes
        m.solver = "EXACT"
        return ball

    def boolean_40(self):
        ball = self.boolean_setup()
        return self.evaluate(ball)

    def boolean_live_edit(self):
        ball = self.boolean_setup()
        self.evaluate(ball)
        hole = self.bpy.data.collections["Holes"].objects[0]
        hole.location = [c * 1.02 for c in hole.location]
        return self.evaluate(ball)

    def bevel_after_boolean(self):
        ball = self.boolean_setup()
        self.evaluate(ball)
        bpy = self.bpy
        with bpy.context.temp_override(object=ball):
            bpy.ops.object.modifier_apply(modifier="Boolean")
        b = ball.modifiers.new("Bevel", "BEVEL")
        b.width = 0.01
        b.segments = 3
        b.limit_method = "ANGLE"
        return self.evaluate(ball)

    def decimate_sphere(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_uv_sphere_add(radius=1, segments=64, ring_count=32)
        ball = bpy.context.object
        m = ball.modifiers.new("Subdivision", "SUBSURF")
        m.levels = 3
        m.render_levels = 3
        self.evaluate(ball)
        d = ball.modifiers.new("Decimate", "DECIMATE")
        d.ratio = 0.1
        return self.evaluate(ball)

    def weld_array(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_cube_add()
        bar = bpy.context.object
        a = bar.modifiers.new("Array", "ARRAY")
        a.count = 1000
        self.evaluate(bar)
        w = bar.modifiers.new("Weld", "WELD")
        w.merge_threshold = 0.0001
        return self.evaluate(bar)

    def table_edit(self):
        """The same change as a script makes it: raise the top's vertices, then every thing that stands on it."""
        bpy = self.bpy
        bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 0.35))
        table = bpy.context.object
        table.dimensions = (6, 3, 0.7)
        bpy.ops.object.transform_apply(location=True, scale=True)
        mesh = table.data.copy()
        for i, (x, y) in enumerate(ON_TABLE):
            thing = bpy.data.objects.new(f"Thing{i}", bpy.data.meshes.new_from_object(table) if i == 0 else first)
            if i == 0:
                first = thing.data
                for v, c in zip(first.vertices, mesh.vertices):
                    v.co = [0.05 if a > (0.35 if k == 2 else 0) else -0.05 for k, a in enumerate(c.co)]
            thing.location = (x, y, 0.75)
            bpy.context.scene.collection.objects.link(thing)
        bpy.context.view_layer.update()
        t = time.perf_counter()
        top = max(v.co.z for v in table.data.vertices)
        for v in table.data.vertices:
            if v.co.z > top - 1e-4:
                v.co.z += 0.2
        table.data.update()
        for o in bpy.context.scene.objects:
            if o != table and abs(o.location.z - 0.05 - top) < 1e-3:
                o.location.z += 0.2
        bpy.context.view_layer.update()
        dt = time.perf_counter() - t
        assert abs(bpy.data.objects["Thing198"].matrix_world.translation.z - 0.95) < 1e-3
        return dt, 200 * 12

    def extrude_cap(self):
        """The same cap through bmesh, as edit mode does it: inset the region, extrude it, move it out."""
        import bmesh
        bpy = self.bpy
        bpy.ops.mesh.primitive_uv_sphere_add(radius=1, segments=256, ring_count=128)
        ball = bpy.context.object
        t = time.perf_counter()
        bm = bmesh.new()
        bm.from_mesh(ball.data)
        limit = math.cos(math.radians(40))
        faces = [f for f in bm.faces if f.normal.z >= limit]
        bmesh.ops.inset_region(bm, faces=faces, thickness=0.02, use_even_offset=True)
        ret = bmesh.ops.extrude_face_region(bm, geom=faces)
        verts = [v for v in ret["geom"] if isinstance(v, bmesh.types.BMVert)]
        bmesh.ops.translate(bm, vec=(0, 0, 0.1), verts=verts)
        bm.to_mesh(ball.data)
        bm.free()
        ball.data.update()
        dt = time.perf_counter() - t
        return dt, self.evaluated_triangles(ball)

    def skin_setup(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_uv_sphere_add(radius=1, segments=256, ring_count=128, scale=(0.3, 0.3, 2))
        body = bpy.context.object
        bpy.ops.object.armature_add(enter_editmode=True)
        rig = bpy.context.object
        bones = rig.data.edit_bones
        bones.remove(bones[0])
        made = {}
        for b in SPINE:
            e = bones.new(b["name"])
            e.head, e.tail = b["head"], b["tail"]
            if "parent" in b:
                e.parent = made[b["parent"]]
                e.use_connect = True
            made[b["name"]] = e
        bpy.ops.object.mode_set(mode="OBJECT")
        return body, rig

    def bind(self, body, rig):
        bpy = self.bpy
        bpy.ops.object.select_all(action="DESELECT")
        body.select_set(True)
        rig.select_set(True)
        bpy.context.view_layer.objects.active = rig
        bpy.ops.object.parent_set(type="ARMATURE_AUTO")

    def skin_bind(self):
        """Parent with automatic weights (bone heat), as Ctrl+P does."""
        body, rig = self.skin_setup()
        t = time.perf_counter()
        self.bind(body, rig)
        dt = time.perf_counter() - t
        return dt, self.evaluated_triangles(body)

    def skin_pose(self):
        """Pose every bone 10 degrees about X and evaluate the bent mesh (the armature modifier)."""
        body, rig = self.skin_setup()
        self.bind(body, rig)
        self.evaluated_triangles(body)
        t = time.perf_counter()
        for b in rig.pose.bones:
            b.rotation_mode = "XYZ"
            b.rotation_euler = (math.radians(10), 0, 0)
        dt, n = self.evaluate(body)
        return time.perf_counter() - t, n

    def rig_import(self):
        """The file the Shapeword run wrote, through Blender's glTF importer (armature, weights, actions)."""
        if not os.path.exists(RIG):
            raise RuntimeError("run the Shapeword side first: it writes " + RIG)
        t = time.perf_counter()
        self.bpy.ops.import_scene.gltf(filepath=RIG)
        dt = time.perf_counter() - t
        body = next(o for o in self.bpy.context.scene.objects if o.type == "MESH")
        return dt, self.evaluated_triangles(body)

    def clip_sequence(self):
        """The same with NLA strips: the action four times, then on a track above four times at half the
        length, blending in over 0.3 s; the scene's timeline baked by Blender's glTF exporter."""
        bpy = self.bpy
        if not os.path.exists(RIG):
            raise RuntimeError("run the Shapeword side first: it writes " + RIG)
        bpy.ops.import_scene.gltf(filepath=RIG)
        scene = bpy.context.scene
        arm = next(o for o in scene.objects if o.type == "ARMATURE")
        action = arm.animation_data.action
        arm.animation_data.action = None
        fps = scene.render.fps / scene.render.fps_base
        first = arm.animation_data.nla_tracks.new().strips.new("Loop", int(action.frame_range[0]), action)
        first.repeat = 4
        blend = 0.3 * fps
        fast = arm.animation_data.nla_tracks.new().strips.new("Fast", int(round(first.frame_end - blend)), action)
        fast.scale = 0.5
        fast.repeat = 4
        fast.blend_in = blend
        scene.frame_start, scene.frame_end = int(first.frame_start), int(math.ceil(fast.frame_end))
        body = next(o for o in scene.objects if o.type == "MESH")
        t = time.perf_counter()
        bpy.ops.export_scene.gltf(filepath=os.path.join(WORK, "sequence_blender.glb"), export_format="GLB", export_animation_mode="SCENE")
        return time.perf_counter() - t, self.evaluated_triangles(body)

    def morph_import(self):
        """The file the Shapeword run wrote, through Blender's glTF importer (shape keys and their action)."""
        if not os.path.exists(MORPH):
            raise RuntimeError("run the Shapeword side first: it writes " + MORPH)
        t = time.perf_counter()
        self.bpy.ops.import_scene.gltf(filepath=MORPH)
        dt = time.perf_counter() - t
        body = next(o for o in self.bpy.context.scene.objects if o.type == "MESH")
        return dt, self.evaluated_triangles(body)

    def drop_pile(self):
        """The same 100 things as rigid bodies (convex hulls, Blender's default) over 120 frames at 24 fps."""
        bpy = self.bpy
        bpy.ops.mesh.primitive_plane_add(size=40)
        ground = bpy.context.object
        bpy.ops.rigidbody.world_add()
        scene = bpy.context.scene
        scene.frame_start, scene.frame_end = 1, 121
        scene.rigidbody_world.point_cache.frame_start, scene.rigidbody_world.point_cache.frame_end = 1, 121
        with bpy.context.temp_override(object=ground, active_object=ground, selected_objects=[ground]):
            bpy.ops.rigidbody.object_add(type="PASSIVE")
        for thing in PILE:
            rot = [math.radians(a) for a in thing["rotation"]]
            if thing["cube"]:
                bpy.ops.mesh.primitive_cube_add(size=0.5, location=thing["location"], rotation=rot)
            else:
                bpy.ops.mesh.primitive_uv_sphere_add(radius=0.25, segments=24, ring_count=12, location=thing["location"], rotation=rot)
            o = bpy.context.object
            with bpy.context.temp_override(object=o, active_object=o, selected_objects=[o]):
                bpy.ops.rigidbody.object_add(type="ACTIVE")
        scene.frame_set(1)
        t = time.perf_counter()
        for f in range(2, 122):
            scene.frame_set(f)
        dt = time.perf_counter() - t
        return dt, 0

    def cloth_drape(self):
        """The same table and a 65 x 65 plane with Blender's cotton preset, self collision on, 120 frames at 24 fps."""
        bpy = self.bpy
        for name, size, at in TABLE:
            bpy.ops.mesh.primitive_cube_add(size=1, location=at)
            o = bpy.context.object
            o.name, o.scale = name, size
            o.modifiers.new("Collision", "COLLISION")
            o.collision.thickness_outer = 0.008
        bpy.ops.mesh.primitive_grid_add(x_subdivisions=64, y_subdivisions=64, size=2.0, location=(0, 0, 1.0))
        cloth = bpy.context.object
        m = cloth.modifiers.new("Cloth", "CLOTH")
        s = m.settings
        s.quality, s.mass, s.air_damping = 5, 0.3, 1
        s.tension_stiffness = s.compression_stiffness = s.shear_stiffness = 15
        s.bending_stiffness = 0.5
        s.tension_damping = s.compression_damping = s.shear_damping = 5
        s.bending_damping = 0.5
        m.collision_settings.distance_min = 0.008
        m.collision_settings.use_self_collision = True
        scene = bpy.context.scene
        scene.render.fps = 24
        scene.frame_start, scene.frame_end = 1, 121
        m.point_cache.frame_start, m.point_cache.frame_end = 1, 121
        scene.frame_set(1)
        t = time.perf_counter()
        for f in range(2, 122):
            scene.frame_set(f)
        dt = time.perf_counter() - t
        return dt, len(cloth.data.vertices)

    def remesh_boolean(self):
        ball = self.boolean_setup()
        self.evaluate(ball)
        bpy = self.bpy
        with bpy.context.temp_override(object=ball):
            bpy.ops.object.modifier_apply(modifier="Boolean")
        r = ball.modifiers.new("Remesh", "REMESH")
        r.mode = "VOXEL"
        r.voxel_size = 0.02
        return self.evaluate(ball)

    def subdivision_torus(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_torus_add(major_segments=48, minor_segments=12)
        ring = bpy.context.object
        m = ring.modifiers.new("Subdivision", "SUBSURF")
        m.levels = 4
        m.render_levels = 4
        return self.evaluate(ring)

    def array_1000(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_uv_sphere_add(radius=1, segments=32, ring_count=16)
        bead = bpy.context.object
        m = bead.modifiers.new("Array", "ARRAY")
        m.count = 1000
        m.use_relative_offset = False
        m.use_constant_offset = True
        m.constant_offset_displace = (2.5, 0, 0)
        return self.evaluate(bead)

    def terrain(self):
        bpy = self.bpy
        bpy.ops.mesh.primitive_plane_add(size=200)
        land = bpy.context.object
        s = land.modifiers.new("Subdivision", "SUBSURF")
        s.levels = 5
        s.render_levels = 5
        tex = bpy.data.textures.new("Noise", "CLOUDS")
        tex.noise_scale = 40 / 4
        d = land.modifiers.new("Displace", "DISPLACE")
        d.texture = tex
        d.strength = 6
        return self.evaluate(land)

    def gltf_export_import(self):
        bpy = self.bpy
        self.array_1000()
        path = os.path.join(WORK, "array_blender.glb")
        t = time.perf_counter()
        bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", export_apply=True)
        export = time.perf_counter() - t
        self.reset()
        t = time.perf_counter()
        bpy.ops.import_scene.gltf(filepath=path)
        return export + (time.perf_counter() - t), 0


CASES = ["boolean_40", "boolean_live_edit", "bevel_after_boolean", "decimate_sphere", "weld_array", "remesh_boolean", "extrude_cap", "skin_bind", "skin_pose", "rig_import", "clip_sequence", "morph_import", "drop_pile", "cloth_drape", "subdivision_torus", "array_1000", "terrain", "gltf_export_import",
         "table_edit", "scatter_5000", "command_latency", "check_scene_5000", "capture_5000"]


def main(argv):
    backend_name = argv[0]
    repeat, out, only = 3, None, None
    i = 1 if backend_name == "blender" else 2
    while i < len(argv):
        if argv[i] == "--repeat": repeat = int(argv[i + 1]); i += 2
        elif argv[i] == "--out": out = argv[i + 1]; i += 2
        elif argv[i] == "--only": only = argv[i + 1].split(","); i += 2
        else: i += 1
    backend = Blender() if backend_name == "blender" else Shapeword(argv[1])
    backend.start()
    results = {}
    for case in CASES:
        if only and case not in only:
            continue
        if not hasattr(backend, case):
            continue
        times, tris = [], 0
        try:
            for _ in range(repeat):
                backend.reset()
                dt, tris = getattr(backend, case)()
                times.append(dt)
        except Exception as e:  # a case that fails is a finding too
            results[case] = {"error": str(e)[:300]}
            print(f"{backend.name:9s} {case:22s} FAILED: {str(e)[:200]}", flush=True)
            continue
        results[case] = {"seconds": statistics.median(times), "all": times, "triangles": tris}
        print(f"{backend.name:9s} {case:22s} {statistics.median(times) * 1000:10.1f} ms   {tris:>9} triangles", flush=True)
    backend.stop()
    if out:
        with open(out, "w") as f:
            json.dump({"backend": backend.name, "results": results}, f, indent=1)


if __name__ == "__main__":
    if "--" in sys.argv:  # inside Blender
        main(sys.argv[sys.argv.index("--") + 1:])
    else:
        main(sys.argv[1:])
