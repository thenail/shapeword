// Phase 3: modeling operations, the commands that use them, and glTF export.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;
using nlohmann::json;
using test::approx;

namespace {

bool near(double a, double b, double tolerance = 1e-3) {
    return std::abs(a - b) <= tolerance;
}

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

Mesh moved(const Mesh& mesh, const glm::vec3& offset) {
    return ops::transformed(mesh, glm::translate(glm::mat4(1.0f), offset));
}

void test_closed_and_volume() {
    test::context = "mesh tools";
    CHECK(ops::is_closed(ops::make_cube()));
    CHECK(ops::is_closed(ops::make_uv_sphere()));
    CHECK(ops::is_closed(ops::make_cylinder()));
    CHECK(ops::is_closed(ops::make_cone()));
    CHECK(ops::is_closed(ops::make_torus()));
    CHECK(!ops::is_closed(ops::make_plane()));
    CHECK(near(ops::signed_volume(ops::make_cube(2.0f)), 8.0));

    // Mirroring flips winding back so the volume stays positive.
    const Mesh flipped = ops::transformed(ops::make_cube(), glm::scale(glm::mat4(1.0f), glm::vec3(-1, 1, 1)));
    CHECK(near(ops::signed_volume(flipped), 8.0));

    const Mesh row = ops::array(ops::make_cube(1.0f), 3, {2, 0, 0});
    CHECK(row.triangle_count() == 3 * ops::make_cube().triangle_count());
    CHECK(approx(row.bounds().max.x, 4.5f));
    CHECK(test::throws_invalid_argument([] { ops::array(ops::make_cube(), 0, {1, 0, 0}); }));

    const Mesh pair = ops::mirrored(moved(ops::make_cube(1.0f), {2, 0, 0}), 0);
    CHECK(pair.triangle_count() == 2 * ops::make_cube().triangle_count());
    CHECK(approx(pair.bounds().min.x, -2.5f) && approx(pair.bounds().max.x, 2.5f));
    CHECK(near(ops::signed_volume(pair), 2.0));
}

void test_shapes() {
    test::context = "box, extrusion, lathe";
    const Mesh sharp = ops::make_box({1, 2, 3});
    CHECK(ops::is_closed(sharp) && near(ops::signed_volume(sharp), 6.0));
    CHECK(approx(sharp.bounds().size(), glm::vec3(1, 2, 3)));

    const Mesh rounded = ops::make_box({1, 2, 3}, 0.2f, 6);
    CHECK(ops::is_closed(rounded));
    CHECK(approx(rounded.bounds().size(), glm::vec3(1, 2, 3), 1e-3f));
    const double v = ops::signed_volume(rounded);
    CHECK(v < 6.0 && v > 5.8);  // a little volume lost on the rounded edges
    CHECK(test::throws_invalid_argument([] { ops::make_box({1, 1, 1}, 0.6f); }));

    const Mesh slab = ops::make_extrusion({{0, 0}, {2, 0}, {2, 2}, {0, 2}}, 3.0f);
    CHECK(ops::is_closed(slab) && near(ops::signed_volume(slab), 12.0));
    CHECK(approx(slab.bounds().min.z, -1.5f));
    // L shape, clockwise: area 3, volume 3.
    const Mesh ell = ops::make_extrusion({{0, 0}, {0, 2}, {1, 2}, {1, 1}, {2, 1}, {2, 0}}, 1.0f);
    CHECK(ops::is_closed(ell) && near(ops::signed_volume(ell), 3.0));
    CHECK(test::throws_invalid_argument([] { ops::make_extrusion({{0, 0}, {1, 1}, {1, 0}, {0, 1}}, 1.0f); }));  // bow tie
    CHECK(test::throws_invalid_argument([] { ops::make_extrusion({{0, 0}, {1, 0}, {0, 1}}, 0.0f); }));

    // A cylinder of radius 1 and height 2 as a lathe: the inscribed 64-gon gives 6.2731.
    const Mesh can = ops::make_lathe({{0, 0}, {1, 0}, {1, 2}, {0, 2}}, 64);
    CHECK(ops::is_closed(can) && near(ops::signed_volume(can), 6.2731));
    // The same profile listed top to bottom still faces outward.
    const Mesh reversed = ops::make_lathe({{0, 2}, {1, 2}, {1, 0}, {0, 0}}, 64);
    CHECK(near(ops::signed_volume(reversed), 6.2731));
    CHECK(test::throws_invalid_argument([] { ops::make_lathe({{-1, 0}, {1, 1}}); }));
}

void test_booleans() {
    test::context = "boolean";
    const Mesh a = ops::make_cube(2.0f);
    const Mesh shifted = moved(a, {1, 0, 0});
    const Mesh far_away = moved(a, {3, 0, 0});

    const Mesh both = ops::boolean(a, shifted, ops::BooleanOp::Intersection);
    CHECK(ops::is_closed(both) && near(ops::signed_volume(both), 4.0));
    const Mesh merged = ops::boolean(a, far_away, ops::BooleanOp::Union);
    CHECK(near(ops::signed_volume(merged), 16.0));
    const Mesh hollow = ops::boolean(a, ops::make_cube(1.0f), ops::BooleanOp::Difference);
    CHECK(ops::is_closed(hollow) && near(ops::signed_volume(hollow), 7.0));
    const Mesh holed = ops::boolean(a, ops::make_cylinder(0.5f, 3.0f), ops::BooleanOp::Difference);
    CHECK(ops::is_closed(holed) && ops::signed_volume(holed) < 8.0 - 0.7);

    bool open_rejected = false;
    try {
        ops::boolean(a, ops::make_plane(), ops::BooleanOp::Difference);
    } catch (const std::invalid_argument& e) {
        open_rejected = contains(e.what(), "second");
    }
    CHECK(open_rejected);
    CHECK(test::throws_invalid_argument([&] { ops::boolean(a, far_away, ops::BooleanOp::Intersection); }));  // empty
}

void test_modeling_commands() {
    test::context = "modeling commands";
    CommandProcessor p;

    CommandResult r = p.execute("create_primitive", {{"shape", "box"}, {"dimensions", {1, 2, 0.5}}, {"bevel", 0.05},
                                                     {"metallic", 1}, {"roughness", 0.3}});
    CHECK(r.ok && r.data["created"]["name"] == "Box" && r.data["created"]["metallic"] == 1.0);
    CHECK(r.data["created"]["dimensions"] == json::array({1.0, 2.0, 0.5}));
    r = p.execute("create_primitive", {{"shape", "cube"}, {"bevel", 0.1}});
    CHECK(!r.ok && contains(error_of(r), "'bevel' does not apply to a cube"));

    r = p.execute("create_extrusion", {{"points", {{0, 0}, {2, 0}, {2, 1}}}, {"height", 0.5}, {"name", "Wedge"}});
    CHECK(r.ok && r.data["created"]["kind"] == "extrusion");
    r = p.execute("create_extrusion", {{"points", {{0, 0}, {2, 0}}}, {"height", 1}});
    CHECK(!r.ok && contains(error_of(r), "at least 3"));
    r = p.execute("create_lathe", {{"profile", {{0, 0}, {0.5, 0}, {0.3, 1}, {0, 1}}}, {"name", "Vase"}});
    CHECK(r.ok && r.data["created"]["kind"] == "lathe");

    // Difference with transforms: a cube scaled 2 (size 4) at x = 5 minus a size-2 cube at the same spot.
    p.execute("clear_scene");
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"location", {5, 0, 0}}, {"scale", {2, 2, 2}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Cutter"}, {"location", {5, 0, 0}}}).ok);
    const std::size_t depth = p.undo_depth();
    r = p.execute("boolean", {{"target", "Block"}, {"tools", {"Cutter"}}, {"operation", "difference"}});
    CHECK(r.ok && r.data["deleted_tools"] == json::array({"Cutter"}));
    CHECK(p.scene().objects().size() == 1);
    const Object* block = p.scene().find_by_name("Block");
    CHECK(block && block->kind == "mesh" && approx(block->transform.translation, glm::vec3(5, 0, 0)));
    CHECK(block && near(ops::signed_volume(*block->mesh), 7.0));  // local space: (64 - 8) / 2^3
    CHECK(p.execute("undo").ok && p.undo_depth() == depth && p.scene().objects().size() == 2);

    r = p.execute("boolean", {{"target", "Block"}, {"tools", {"Block"}}, {"operation", "union"}});
    CHECK(!r.ok && contains(error_of(r), "both the target and a tool"));
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}}).ok);
    r = p.execute("boolean", {{"target", "Block"}, {"tools", {"Sheet"}}, {"operation", "difference"}});
    CHECK(!r.ok && contains(error_of(r), "'Sheet'"));
    CHECK(p.scene().objects().size() == 3);  // nothing changed
    r = p.execute("boolean", {{"target", "Block"}, {"tools", {"Cutter"}}, {"operation", "subtract"}});
    CHECK(!r.ok && contains(error_of(r), "operation"));

    // Array: world offset 2 on an object scaled 2 is a local step of 1.
    p.execute("clear_scene");
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Post"}, {"scale", {2, 2, 2}}}).ok);
    r = p.execute("array_object", {{"name", "Post"}, {"count", 3}, {"offset", {2, 0, 0}}});
    CHECK(r.ok && r.data["updated"]["dimensions"] == json::array({8.0, 4.0, 4.0}));
    r = p.execute("array_object", {{"name", "Post"}, {"count", 1}, {"offset", {2, 0, 0}}});
    CHECK(!r.ok);

    // Mirror across world x = 0: a unit cube at x = 3 becomes a pair spanning -3.5..3.5.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Leg"}, {"size", 1}, {"location", {3, 0, 0}}}).ok);
    r = p.execute("mirror_object", {{"name", "Leg"}, {"axis", "x"}});
    CHECK(r.ok && r.data["updated"]["dimensions"][0] == 7.0);
    const Object* leg = p.scene().find_by_name("Leg");
    CHECK(leg && near(ops::signed_volume(*leg->mesh), 2.0));
    r = p.execute("mirror_object", {{"name", "Leg"}, {"axis", "w"}});
    CHECK(!r.ok && contains(error_of(r), "axis"));
}

std::uint32_t read32(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

json glb_json(const std::vector<std::uint8_t>& glb) {
    const std::uint32_t length = read32(glb, 12);
    return json::parse(std::string(reinterpret_cast<const char*>(glb.data()) + 20, length));
}

void test_gltf() {
    test::context = "glTF export";
    Scene scene;
    auto cube = std::make_shared<const Mesh>(ops::make_cube());
    scene.add("A", cube, Transform{.translation = {1, 2, 3}}, Material{.base_color = glm::vec3(1, 0, 0)});
    scene.add("B", cube, Transform{.rotation = {0, 0, 90}}, Material{.base_color = glm::vec3(1, 0, 0)});
    scene.add("Floor", std::make_shared<const Mesh>(ops::make_plane()), Transform{}, Material{.metallic = 1.0f});

    const std::vector<std::uint8_t> glb = io::export_glb(scene);
    CHECK(glb.size() > 28 && read32(glb, 0) == 0x46546C67 && read32(glb, 4) == 2);
    CHECK(read32(glb, 8) == glb.size());
    CHECK(read32(glb, 12) % 4 == 0 && read32(glb, 16) == 0x4E4F534A);
    const std::size_t bin_header = 20 + read32(glb, 12);
    CHECK(read32(glb, bin_header + 4) == 0x004E4942);
    CHECK(bin_header + 8 + read32(glb, bin_header) == glb.size());

    const json doc = glb_json(glb);
    CHECK(doc["asset"]["version"] == "2.0");
    CHECK(doc["nodes"].size() == 5);                 // root + 3 objects + the sun
    CHECK(doc["nodes"][0]["children"].size() == 4);
    CHECK(doc["extensions"]["KHR_lights_punctual"]["lights"][0]["type"] == "directional");
    CHECK(doc["meshes"].size() == 2);                // A and B share the cube and its material
    CHECK(doc["materials"].size() == 2);
    CHECK(doc["materials"][1]["doubleSided"] == true);  // the plane is open
    CHECK(doc["materials"][0]["doubleSided"] == false);
    CHECK(doc["nodes"][1]["translation"] == json::array({1.0, 2.0, 3.0}));
    CHECK(doc["accessors"][0]["max"] == json::array({1.0, 1.0, 1.0}));
    CHECK(doc["buffers"][0]["byteLength"] == read32(glb, bin_header));

    const std::vector<std::uint8_t> only_floor = io::export_glb(scene, {scene.find_by_name("Floor")->id});
    CHECK(glb_json(only_floor)["nodes"].size() == 2);
    CHECK(test::throws_invalid_argument([] { io::export_glb(Scene()); }));

    // Through the command, into a temporary export directory.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "torus"}}).ok);
    CommandResult r = p.execute("export_gltf", {{"path", "ring.glb"}});
    CHECK(r.ok && std::filesystem::file_size(dir / "ring.glb") == r.data["bytes"].get<std::size_t>());
    CHECK(p.undo_depth() == 1);  // exporting is not an undo step
    r = p.execute("export_gltf", {{"path", "ring.glb"}});
    CHECK(!r.ok && contains(error_of(r), "overwrite"));
    CHECK(p.execute("export_gltf", {{"path", "ring.glb"}, {"overwrite", true}}).ok);
    r = p.execute("export_gltf", {{"path", "ring.obj"}});
    CHECK(!r.ok && contains(error_of(r), ".glb"));
    r = p.execute("export_gltf", {{"path", "missing/ring.glb"}});
    CHECK(!r.ok && contains(error_of(r), "does not exist"));
    r = p.execute("export_gltf", {{"path", "x.glb"}, {"names", {"Nope"}}});
    CHECK(!r.ok && contains(error_of(r), "Nope"));
    std::filesystem::remove_all(dir);
}

}  // namespace

void run_modeling_tests() {
    test_closed_and_volume();
    test_shapes();
    test_booleans();
    test_modeling_commands();
    test_gltf();
}
