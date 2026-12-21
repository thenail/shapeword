// Phase 59: Blender's own importer test files (blender-test-data, io_tests) read in Shapeword and
// compared with Blender and the FBX format's rules (bench/blender_io.py). What they showed, each
// written here as a small file of its own: FBX lights and cameras come in (Blender's units, the
// turn from FBX's axes onto glTF's); key times in FBX 2019's time base; a take whose start was
// written in the other time base; an animation longer than an hour is left out, not the whole file;
// animated shape key weights; warnings for scale glTF cannot hold (FBX inherit types, a sheared
// skeleton). OBJ files are read as forgivingly as Blender reads them: unreadable numbers are 0, faces
// that name missing vertices are skipped, lines go on after a backslash, and a face that comes back
// to a vertex it passed holds a hole.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "fbx_writer.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using namespace fbx_writer;
using nlohmann::json;

namespace {

constexpr std::int64_t kSecondV7 = 46186158000;
constexpr std::int64_t kSecondV8 = 141120000;

N global_settings_zup_m() {
    return N{"GlobalSettings", {}, {props70({prop_int("UpAxis", 2), prop_int("UpAxisSign", 1), prop_int("FrontAxis", 1), prop_int("FrontAxisSign", -1),
                                              prop_int("CoordAxis", 0), prop_int("CoordAxisSign", 1), prop("UnitScaleFactor", "double", {100.0})})}};
}

std::filesystem::path folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p59";
    std::filesystem::create_directories(dir);
    return dir;
}

std::string write(const std::string& name, const std::vector<std::uint8_t>& bytes) {
    const std::filesystem::path path = folder() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path.string();
}

std::string write_text(const std::string& name, const std::string& text) {
    const std::filesystem::path path = folder() / name;
    std::ofstream(path, std::ios::binary) << text;
    return path.string();
}

std::vector<std::uint8_t> file(std::vector<N> objects, std::vector<N> links, std::vector<N> extra_top = {}) {
    std::vector<N> top = std::move(extra_top);
    top.push_back(global_settings_zup_m());
    top.push_back(N{"Objects", {}, std::move(objects)});
    top.push_back(N{"Connections", {}, std::move(links)});
    return Writer(7400).finish(top);
}

void add_cube(std::vector<N>& objects, std::vector<N>& links, std::int64_t model, const std::string& name, std::vector<N> model_props = {},
              std::int64_t parent = 0) {
    objects.push_back(name_class("Geometry", model + 1, name, "Mesh",
                                 {N{"Vertices", {Darr({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1})}, {}},
                                  N{"PolygonVertexIndex", {Iarr({0, 3, 2, ~1, 4, 5, 6, ~7, 0, 1, 5, ~4, 1, 2, 6, ~5, 2, 3, 7, ~6, 3, 0, 4, ~7})}, {}}}));
    objects.push_back(name_class("Model", model, name, "Mesh", {props70(std::move(model_props))}));
    links.push_back(link(model + 1, model));
    links.push_back(link(model, parent));
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

bool warned(const CommandResult& r, const char* text) {
    return r.data.contains("warnings") && r.data["warnings"].dump().find(text) != std::string::npos;
}

// Where a light or camera looks: its -Z in the world.
glm::vec3 facing(const Scene& scene, const char* name) {
    const Object* o = scene.find_by_name(name);
    if (!o) return glm::vec3(0.0f);
    return glm::normalize(-glm::vec3(scene.world_matrix(*o)[2]));
}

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

double area(const Scene& scene, const char* name) {
    const Object* o = scene.find_by_name(name);
    if (!o || !o->shown_mesh()) return 0.0;
    const Mesh& m = *o->shown_mesh();
    double a = 0.0;
    for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        a += 0.5 * glm::length(glm::cross(m.positions[m.indices[t + 1]] - m.positions[m.indices[t]], m.positions[m.indices[t + 2]] - m.positions[m.indices[t]]));
    }
    return a;
}

// ---- FBX ------------------------------------------------------------------------------------------

void test_lights_and_cameras() {
    std::printf("  FBX lights and cameras: Blender's units, aimed as in the file\n");
    std::vector<N> objects, links;
    add_cube(objects, links, 100, "Box");
    // A camera turned 90 degrees about Z: FBX cameras look along +X, so it looks along +Y.
    objects.push_back(name_class("NodeAttribute", 210, "Cam", "Camera",
                                 {props70({prop("FocalLength", "Number", {50}), prop("FilmWidth", "Number", {36 / 25.4}), prop("FilmHeight", "Number", {24 / 25.4})})}));
    objects.push_back(name_class("Model", 200, "Cam", "Camera", {props70({prop("Lcl Translation", "Lcl Translation", {0, -10, 1}), prop("Lcl Rotation", "Lcl Rotation", {0, 0, 90})})}));
    links.push_back(link(210, 200));
    links.push_back(link(200, 0));
    // A point light of Intensity 1000 (10 W in Blender) and a spot turned 90 degrees about X: FBX
    // lights shine along -Y, so it shines down.
    objects.push_back(name_class("NodeAttribute", 310, "Bulb", "Light", {props70({prop_int("LightType", 0), prop("Intensity", "Number", {1000}), prop("Color", "Color", {1, 0.5, 0.25})})}));
    objects.push_back(name_class("Model", 300, "Bulb", "Light", {props70({prop("Lcl Translation", "Lcl Translation", {2, 0, 3})})}));
    links.push_back(link(310, 300));
    links.push_back(link(300, 0));
    objects.push_back(name_class("NodeAttribute", 410, "Spot", "Light",
                                 {props70({prop_int("LightType", 2), prop("Intensity", "Number", {500}), prop("OuterAngle", "Number", {60}), prop("InnerAngle", "Number", {30})})}));
    objects.push_back(name_class("Model", 400, "Spot", "Light", {props70({prop("Lcl Translation", "Lcl Translation", {0, 0, 5}), prop("Lcl Rotation", "Lcl Rotation", {90, 0, 0})})}));
    links.push_back(link(410, 400));
    links.push_back(link(400, 0));
    // A sun, and one of MotionBuilder's own view cameras, which is left out.
    objects.push_back(name_class("NodeAttribute", 510, "Sun", "Light", {props70({prop_int("LightType", 1), prop("Intensity", "Number", {500})})}));
    objects.push_back(name_class("Model", 500, "Sun", "Light", {props70({prop("Lcl Rotation", "Lcl Rotation", {90, 0, 0})})}));
    links.push_back(link(510, 500));
    links.push_back(link(500, 0));
    objects.push_back(name_class("NodeAttribute", 610, "Producer Top", "Camera", {props70({})}));
    objects.push_back(name_class("Model", 600, "Producer Top", "Camera", {props70({})}));
    links.push_back(link(610, 600));
    links.push_back(link(600, 0));
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", write("lights.fbx", file(objects, links))}});
    const Object* cam = p.scene().find_by_name("Cam");
    const Object* bulb = p.scene().find_by_name("Bulb");
    const Object* spot = p.scene().find_by_name("Spot");
    CHECK(cam && cam->type == ObjectType::Camera);
    CHECK(bulb && bulb->type == ObjectType::Light);
    CHECK(spot && spot->type == ObjectType::Light);
    CHECK(p.scene().find_by_name("Producer Top") == nullptr);
    CHECK(warned(r, "Producer"));
    if (!cam || !bulb || !spot) return;
    CHECK(std::abs(cam->camera.lens - 50.0f) < 0.05f);  // a 36 mm wide film, as Shapeword measures lenses
    CHECK(near(facing(p.scene(), "Cam"), glm::vec3(0, 1, 0)));
    CHECK(near(glm::vec3(p.scene().world_matrix(*cam)[3]), glm::vec3(0, -10, 1)));
    CHECK(std::abs(bulb->light.power - 10.0f) < 0.01f);
    CHECK(near(bulb->light.color, glm::vec3(1, 0.5f, 0.25f)));
    CHECK(spot->light.type == LightType::Spot);
    CHECK(std::abs(spot->light.power - 5.0f) < 0.01f);
    CHECK(std::abs(spot->light.spot_size - 60.0f) < 0.01f);
    CHECK(std::abs(spot->light.spot_blend - 0.5f) < 0.01f);
    CHECK(near(facing(p.scene(), "Spot"), glm::vec3(0, 0, -1)));
    // The sun shines down: toward it is up.
    CHECK(std::abs(p.scene().environment().sun_strength - 5.0f) < 0.01f);
    CHECK(glm::normalize(p.scene().environment().sun_direction).z > 0.999f);
}

void test_time_bases() {
    std::printf("  FBX key times: 2019's time base, and a take start written in the other one\n");
    for (int variant = 0; variant < 2; ++variant) {
        std::vector<N> objects, links;
        add_cube(objects, links, 100, "Box");
        objects.push_back(name_class("AnimationStack", 900, "Slide", "", {props70({prop("LocalStart", "KTime", {static_cast<double>(variant == 0 ? 0 : kSecondV7)})})}));
        objects.push_back(name_class("AnimationLayer", 910, "Base", ""));
        objects.push_back(name_class("AnimationCurveNode", 920, "T", "", {props70({prop("d|X", "Number", {0}), prop("d|Y", "Number", {0}), prop("d|Z", "Number", {0})})}));
        // In the new base: 1 s and 3 s. With variant 1 the take's start (1 s in the old base) reads as
        // 327 s in the new one, after every key: the take starts at its first key instead.
        objects.push_back(name_class("AnimationCurve", 930, "", "", {N{"KeyTime", {Larr({kSecondV8, 3 * kSecondV8})}, {}}, N{"KeyValueFloat", {Farr({0, 4})}, {}}}));
        links.push_back(link(910, 900));
        links.push_back(link(920, 910));
        links.push_back(link_property(920, 100, "Lcl Translation"));
        links.push_back(link_property(930, 920, "d|X"));
        const N header{"FBXHeaderExtension", {}, {N{"FBXHeaderVersion", {I(1004)}, {}}, N{"OtherFlags", {}, {N{"TCDefinition", {I(0)}, {}}}}}};
        CommandProcessor p;
        const CommandResult r = run(p, "import_gltf", {{"path", write("time" + std::to_string(variant) + ".fbx", file(objects, links, {header}))}});
        const json clips = r.data.value("clips", json::array());
        CHECK(clips.size() == 1);
        if (clips.empty()) continue;
        // Variant 0 runs from 0 to 3 s (the box waits a second); variant 1 from the first key, 2 s.
        CHECK(std::abs(clips[0].value("length", 0.0) - (variant == 0 ? 3.0 : 2.0)) < 1e-3);
        const auto [lo, hi] = world_box(posed(p.scene(), variant == 0 ? 2.0f : 1.0f), "Box");
        CHECK(std::abs(lo.x - 2.0f) < 1e-2f);
    }
}

void test_overlong_animation() {
    std::printf("  an FBX animation longer than an hour is left out, the model still comes in\n");
    std::vector<N> objects, links;
    add_cube(objects, links, 100, "Box");
    objects.push_back(name_class("AnimationStack", 900, "Forever", ""));
    objects.push_back(name_class("AnimationLayer", 910, "Base", ""));
    objects.push_back(name_class("AnimationCurveNode", 920, "T", "", {props70({prop("d|X", "Number", {0}), prop("d|Y", "Number", {0}), prop("d|Z", "Number", {0})})}));
    objects.push_back(name_class("AnimationCurve", 930, "", "", {N{"KeyTime", {Larr({0, 7200 * kSecondV7})}, {}}, N{"KeyValueFloat", {Farr({0, 1})}, {}}}));
    links.push_back(link(910, 900));
    links.push_back(link(920, 910));
    links.push_back(link_property(920, 100, "Lcl Translation"));
    links.push_back(link_property(930, 920, "d|X"));
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", write("forever.fbx", file(objects, links))}});
    CHECK(p.scene().find_by_name("Box") != nullptr);
    CHECK(warned(r, "longer than an hour"));
    CHECK(r.data.value("clips", json::array()).empty());
}

void test_shape_key_animation() {
    std::printf("  animated FBX shape key weights: the top of a box rises with its key\n");
    std::vector<N> objects, links;
    add_cube(objects, links, 100, "Box");
    // One shape: the top four corners (4..7) 1 m higher; its weight keyed 0 % at 0 s, 100 % at 1 s.
    objects.push_back(name_class("Deformer", 200, "Keys", "BlendShape"));
    objects.push_back(name_class("Deformer", 210, "Tall", "BlendShapeChannel", {N{"DeformPercent", {D(0)}, {}}}));
    objects.push_back(name_class("Geometry", 220, "Tall", "Shape", {N{"Indexes", {Iarr({4, 5, 6, 7})}, {}}, N{"Vertices", {Darr({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1})}, {}}}));
    links.push_back(link(200, 101));
    links.push_back(link(210, 200));
    links.push_back(link(220, 210));
    objects.push_back(name_class("AnimationStack", 900, "Grow", ""));
    objects.push_back(name_class("AnimationLayer", 910, "Base", ""));
    objects.push_back(name_class("AnimationCurveNode", 920, "DeformPercent", "", {props70({prop("d|DeformPercent", "Number", {0})})}));
    objects.push_back(name_class("AnimationCurve", 930, "", "", {N{"KeyTime", {Larr({0, kSecondV7})}, {}}, N{"KeyValueFloat", {Farr({0, 100})}, {}}}));
    links.push_back(link(910, 900));
    links.push_back(link(920, 910));
    links.push_back(link_property(920, 210, "DeformPercent"));
    links.push_back(link_property(930, 920, "d|DeformPercent"));
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", write("grow.fbx", file(objects, links))}});
    CHECK(!warned(r, "shape key"));
    CHECK(r.data.value("clips", json::array()).size() == 1);
    const auto [lo0, hi0] = world_box(posed(p.scene(), 0.0f), "Box");
    const auto [lo1, hi1] = world_box(posed(p.scene(), 1.0f), "Box");
    const auto [lo5, hi5] = world_box(posed(p.scene(), 0.5f), "Box");
    CHECK(std::abs(hi0.z - 1.0f) < 1e-3f);
    CHECK(std::abs(hi5.z - 1.5f) < 1e-2f);
    CHECK(std::abs(hi1.z - 2.0f) < 1e-3f);
}

void test_scale_warnings() {
    std::printf("  FBX scale glTF cannot hold is reported: inherit types, a sheared skeleton\n");
    {
        // MotionBuilder's RrSs (InheritType 0) below a parent scaled unevenly.
        std::vector<N> objects, links;
        objects.push_back(name_class("Model", 300, "Holder", "Null", {props70({prop("Lcl Scaling", "Lcl Scaling", {2, 1, 1})})}));
        links.push_back(link(300, 0));
        add_cube(objects, links, 100, "Box", {prop_int("InheritType", 0), prop("Lcl Rotation", "Lcl Rotation", {0, 0, 45})}, 300);
        CommandProcessor p;
        const CommandResult r = run(p, "import_gltf", {{"path", write("rrss.fbx", file(objects, links))}});
        CHECK(warned(r, "RrSs"));
    }
    {
        // A bone turned 45 degrees under a parent scaled unevenly: sheared.
        std::vector<N> objects, links;
        objects.push_back(name_class("Model", 300, "Holder", "Null", {props70({prop("Lcl Scaling", "Lcl Scaling", {1, 2, 1})})}));
        links.push_back(link(300, 0));
        objects.push_back(name_class("Model", 400, "Bone", "LimbNode", {props70({prop("Lcl Rotation", "Lcl Rotation", {0, 0, 45})})}));
        links.push_back(link(400, 300));
        add_cube(objects, links, 100, "Box");
        const std::vector<double> identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        objects.push_back(name_class("Deformer", 500, "Skin", "Skin"));
        objects.push_back(name_class("Deformer", 510, "Bone", "Cluster",
                                     {N{"Indexes", {Iarr({0, 1, 2, 3, 4, 5, 6, 7})}, {}}, N{"Weights", {Darr({1, 1, 1, 1, 1, 1, 1, 1})}, {}},
                                      N{"Transform", {Darr(identity)}, {}}, N{"TransformLink", {Darr(identity)}, {}}}));
        links.push_back(link(500, 101));
        links.push_back(link(510, 500));
        links.push_back(link(400, 510));
        CommandProcessor p;
        const CommandResult r = run(p, "import_gltf", {{"path", write("sheared.fbx", file(objects, links))}});
        CHECK(warned(r, "sheared"));
    }
    {
        // An even parent scale shears nothing and needs no warning.
        std::vector<N> objects, links;
        objects.push_back(name_class("Model", 300, "Holder", "Null", {props70({prop("Lcl Scaling", "Lcl Scaling", {2, 2, 2})})}));
        links.push_back(link(300, 0));
        add_cube(objects, links, 100, "Box", {prop_int("InheritType", 0), prop("Lcl Rotation", "Lcl Rotation", {0, 0, 45})}, 300);
        CommandProcessor p;
        const CommandResult r = run(p, "import_gltf", {{"path", write("even.fbx", file(objects, links))}});
        CHECK(!warned(r, "RrSs"));
    }
}

// ---- OBJ ------------------------------------------------------------------------------------------

void test_forgiving_obj() {
    std::printf("  OBJ files are read as forgivingly as Blender reads them\n");
    const std::string text =
        "o Good\n"
        "v 0 0 0\nv 1 0 0\nv 1 0 1\n"
        "v \\  \n  0 0 \\\n 1\n"        // a vertex over three lines: (0, 0, 1)
        "v 1 2\n"                       // a number missing: (1, 2, 0)
        "v a b c\n"                     // unreadable: (0, 0, 0), still vertex 6
        "f 1 2 3 4\n"                   // the one good face, a 1 x 1 square
        "f 1 2 1000\n"                  // a vertex that does not exist: skipped
        "f 1/1/1/1 2/1/1/1 3/1/1/1\n"   // corners of four numbers: skipped
        "f //1 //1 //1\n"               // corners without a vertex: skipped
        "f v 1 2\n";                    // unreadable: skipped
    CommandProcessor p;
    const CommandResult r = run(p, "import_mesh", {{"path", write_text("forgiving.obj", text)}});
    CHECK(r.data.value("created", json::array()).size() == 1);
    const Object* good = p.scene().find_by_name("Good");
    CHECK(good != nullptr);
    if (!good) return;
    CHECK(good->shown_mesh()->indices.size() == 6);
    CHECK(std::abs(area(p.scene(), "Good") - 1.0) < 1e-4);
    CHECK(warned(r, "unreadable numbers as 0"));
    CHECK(warned(r, "do not exist"));
    CHECK(warned(r, "more than three numbers"));
    // One warning of each kind, however many lines.
    const std::string all = r.data["warnings"].dump();
    CHECK(all.find("as 0") == all.rfind("as 0"));
}

void test_obj_faces_with_holes() {
    std::printf("  an OBJ face that comes back to a vertex holds a hole; repeats add nothing\n");
    const std::string text =
        "o Frame\n"
        "v -2 0 -2\nv -2 0 2\nv 2 0 2\nv 2 0 -2\nv -1 0 -1\nv -1 0 1\nv 1 0 1\nv 1 0 -1\n"
        "f 1 2 3 4 1 5 6 7 8 5\n"       // a 4 x 4 square around a 2 x 2 hole: 12 m^2
        "o Quad\n"
        "v 3 0 -2\nv 3 0 2\nv 7 0 2\nv 7 0 -2\n"
        "f 9 10 11 12 9 10\n"           // the first two corners again: one 4 x 4 quad
        "o Tri\n"
        "v 8 0 -2\nv 8 0 2\nv 12 0 2\n"
        "f 13 14 15 13 13\n";           // the first corner again, twice: one triangle
    CommandProcessor p;
    run(p, "import_mesh", {{"path", write_text("holes.obj", text)}});
    CHECK(std::abs(area(p.scene(), "Frame") - 12.0) < 1e-4);
    const Object* frame = p.scene().find_by_name("Frame");
    CHECK(frame && frame->shown_mesh()->indices.size() == 3 * 8);
    CHECK(std::abs(area(p.scene(), "Quad") - 16.0) < 1e-4);
    const Object* quad = p.scene().find_by_name("Quad");
    CHECK(quad && quad->shown_mesh()->indices.size() == 6);
    CHECK(std::abs(area(p.scene(), "Tri") - 8.0) < 1e-4);
    // The frame's triangles face the way its outline runs, as the face would.
    if (frame) {
        const Mesh& m = *frame->shown_mesh();
        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) {
            const glm::vec3 n = glm::cross(m.positions[m.indices[t + 1]] - m.positions[m.indices[t]], m.positions[m.indices[t + 2]] - m.positions[m.indices[t]]);
            CHECK(n.z > 0.0f);  // as the outline 1 2 3 4 faces once turned Z up
        }
    }
}

}  // namespace

void run_phase59_tests() {
    test_lights_and_cameras();
    test_time_bases();
    test_overlong_animation();
    test_shape_key_animation();
    test_scale_warnings();
    test_forgiving_obj();
    test_obj_faces_with_holes();
}
