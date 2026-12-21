// Phase 61: skeletons without a mesh. FBX files that hold only a rig (a skeleton exported on its own,
// the bones of an animation file) come in as bones, as in Blender, instead of being refused; their
// animations play on them, with a warning that 'rig' puts them onto a character instead. A glTF skin
// that no mesh uses comes in as bones too. Characters whose skeleton bends a mesh are as before.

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

std::filesystem::path folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p61";
    std::filesystem::create_directories(dir);
    return dir;
}

std::string write(const std::string& name, const std::vector<std::uint8_t>& bytes) {
    const std::filesystem::path path = folder() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path.string();
}

std::vector<std::uint8_t> file(std::vector<N> objects, std::vector<N> links) {
    const N settings{"GlobalSettings", {}, {props70({prop_int("UpAxis", 2), prop_int("UpAxisSign", 1), prop_int("FrontAxis", 1), prop_int("FrontAxisSign", -1),
                                                      prop_int("CoordAxis", 0), prop_int("CoordAxisSign", 1), prop("UnitScaleFactor", "double", {100.0})})}};
    return Writer(7400).finish({settings, N{"Objects", {}, std::move(objects)}, N{"Connections", {}, std::move(links)}});
}

N translated(const char* record_class, std::int64_t id, const char* name, glm::dvec3 t) {
    return name_class("Model", id, name, record_class, {props70({prop("Lcl Translation", "Lcl Translation", {t.x, t.y, t.z})})});
}

// An armature (a Null) holding hips, spine and head, one above the other: Z up, in meters.
void add_skeleton(std::vector<N>& objects, std::vector<N>& links) {
    objects.push_back(translated("Null", 200, "Armature", {0, 0, 0}));
    objects.push_back(translated("LimbNode", 210, "Hips", {0, 0, 1}));
    objects.push_back(translated("LimbNode", 220, "Spine", {0, 0, 0.5}));
    objects.push_back(translated("LimbNode", 230, "Head", {0, 0, 0.3}));
    links.push_back(link(200, 0));
    links.push_back(link(210, 200));
    links.push_back(link(220, 210));
    links.push_back(link(230, 220));
}

void add_cube(std::vector<N>& objects, std::vector<N>& links) {
    objects.push_back(name_class("Geometry", 101, "Box", "Mesh",
                                 {N{"Vertices", {Darr({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1})}, {}},
                                  N{"PolygonVertexIndex", {Iarr({0, 3, 2, ~1, 4, 5, 6, ~7, 0, 1, 5, ~4, 1, 2, 6, ~5, 2, 3, 7, ~6, 3, 0, 4, ~7})}, {}}}));
    objects.push_back(translated("Mesh", 100, "Box", {3, 0, 0}));
    links.push_back(link(101, 100));
    links.push_back(link(100, 0));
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

glm::vec3 head(const Scene& scene, const char* name) {
    const Object* o = scene.find_by_name(name);
    return o ? glm::vec3(scene.world_matrix(*o)[3]) : glm::vec3(-99.0f);
}

bool near(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-4f; }

int bones(const Scene& scene) {
    int n = 0;
    for (const Object& o : scene.objects()) n += o.type == ObjectType::Bone ? 1 : 0;
    return n;
}

void test_bare_skeleton() {
    std::printf("  an FBX skeleton without a mesh comes in as bones\n");
    std::vector<N> objects, links;
    add_skeleton(objects, links);
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", write("skeleton.fbx", file(objects, links))}});
    CHECK(warned(r, "skeleton without a mesh"));
    CHECK(!warned(r, "'rig'"));  // nothing to put onto a character
    CHECK(bones(p.scene()) == 3);
    const Object* spine = p.scene().find_by_name("Spine");
    const Object* hips = p.scene().find_by_name("Hips");
    CHECK(spine && hips && spine->parent == hips->id);
    CHECK(near(head(p.scene(), "Hips"), {0, 0, 1}));
    CHECK(near(head(p.scene(), "Spine"), {0, 0, 1.5f}));
    CHECK(near(head(p.scene(), "Head"), {0, 0, 1.8f}));
    // Each bone reaches up to the next; the last carries on the line.
    if (hips) CHECK(std::abs(glm::length(hips->bone.tail) - 0.5f) < 1e-4f);
}

void test_animated_skeleton() {
    std::printf("  its animation plays on it, and 'rig' is named for putting it on a character\n");
    std::vector<N> objects, links;
    add_skeleton(objects, links);
    objects.push_back(name_class("AnimationStack", 900, "Sway", ""));
    objects.push_back(name_class("AnimationLayer", 910, "Base", ""));
    objects.push_back(name_class("AnimationCurveNode", 920, "T", "", {props70({prop("d|X", "Number", {0}), prop("d|Y", "Number", {0}), prop("d|Z", "Number", {1})})}));
    objects.push_back(name_class("AnimationCurve", 930, "", "", {N{"KeyTime", {Larr({0, 46186158000})}, {}}, N{"KeyValueFloat", {Farr({0, 2})}, {}}}));
    links.push_back(link(910, 900));
    links.push_back(link(920, 910));
    links.push_back(link_property(920, 210, "Lcl Translation"));
    links.push_back(link_property(930, 920, "d|X"));
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", write("sway.fbx", file(objects, links))}});
    CHECK(warned(r, "'rig'"));
    const json clips = r.data.value("clips", json::array());
    CHECK(clips.size() == 1 && std::abs(clips[0].value("length", 0.0) - 1.0) < 1e-3);
    const Scene at_end = posed(p.scene(), 1.0f);
    CHECK(near(head(at_end, "Hips"), {2, 0, 1}));
    CHECK(near(head(at_end, "Head"), {2, 0, 1.8f}));
}

void test_mesh_beside_skeleton() {
    std::printf("  a mesh and a skeleton that bends nothing both come in; an empty file is refused\n");
    std::vector<N> objects, links;
    add_skeleton(objects, links);
    add_cube(objects, links);
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", write("both.fbx", file(objects, links))}});
    CHECK(!warned(r, "skeleton without a mesh"));
    CHECK(p.scene().find_by_name("Box") != nullptr);
    CHECK(bones(p.scene()) == 3);

    std::vector<N> empty_objects, empty_links;
    empty_objects.push_back(translated("Null", 200, "Nothing", {0, 0, 0}));
    empty_links.push_back(link(200, 0));
    const CommandResult none = p.execute("import_gltf", {{"path", write("nothing.fbx", file(empty_objects, empty_links))}});
    CHECK(!none.ok && none.data.dump().find("skeletons") != std::string::npos);
}

void test_gltf_skin_without_mesh() {
    std::printf("  a glTF skin that no mesh uses comes in as bones\n");
    const json doc = {{"asset", {{"version", "2.0"}}},
                      {"scenes", {{{"nodes", {0}}}}},
                      {"nodes", {{{"name", "Root"}, {"children", {1}}, {"translation", {0, 1, 0}}},  // glTF is Y up: 1 m up
                                 {{"name", "Tip"}, {"translation", {0, 0.5, 0}}}}},
                      {"skins", {{{"joints", {0, 1}}}}}};
    const std::filesystem::path path = folder() / "skin.gltf";
    std::ofstream(path, std::ios::binary) << doc.dump();
    CommandProcessor p;
    const CommandResult r = run(p, "import_gltf", {{"path", path.string()}});
    CHECK(warned(r, "skeleton without a mesh"));
    CHECK(bones(p.scene()) == 2);
    CHECK(near(head(p.scene(), "Tip"), {0, 0, 1.5f}));
}

}  // namespace

void run_phase61_tests() {
    test_bare_skeleton();
    test_animated_skeleton();
    test_mesh_beside_skeleton();
    test_gltf_skin_without_mesh();
}
