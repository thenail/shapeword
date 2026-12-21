"""What a binary FBX file's meshes look like at rest by the FBX format's own rules: a third opinion for
blender_io.py when Shapeword and Blender disagree.

It reads the records itself and places every mesh as the format defines it, with nothing taken from
either program: a model's transform is T * Roff * Rp * Rpre * R * Rpost^-1 * Rp^-1 * Soff * Sp * S *
Sp^-1 (rotation order and pivots as the file gives them), parents' transforms compose as InheritType
says (1 by matrices, 0 with the parent's scale per axis and no shear, 2 without the parent's scale, as
ufbx does), the geometric offsets move only the mesh, and a skinned mesh is placed by its bones: each
vertex is the weighted sum of bone world * cluster Transform * vertex (Transform takes the mesh into
the bone's space at binding). The axes and the unit come from GlobalSettings, and the result is turned
Z up as Shapeword and Blender show it. Animation is not played: the rest of every model is its Lcl
values. Checked against ufbx's own expected results (its test data .obj files) on the files of
Blender's test set that come from ufbx.

  python bench/fbx_spec.py file.fbx      prints the triangles, area and bounds of all meshes
"""
import math, struct, sys, zlib


def parse(path):
    """The record tree: a list of (name, values, children)."""
    data = open(path, "rb").read()
    if not data.startswith(b"Kaydara FBX Binary"):
        raise ValueError("not a binary FBX file")
    wide = struct.unpack_from("<I", data, 23)[0] >= 7500
    scalar = {"Y": "<h", "C": "<?", "I": "<i", "F": "<f", "D": "<d", "L": "<q"}
    array = {"f": "f", "d": "d", "l": "q", "i": "i", "b": "?"}

    def node(p):
        if wide:
            end, count, _ = struct.unpack_from("<QQQ", data, p)
            p += 24
        else:
            end, count, _ = struct.unpack_from("<III", data, p)
            p += 12
        name = data[p + 1:p + 1 + data[p]].decode(errors="replace")
        p += 1 + data[p]
        if end == 0:
            return None, p
        values = []
        for _ in range(count):
            t = chr(data[p])
            p += 1
            if t in scalar:
                values.append(struct.unpack_from(scalar[t], data, p)[0])
                p += struct.calcsize(scalar[t])
            elif t in array:
                n, encoding, length = struct.unpack_from("<III", data, p)
                raw = data[p + 12:p + 12 + length]
                p += 12 + length
                if encoding:
                    raw = zlib.decompress(raw)
                values.append(list(struct.unpack("<%d%s" % (n, array[t]), raw)))
            elif t in "SR":
                n = struct.unpack_from("<I", data, p)[0]
                raw = data[p + 4:p + 4 + n]
                p += 4 + n
                values.append(raw.decode(errors="replace").replace("\x00\x01", "::") if t == "S" else raw)
            else:
                raise ValueError(f"unknown value type {t!r}")
        children = []
        while p < end:
            child, p = node(p)
            if child is None:
                break
            children.append(child)
        return (name, values, children), end

    top, p = [], 27
    while p < len(data):
        n, p = node(p)
        if n is None:
            break
        top.append(n)
    return top


# ---------------------------------------------------------------- small 4x4 matrices, row-major lists
def mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def ident():
    return [[float(i == j) for j in range(4)] for i in range(4)]


def translate(t):
    m = ident()
    for i in range(3):
        m[i][3] = t[i]
    return m


def scale(s):
    m = ident()
    for i in range(3):
        m[i][i] = s[i]
    return m


def rot1(axis, degrees):
    a = math.radians(degrees)
    c, s = math.cos(a), math.sin(a)
    m = ident()
    i, j = [(1, 2), (2, 0), (0, 1)][axis]
    m[i][i], m[i][j], m[j][i], m[j][j] = c, -s, s, c
    return m


def euler(r, order=0):
    x, y, z = rot1(0, r[0]), rot1(1, r[1]), rot1(2, r[2])
    seq = [(z, y, x), (y, z, x), (x, z, y), (z, x, y), (y, x, z), (x, y, z)][order if 0 <= order <= 5 else 0]
    return mul(mul(seq[0], seq[1]), seq[2])


def inverse(m):
    """Inverse of an affine 4x4 matrix."""
    a = [row[:3] for row in m[:3]]
    det = (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
           + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]))
    inv = [[(a[(j + 1) % 3][(i + 1) % 3] * a[(j + 2) % 3][(i + 2) % 3] - a[(j + 1) % 3][(i + 2) % 3] * a[(j + 2) % 3][(i + 1) % 3]) / det
            for j in range(3)] for i in range(3)]
    t = [-sum(inv[i][k] * m[k][3] for k in range(3)) for i in range(3)]
    return [inv[0] + [t[0]], inv[1] + [t[1]], inv[2] + [t[2]], [0.0, 0.0, 0.0, 1.0]]


def apply(m, p):
    return [m[i][0] * p[0] + m[i][1] * p[1] + m[i][2] * p[2] + m[i][3] for i in range(3)]


def split_trs(m):
    """Translation, rotation (3x3) and scale of a matrix without shear."""
    s = [math.sqrt(sum(m[r][c] ** 2 for r in range(3))) or 1e-12 for c in range(3)]
    r = [[m[i][j] / s[j] for j in range(3)] for i in range(3)]
    det = (r[0][0] * (r[1][1] * r[2][2] - r[1][2] * r[2][1]) - r[0][1] * (r[1][0] * r[2][2] - r[1][2] * r[2][0])
           + r[0][2] * (r[1][0] * r[2][1] - r[1][1] * r[2][0]))
    if det < 0:
        s[0] = -s[0]
        for i in range(3):
            r[i][0] = -r[i][0]
    return [m[i][3] for i in range(3)], r, s


# ---------------------------------------------------------------- the scene
def meshes(path):
    """Per mesh model: (name, world-space polygons as lists of [x, y, z], Z up, in meters)."""
    top = parse(path)
    section = lambda name: next((n for n in top if n[0] == name), (name, [], []))
    props70 = lambda n: {p[1][0]: p[1][4:] for k in n[2] if k[0] == "Properties70" for p in k[2] if p[0] == "P" and p[1]}
    child = lambda n, name: next((k for k in n[2] if k[0] == name), None)

    settings = props70(section("GlobalSettings"))
    templates = {}
    for d in section("Definitions")[2]:
        if d[0] == "ObjectType" and d[1]:
            for k in d[2]:
                if k[0] == "PropertyTemplate":
                    templates.setdefault(d[1][0], props70(k))
    objects = {n[1][0]: n for n in section("Objects")[2] if n[1]}
    parent, below = {}, {}
    for c in section("Connections")[2]:
        if c[1] and c[1][0] == "OO":
            kid, up = c[1][1], c[1][2]
            below.setdefault(up, []).append(kid)
            if kid in objects and up in objects and objects[kid][0] == "Model" and objects[up][0] == "Model":
                parent[kid] = up

    def props(i):
        p = dict(templates.get(objects[i][0], {}))
        p.update(props70(objects[i]))
        return p

    def vec(p, key, default):
        v = p.get(key)
        return list(v[:3]) if v is not None and len(v) >= 3 else default

    def local(i):
        p = props(i)
        order = int(p.get("RotationOrder", [0])[0])
        active = bool(p.get("RotationActive", [0])[0])
        pre = euler(vec(p, "PreRotation", [0, 0, 0])) if active else ident()
        post = euler(vec(p, "PostRotation", [0, 0, 0])) if active else ident()
        rp, sp = vec(p, "RotationPivot", [0, 0, 0]), vec(p, "ScalingPivot", [0, 0, 0])
        m = translate(vec(p, "Lcl Translation", [0, 0, 0]))
        for f in (translate(vec(p, "RotationOffset", [0, 0, 0])), translate(rp), pre, euler(vec(p, "Lcl Rotation", [0, 0, 0]), order),
                  inverse(post), translate([-x for x in rp]), translate(vec(p, "ScalingOffset", [0, 0, 0])), translate(sp),
                  scale(vec(p, "Lcl Scaling", [1, 1, 1])), translate([-x for x in sp])):
            m = mul(m, f)
        return m

    cache = {}

    def world(i):
        if i in cache:
            return cache[i]
        mine = local(i)
        if i not in parent:
            cache[i] = mine
            return mine
        up = world(parent[i])
        mode = int(props(i).get("InheritType", [1])[0])
        if mode == 1:
            out = mul(up, mine)
        else:
            _, ur, us = split_trs(up)
            lt, lr, ls = split_trs(mine)
            t = apply(up, lt)
            rs = [[sum(ur[a][k] * lr[k][b] for k in range(3)) * (us[b] * ls[b] if mode == 0 else ls[b]) for b in range(3)] for a in range(3)]
            out = [rs[0] + [t[0]], rs[1] + [t[1]], rs[2] + [t[2]], [0.0, 0.0, 0.0, 1.0]]
        cache[i] = out
        return out

    # From the file's axes and unit to Z up in meters (glTF's Y up axes first, as Shapeword does).
    def axis(name, sign, fallback):
        a = int(settings.get(name, [fallback])[0])
        a = a if 0 <= a <= 2 else fallback
        v = [0.0, 0.0, 0.0]
        v[a] = -1.0 if settings.get(sign, [1])[0] < 0 else 1.0
        return v
    rows = [axis("CoordAxis", "CoordAxisSign", 0), axis("UpAxis", "UpAxisSign", 1), axis("FrontAxis", "FrontAxisSign", 2)]
    unit = float(settings.get("UnitScaleFactor", [1.0])[0]) * 0.01
    to_gltf = [[rows[r][c] * unit for c in range(3)] + [0.0] for r in range(3)] + [[0.0, 0.0, 0.0, 1.0]]
    y_up_to_z_up = [[1, 0, 0, 0], [0, 0, -1, 0], [0, 1, 0, 0], [0, 0, 0, 1]]
    axes = mul(y_up_to_z_up, to_gltf)

    out = []
    for i, o in objects.items():
        if o[0] != "Model" or len(o[1]) < 3 or o[1][2] != "Mesh":
            continue
        geometry = next((g for g in below.get(i, []) if g in objects and objects[g][0] == "Geometry"), None)
        if geometry is None:
            continue
        g = objects[geometry]
        verts, index = child(g, "Vertices"), child(g, "PolygonVertexIndex")
        if verts is None or index is None:
            continue
        v = verts[1][0]
        points = [v[k:k + 3] for k in range(0, len(v) - 2, 3)]
        # Shape keys at their still weight (DeformPercent): offsets per control point.
        for blend in below.get(geometry, []):
            if blend not in objects or objects[blend][1][2:3] != ["BlendShape"]:
                continue
            for channel in below.get(blend, []):
                ch = objects.get(channel)
                if not ch or ch[1][2:3] != ["BlendShapeChannel"]:
                    continue
                percent = child(ch, "DeformPercent")
                w = (percent[1][0] if percent and percent[1] else props(channel).get("DeformPercent", [0.0])[0]) / 100.0
                shape = next((g for g in below.get(channel, []) if g in objects and objects[g][1][2:3] == ["Shape"]), None)
                if not w or shape is None:
                    continue
                idx, off = child(objects[shape], "Indexes"), child(objects[shape], "Vertices")
                if idx is None or off is None:
                    continue
                for n, k in enumerate(idx[1][0]):
                    if 0 <= k < len(points) and 3 * n + 2 < len(off[1][0]):
                        points[k] = [points[k][a] + w * off[1][0][3 * n + a] for a in range(3)]
        p = props(i)
        geo = mul(mul(translate(vec(p, "GeometricTranslation", [0, 0, 0])), euler(vec(p, "GeometricRotation", [0, 0, 0]))),
                  scale(vec(p, "GeometricScaling", [1, 1, 1])))
        place = mul(mul(axes, world(i)), geo)
        placed = [apply(place, q) for q in points]
        # A skin: the bones place their vertices.
        total = [[0.0, 0.0, 0.0] for _ in points]
        weight = [0.0] * len(points)
        for skin in below.get(geometry, []):
            if skin not in objects or objects[skin][0] != "Deformer":
                continue
            for cluster in below.get(skin, []):
                c = objects.get(cluster)
                if not c or c[0] != "Deformer":
                    continue
                bone = next((b for b in below.get(cluster, []) if b in objects and objects[b][0] == "Model"), None)
                idx, wts, tr = child(c, "Indexes"), child(c, "Weights"), child(c, "Transform")
                if bone is None or idx is None or wts is None or tr is None:
                    continue
                t = tr[1][0]
                bind = [[t[c4 * 4 + r] for c4 in range(4)] for r in range(4)]  # stored by columns
                m = mul(mul(axes, world(bone)), bind)
                for k, w in zip(idx[1][0], wts[1][0]):
                    if 0 <= k < len(points) and w > 0:
                        q = apply(m, points[k])
                        for a in range(3):
                            total[k][a] += w * q[a]
                        weight[k] += w
        for k in range(len(points)):
            if weight[k] > 0:
                placed[k] = [x / weight[k] for x in total[k]]
        polygons, current = [], []
        for n in index[1][0]:
            current.append(n if n >= 0 else ~n)
            if n < 0:
                if len(current) >= 3 and all(0 <= c < len(placed) for c in current):
                    polygons.append([placed[c] for c in current])
                current = []
        out.append((o[1][1].split("::")[0], polygons))
    return out


def facts(path):
    """Area and bounds of all meshes; None if there are none. A polygon's area is that of a fan of
    triangles from its first corner (bent quads count as two triangles, as importers cut them)."""
    area, lo, hi, n = 0.0, [math.inf] * 3, [-math.inf] * 3, 0
    for _, polygons in meshes(path):
        for poly in polygons:
            for k in range(1, len(poly) - 1):
                a, b, c = poly[0], poly[k], poly[k + 1]
                u = [b[j] - a[j] for j in range(3)]
                w = [c[j] - a[j] for j in range(3)]
                area += 0.5 * math.sqrt((u[1] * w[2] - u[2] * w[1]) ** 2 + (u[2] * w[0] - u[0] * w[2]) ** 2 + (u[0] * w[1] - u[1] * w[0]) ** 2)
            n += len(poly) - 2
            for q in poly:
                for k in range(3):
                    lo[k], hi[k] = min(lo[k], q[k]), max(hi[k], q[k])
    return {"triangles": n, "area": area, "min": lo, "max": hi} if n else None


if __name__ == "__main__":
    for f in sys.argv[1:]:
        print(f, facts(f))
