// Phase 50: FBX import. The test writes small binary FBX files itself, covering what the KayKit
// files (all from Blender) do not: other axis systems and units, pre-rotation, concave polygons,
// embedded pictures, a skinned bone with an animation, the 64-bit layout, and damaged files.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/fbx.hpp"
#include "shapeword/io/png.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// ---- A small binary FBX writer -------------------------------------------------------------------

struct P {
    char type;
    std::int64_t i = 0;
    double d = 0.0;
    std::string s;
    std::vector<double> dv;
    std::vector<std::int64_t> iv;
};
P L(std::int64_t v) { return {'L', v}; }
P I(std::int64_t v) { return {'I', v}; }
P D(double v) { P p{'D'}; p.d = v; return p; }
P S(std::string v) { P p{'S'}; p.s = std::move(v); return p; }
P R(std::string v) { P p{'R'}; p.s = std::move(v); return p; }
P Darr(std::vector<double> v) { P p{'d'}; p.dv = std::move(v); return p; }
P Farr(std::vector<double> v) { P p{'f'}; p.dv = std::move(v); return p; }
P Iarr(std::vector<std::int64_t> v) { P p{'i'}; p.iv = std::move(v); return p; }
P Larr(std::vector<std::int64_t> v) { P p{'l'}; p.iv = std::move(v); return p; }

struct N {
    std::string name;
    std::vector<P> props;
    std::vector<N> kids;
};

// A Properties70 entry.
N prop(const std::string& name, const std::string& type, std::vector<double> values) {
    N n{"P", {S(name), S(type), S(""), S("A")}, {}};
    for (const double v : values) n.props.push_back(D(v));
    return n;
}
N prop_int(const std::string& name, std::int64_t value) { return N{"P", {S(name), S("int"), S("Integer"), S(""), I(value)}, {}}; }
N props70(std::vector<N> list) { return N{"Properties70", {}, std::move(list)}; }
N name_class(const std::string& record, std::int64_t id, const std::string& name, const std::string& cls, std::vector<N> kids = {}) {
    return N{record, {L(id), S(name + std::string("\x00\x01", 2) + record), S(cls)}, std::move(kids)};
}
N link(std::int64_t child, std::int64_t parent) { return N{"C", {S("OO"), L(child), L(parent)}, {}}; }
N link_property(std::int64_t child, std::int64_t parent, const std::string& property) { return N{"C", {S("OP"), L(child), L(parent), S(property)}, {}}; }

class Writer {
public:
    explicit Writer(int version) : wide_(version >= 7500) {
        const char magic[] = "Kaydara FBX Binary  ";
        out_.insert(out_.end(), magic, magic + 20);
        out_.push_back(0);
        out_.push_back(0x1A);
        out_.push_back(0);
        put32(static_cast<std::uint32_t>(version));
    }
    std::vector<std::uint8_t> finish(const std::vector<N>& top) {
        for (const N& n : top) node(n);
        null_record();
        return out_;
    }

private:
    void put32(std::uint32_t v) { for (int i = 0; i < 4; ++i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
    void put64(std::uint64_t v) { for (int i = 0; i < 8; ++i) out_.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
    void patch(std::size_t at, std::uint64_t v) {
        for (int i = 0; i < (wide_ ? 8 : 4); ++i) out_[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
    }
    void header(std::uint64_t a, std::uint64_t b, std::uint64_t c) {
        if (wide_) put64(a), put64(b), put64(c);
        else put32(static_cast<std::uint32_t>(a)), put32(static_cast<std::uint32_t>(b)), put32(static_cast<std::uint32_t>(c));
    }
    void null_record() {
        header(0, 0, 0);
        out_.push_back(0);
    }
    void node(const N& n) {
        const std::size_t start = out_.size();
        header(0, n.props.size(), 0);
        out_.push_back(static_cast<std::uint8_t>(n.name.size()));
        out_.insert(out_.end(), n.name.begin(), n.name.end());
        const std::size_t props_start = out_.size();
        for (const P& p : n.props) property(p);
        patch(start + (wide_ ? 16 : 8), out_.size() - props_start);
        for (const N& k : n.kids) node(k);
        if (!n.kids.empty()) null_record();
        patch(start, out_.size());
    }
    void property(const P& p) {
        out_.push_back(static_cast<std::uint8_t>(p.type));
        const auto raw = [&](const void* data, std::size_t size) {
            const auto* b = static_cast<const std::uint8_t*>(data);
            out_.insert(out_.end(), b, b + size);
        };
        switch (p.type) {
            case 'L': raw(&p.i, 8); break;
            case 'I': { const std::int32_t v = static_cast<std::int32_t>(p.i); raw(&v, 4); break; }
            case 'D': raw(&p.d, 8); break;
            case 'S':
            case 'R': put32(static_cast<std::uint32_t>(p.s.size())); raw(p.s.data(), p.s.size()); break;
            case 'd': put32(static_cast<std::uint32_t>(p.dv.size())); put32(0); put32(static_cast<std::uint32_t>(8 * p.dv.size())); raw(p.dv.data(), 8 * p.dv.size()); break;
            case 'f': {
                put32(static_cast<std::uint32_t>(p.dv.size())); put32(0); put32(static_cast<std::uint32_t>(4 * p.dv.size()));
                for (const double d : p.dv) { const float f = static_cast<float>(d); raw(&f, 4); }
                break;
            }
            case 'i': {
                put32(static_cast<std::uint32_t>(p.iv.size())); put32(0); put32(static_cast<std::uint32_t>(4 * p.iv.size()));
                for (const std::int64_t v : p.iv) { const std::int32_t w = static_cast<std::int32_t>(v); raw(&w, 4); }
                break;
            }
            case 'l': put32(static_cast<std::uint32_t>(p.iv.size())); put32(0); put32(static_cast<std::uint32_t>(8 * p.iv.size())); raw(p.iv.data(), 8 * p.iv.size()); break;
        }
    }
    std::vector<std::uint8_t> out_;
    bool wide_;
};

N global_settings(int up, int up_sign, int front, int front_sign, int across, double unit) {
    return N{"GlobalSettings", {}, {props70({prop_int("UpAxis", up), prop_int("UpAxisSign", up_sign), prop_int("FrontAxis", front),
                                              prop_int("FrontAxisSign", front_sign), prop_int("CoordAxis", across), prop_int("CoordAxisSign", 1),
                                              prop("UnitScaleFactor", "double", {unit})})}};
}

std::filesystem::path folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p50";
    std::filesystem::create_directories(dir);
    return dir;
}

std::string write(const std::string& name, const std::vector<std::uint8_t>& bytes) {
    const std::filesystem::path path = folder() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path.string();
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

// World bounds of an object's shown mesh.
std::pair<glm::vec3, glm::vec3> world_box(const Scene& scene, const char* name) {
    const Object* o = scene.find_by_name(name);
    glm::vec3 lo(1e9f), hi(-1e9f);
    if (!o || !o->shown_mesh()) return {lo, hi};
    const glm::mat4 world = scene.world_matrix(*o);
    for (const glm::vec3& v : o->shown_mesh()->positions) {
        const glm::vec3 w(world * glm::vec4(v, 1.0f));
        lo = glm::min(lo, w);
        hi = glm::max(hi, w);
    }
    return {lo, hi};
}

bool near(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-3f) { return glm::length(a - b) < tolerance; }

// A model holding one polygon mesh.
void add_mesh(std::vector<N>& objects, std::vector<N>& links, std::int64_t model, const std::string& name, std::vector<double> points,
              std::vector<std::int64_t> polygons, std::vector<N> model_props = {}, std::int64_t parent = 0) {
    objects.push_back(name_class("Geometry", model + 1, name, "Mesh", {N{"Vertices", {Darr(std::move(points))}, {}}, N{"PolygonVertexIndex", {Iarr(std::move(polygons))}, {}}}));
    objects.push_back(name_class("Model", model, name, "Mesh", {props70(std::move(model_props))}));
    links.push_back(link(model + 1, model));
    links.push_back(link(model, parent));
}

std::vector<std::uint8_t> file(int version, N settings, std::vector<N> objects, std::vector<N> links) {
    return Writer(version).finish({std::move(settings), N{"Objects", {}, std::move(objects)}, N{"Connections", {}, std::move(links)}});
}

// ---- Tests ------------------------------------------------------------------------------------------

void test_axes_and_units() {
    std::printf("  axes and units: a Z-up file in centimeters and a Y-up file in meters both stand up\n");
    // Z up, front -Y (3ds Max, Blender's Z-up option), centimeters: a 100 x 100 square 200 up.
    {
        std::vector<N> objects, links;
        add_mesh(objects, links, 100, "Floor", {-50, -50, 200, 50, -50, 200, 50, 50, 200, -50, 50, 200}, {0, 1, 2, ~3});
        const std::string path = write("zup_cm.fbx", file(7400, global_settings(2, 1, 1, -1, 0, 1.0), objects, links));
        CommandProcessor p;
        run(p, "import_gltf", {{"path", path}});
        const auto [lo, hi] = world_box(p.scene(), "Floor");
        CHECK(near(lo, glm::vec3(-0.5f, -0.5f, 2.0f)) && near(hi, glm::vec3(0.5f, 0.5f, 2.0f)));
    }
    // Y up, meters (UnitScaleFactor 100), 64-bit records (7.5): a wall 1 m tall facing the front.
    {
        std::vector<N> objects, links;
        add_mesh(objects, links, 100, "Wall", {-0.5, 0, 0, 0.5, 0, 0, 0.5, 1, 0, -0.5, 1, 0}, {0, 1, 2, ~3},
                 {prop("Lcl Translation", "Lcl Translation", {2, 0, 0})});
        const std::string path = write("yup_m_75.fbx", file(7500, global_settings(1, 1, 2, 1, 0, 100.0), objects, links));
        CommandProcessor p;
        run(p, "import_gltf", {{"path", path}});
        const auto [lo, hi] = world_box(p.scene(), "Wall");
        CHECK(near(lo, glm::vec3(1.5f, 0.0f, 0.0f)) && near(hi, glm::vec3(2.5f, 0.0f, 1.0f)));
    }
}

void test_transforms_and_polygons() {
    std::printf("  pre-rotation, a parent's scale and a concave polygon\n");
    std::vector<N> objects, links;
    // An L-shaped hexagon (concave), 3 m^2, in the XY plane of a Z-up meter file.
    add_mesh(objects, links, 100, "Ell", {0, 0, 0, 2, 0, 0, 2, 1, 0, 1, 1, 0, 1, 2, 0, 0, 2, 0}, {0, 1, 2, 3, 4, ~5},
             {prop_int("RotationActive", 1), prop("PreRotation", "Vector3D", {0, 0, 90}), prop("Lcl Translation", "Lcl Translation", {10, 0, 0})}, 300);
    objects.push_back(name_class("Model", 300, "Holder", "Null", {props70({prop("Lcl Scaling", "Lcl Scaling", {2, 2, 2})})}));
    links.push_back(link(300, 0));
    const std::string path = write("transforms.fbx", file(7400, global_settings(2, 1, 1, -1, 0, 100.0), objects, links));
    CommandProcessor p;
    run(p, "import_gltf", {{"path", path}});
    const Object* ell = p.scene().find_by_name("Ell");
    CHECK(ell != nullptr);
    if (!ell) return;
    // A holder of one part is not kept as a group (as with glTF): its scale is worked into the part.
    // Area: the concave hexagon as 4 triangles, scaled 2x by the parent.
    const Mesh& m = *ell->shown_mesh();
    CHECK(m.indices.size() == 12);
    const glm::mat4 world = p.scene().world_matrix(*ell);
    double area = 0.0;
    for (std::size_t t = 0; t < m.indices.size(); t += 3) {
        const glm::vec3 a(world * glm::vec4(m.positions[m.indices[t]], 1.0f)), b(world * glm::vec4(m.positions[m.indices[t + 1]], 1.0f)),
            c(world * glm::vec4(m.positions[m.indices[t + 2]], 1.0f));
        area += 0.5 * glm::length(glm::cross(b - a, c - a));
    }
    CHECK(std::abs(area - 12.0) < 1e-3);
    // Pre-rotated 90 degrees about Z, then moved 10 along the parent's X and scaled with it: x 20..16, y 0..4.
    const auto [lo, hi] = world_box(p.scene(), "Ell");
    CHECK(near(lo, glm::vec3(16.0f, 0.0f, 0.0f)) && near(hi, glm::vec3(20.0f, 4.0f, 0.0f)));
}

void test_material_and_picture() {
    std::printf("  materials: diffuse color, and a picture embedded in the file\n");
    std::vector<N> objects, links;
    add_mesh(objects, links, 100, "Red", {0, 0, 0, 1, 0, 0, 0, 1, 0}, {0, 1, ~2});
    add_mesh(objects, links, 200, "Pictured", {0, 0, 0, 1, 0, 0, 0, 1, 0}, {0, 1, ~2});
    // A picture needs texture coordinates to land on.
    objects[objects.size() - 2].kids.push_back(N{"LayerElementUV", {I(0)},
                                                 {N{"MappingInformationType", {S("ByPolygonVertex")}, {}},
                                                  N{"ReferenceInformationType", {S("Direct")}, {}},
                                                  N{"UV", {Darr({0, 0, 1, 0, 0, 1})}, {}}}});
    objects.push_back(name_class("Material", 500, "Paint", "", {props70({prop("DiffuseColor", "Color", {0.8, 0.1, 0.1}), prop("ShininessExponent", "Number", {25})})}));
    links.push_back(link(500, 100));
    const std::uint8_t rgb[12] = {0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255, 0};
    const std::vector<std::uint8_t> png = io::encode_png_rgb(2, 2, rgb);
    objects.push_back(name_class("Material", 600, "Printed", "", {props70({prop("DiffuseColor", "Color", {1, 1, 1})})}));
    objects.push_back(name_class("Texture", 700, "Print", "", {N{"RelativeFilename", {S("not_there.png")}, {}}}));
    objects.push_back(name_class("Video", 800, "Print", "Clip", {N{"Content", {R(std::string(png.begin(), png.end()))}, {}}}));
    links.push_back(link(600, 200));
    links.push_back(link_property(700, 600, "DiffuseColor"));
    links.push_back(link(800, 700));
    const std::string path = write("materials.fbx", file(7400, global_settings(2, 1, 1, -1, 0, 100.0), objects, links));
    CommandProcessor p;
    run(p, "import_gltf", {{"path", path}});
    const Object* red = p.scene().find_by_name("Red");
    const Object* pictured = p.scene().find_by_name("Pictured");
    CHECK(red && pictured);
    if (!red || !pictured) return;
    CHECK(near(red->material.base_color, glm::vec3(0.8f, 0.1f, 0.1f)));
    CHECK(std::abs(red->material.roughness - 0.5f) < 0.01f);  // Blender's shininess 25 is roughness 0.5
    CHECK(pictured->material.image != nullptr);
    if (pictured->material.image) CHECK(pictured->material.image->width == 2 && pictured->material.image->rgba[1] == 255);
}

void test_skin_and_animation() {
    std::printf("  a skinned wall bound to a bone that an animation lifts 1 m in 1 s\n");
    std::vector<N> objects, links;
    // Y-up meters: the wall from 0 to 1 m up; one bone at the origin; every vertex fully on it.
    add_mesh(objects, links, 100, "Wall", {-0.5, 0, 0, 0.5, 0, 0, 0.5, 1, 0, -0.5, 1, 0}, {0, 1, 2, ~3});
    objects.push_back(name_class("Model", 300, "Bone", "LimbNode", {props70({})}));
    links.push_back(link(300, 0));
    const std::vector<double> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    objects.push_back(name_class("Deformer", 400, "Skin", "Skin"));
    objects.push_back(name_class("Deformer", 410, "Bone", "Cluster",
                                 {N{"Indexes", {Iarr({0, 1, 2, 3})}, {}}, N{"Weights", {Darr({1, 1, 1, 1})}, {}},
                                  N{"Transform", {Darr(identity)}, {}}, N{"TransformLink", {Darr(identity)}, {}}}));
    links.push_back(link(400, 101));
    links.push_back(link(410, 400));
    links.push_back(link(300, 410));
    // The animation: the bone's Y (up) from 0 to 1 over a second.
    objects.push_back(name_class("AnimationStack", 900, "Lift", ""));
    objects.push_back(name_class("AnimationLayer", 910, "Base", ""));
    objects.push_back(name_class("AnimationCurveNode", 920, "T", "", {props70({prop("d|X", "Number", {0}), prop("d|Y", "Number", {0}), prop("d|Z", "Number", {0})})}));
    objects.push_back(name_class("AnimationCurve", 930, "", "", {N{"KeyTime", {Larr({0, 46186158000})}, {}}, N{"KeyValueFloat", {Farr({0, 1})}, {}}}));
    links.push_back(link(910, 900));
    links.push_back(link(920, 910));
    links.push_back(link_property(920, 300, "Lcl Translation"));
    links.push_back(link_property(930, 920, "d|Y"));
    const std::string path = write("skin.fbx", file(7400, global_settings(1, 1, 2, 1, 0, 100.0), objects, links));
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", path}});
    CHECK(r.data.value("bones", 0) == 1);
    CHECK(r.data.value("skinned_meshes", 0) == 1);
    const auto [lo0, hi0] = world_box(p.scene(), "Wall");
    CHECK(std::abs(lo0.z) < 1e-3f && std::abs(hi0.z - 1.0f) < 1e-3f);
    const Scene pose = posed(p.scene(), 1.0f);  // the skin bends in the posed scene
    const auto [lo1, hi1] = world_box(pose, "Wall");
    CHECK(std::abs(lo1.z - 1.0f) < 1e-2f && std::abs(hi1.z - 2.0f) < 1e-2f);
}

void test_bad_files() {
    std::printf("  ASCII, damaged and cut-short files are refused cleanly\n");
    const std::string ascii = "; FBX 7.4.0 project file\nFBXHeaderExtension:  {\n}\n";
    try {
        io::import_fbx(std::vector<std::uint8_t>(ascii.begin(), ascii.end()), nullptr);
        CHECK(false);
    } catch (const std::invalid_argument& e) {
        CHECK(std::string(e.what()).find("binary") != std::string::npos);
    }
    std::vector<N> objects, links;
    add_mesh(objects, links, 100, "Wall", {-0.5, 0, 0, 0.5, 0, 0, 0.5, 1, 0, -0.5, 1, 0}, {0, 1, 2, ~3});
    const std::vector<std::uint8_t> good = file(7400, global_settings(1, 1, 2, 1, 0, 100.0), objects, links);
    CHECK(!io::import_fbx(good, nullptr).objects.empty());
    // Every cut and a spread of single-byte changes: an exception or a result, never a crash.
    int refused = 0;
    for (std::size_t cut = 0; cut < good.size(); cut += 7) {
        try {
            io::import_fbx(std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut)), nullptr);
        } catch (const std::invalid_argument&) {
            ++refused;
        }
    }
    CHECK(refused > 0);
    for (std::size_t at = 27; at < good.size(); at += 3) {
        std::vector<std::uint8_t> bent = good;
        bent[at] ^= 0xA5;
        try {
            io::import_fbx(bent, nullptr);
        } catch (const std::invalid_argument&) {
        }
    }
    // An index past the points and a polygon of two corners are skipped, not read.
    std::vector<N> objects2, links2;
    add_mesh(objects2, links2, 100, "Broken", {0, 0, 0, 1, 0, 0, 0, 1, 0}, {0, 1, ~7, 0, ~1, 0, 1, ~2});
    const io::ImportResult broken = io::import_fbx(file(7400, global_settings(1, 1, 2, 1, 0, 100.0), objects2, links2), nullptr);
    CHECK(broken.objects.size() == 1 && broken.objects[0].mesh && broken.objects[0].mesh->indices.size() == 3);
}

}  // namespace

void run_phase50_tests() {
    test_axes_and_units();
    test_transforms_and_polygons();
    test_material_and_picture();
    test_skin_and_animation();
    test_bad_files();
}
