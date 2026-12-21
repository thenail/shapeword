// Phase 4: edge bevel, the modifier stack and its commands.

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/gltf.hpp"
#include "shapeword/ops/bevel.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;
using nlohmann::json;
using test::approx;

namespace {

bool near(double a, double b, double tolerance) {
    return std::abs(a - b) <= tolerance;
}

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// Volume of a box rounded with radius r on every edge (inner box swept by a ball).
double rounded_box_volume(double a, double b, double c, double r) {
    const double x = a - 2 * r, y = b - 2 * r, z = c - 2 * r;
    const double pi = 3.14159265358979;
    return x * y * z + 2 * (x * y + y * z + z * x) * r + pi * (x + y + z) * r * r + 4.0 / 3.0 * pi * r * r * r;
}

void test_bevel() {
    test::context = "bevel";
    const ops::BevelResult round = ops::bevel(ops::make_box({2, 1, 0.5f}), 0.1f, 8);
    CHECK(ops::is_closed(round.mesh));
    CHECK(round.used_width == 0.1f);
    CHECK(approx(round.mesh.bounds().size(), glm::vec3(2, 1, 0.5f), 1e-4f));
    CHECK(near(ops::signed_volume(round.mesh), rounded_box_volume(2, 1, 0.5, 0.1), 0.01));

    const ops::BevelResult chamfer = ops::bevel(ops::make_cube(2.0f), 0.2f, 1);
    CHECK(ops::is_closed(chamfer.mesh));
    const double v = ops::signed_volume(chamfer.mesh);
    CHECK(v < 8.0 - 0.38 && v > 7.5);

    // Too wide: shrunk until it fits, and reported.
    const ops::BevelResult shrunk = ops::bevel(ops::make_box({1, 1, 0.1f}), 0.2f, 3);
    CHECK(ops::is_closed(shrunk.mesh) && shrunk.used_width < 0.05f && shrunk.used_width > 0.02f);

    // Concave edges are filled in: an L-shaped extrusion gains volume there.
    const Mesh ell = ops::make_extrusion({{0, 0}, {2, 0}, {2, 1}, {1, 1}, {1, 2}, {0, 2}}, 1.0f);
    const ops::BevelResult ell_round = ops::bevel(ell, 0.1f, 4);
    CHECK(ops::is_closed(ell_round.mesh));
    CHECK(ops::signed_volume(ell_round.mesh) < 3.0 && ops::signed_volume(ell_round.mesh) > 2.8);

    // Cylinder: only the rims are sharp; the faceted side stays as it is.
    const ops::BevelResult can = ops::bevel(ops::make_cylinder(1.0f, 2.0f, 32), 0.1f, 4);
    CHECK(ops::is_closed(can.mesh));
    CHECK(approx(can.mesh.bounds().size().z, 2.0f, 1e-4f));
    CHECK(ops::signed_volume(can.mesh) < ops::signed_volume(ops::make_cylinder(1.0f, 2.0f, 32)));

    // Boolean results: a block with a hole drilled through it, and a notch cut into an edge.
    const Mesh drilled = ops::boolean(ops::make_box({2, 2, 1}), ops::make_cylinder(0.4f, 3.0f), ops::BooleanOp::Difference);
    const ops::BevelResult drilled_round = ops::bevel(drilled, 0.05f, 3);
    CHECK(ops::is_closed(drilled_round.mesh) && drilled_round.used_width == 0.05f);
    const Mesh notched = ops::boolean(ops::make_cube(2.0f),
                                      ops::transformed(ops::make_cube(1.0f), glm::translate(glm::mat4(1.0f), glm::vec3(1, 1, 0))),
                                      ops::BooleanOp::Difference);
    const ops::BevelResult notched_round = ops::bevel(notched, 0.1f, 3);
    CHECK(ops::is_closed(notched_round.mesh));

    // Nothing sharp: unchanged. Open meshes: rejected.
    const Mesh sphere = ops::make_uv_sphere();
    CHECK(ops::bevel(sphere, 0.1f).mesh.triangle_count() == sphere.triangle_count());
    CHECK(test::throws_invalid_argument([] { ops::bevel(ops::make_plane(), 0.1f); }));
    CHECK(test::throws_invalid_argument([] { ops::bevel(ops::make_cube(), 0.0f); }));
}

const Object& object_named(const CommandProcessor& p, const std::string& name) {
    return *p.scene().find_by_name(name);
}

glm::vec3 shown_size(const CommandProcessor& p, const std::string& name) {
    const Object& o = object_named(p, name);
    return o.shown_mesh()->bounds().size() * glm::abs(o.transform.scale);
}

void test_modifier_stack() {
    test::context = "modifier stack";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Post"}, {"size", 1}, {"location", {3, 0, 0}}}).ok);

    // Mirror across the world X plane, then array along Y.
    CommandResult r = p.execute("add_modifier", {{"name", "Post"}, {"type", "mirror"}});
    CHECK(r.ok && r.data["updated"]["modifiers"][0]["name"] == "Mirror");
    CHECK(approx(shown_size(p, "Post"), glm::vec3(7, 1, 1)));
    CHECK(object_named(p, "Post").mesh->vertex_count() == ops::make_cube().vertex_count());  // own shape untouched
    r = p.execute("add_modifier", {{"name", "Post"}, {"type", "array"}, {"count", 3}, {"offset", {0, 2, 0}}});
    CHECK(r.ok && r.data["updated"]["dimensions"] == json::array({7.0, 5.0, 1.0}));

    // Moving the object re-evaluates: the mirror plane stays at world x = 0.
    CHECK(p.execute("set_transform", {{"name", "Post"}, {"location", {4, 0, 0}}}).ok);
    CHECK(approx(shown_size(p, "Post"), glm::vec3(9, 5, 1)));
    // Scaling does not change the array step, which is in meters.
    CHECK(p.execute("set_transform", {{"name", "Post"}, {"scale", {1, 0.5, 1}}}).ok);
    CHECK(approx(shown_size(p, "Post"), glm::vec3(9, 4.5, 1)));

    r = p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Array"}, {"count", 2}});
    CHECK(r.ok && approx(shown_size(p, "Post"), glm::vec3(9, 2.5, 1)));
    r = p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Mirror"}, {"enabled", false}});
    CHECK(r.ok && approx(shown_size(p, "Post"), glm::vec3(1, 2.5, 1)));
    r = p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Mirror"}, {"width", 0.1}});
    CHECK(!r.ok && contains(error_of(r), "does not apply to a mirror"));
    r = p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Nope"}, {"count", 2}});
    CHECK(!r.ok && contains(error_of(r), "Mirror, Array"));
    r = p.execute("move_modifier", {{"name", "Post"}, {"modifier", "Array"}, {"index", 0}});
    CHECK(r.ok && r.data["updated"]["modifiers"][0]["name"] == "Array");
    r = p.execute("remove_modifier", {{"name", "Post"}, {"modifier", "Mirror"}});
    CHECK(r.ok && p.scene().find_by_name("Post")->modifiers.size() == 1);
    CHECK(p.execute("undo").ok && p.scene().find_by_name("Post")->modifiers.size() == 2);

    // Bevel modifier, with the width in meters even on a scaled object.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Slab"}, {"scale", {2, 1, 0.1}}}).ok);
    r = p.execute("add_modifier", {{"name", "Slab"}, {"type", "bevel"}, {"width", 0.05}, {"segments", 4}});
    CHECK(r.ok && r.data["updated"]["modifiers"][0]["width"] == 0.05);
    CHECK(approx(shown_size(p, "Slab"), glm::vec3(4, 2, 0.2f), 1e-3f));
    r = p.execute("add_modifier", {{"name", "Slab"}, {"type", "bevel"}, {"count", 2}});
    CHECK(!r.ok && contains(error_of(r), "does not apply to a bevel"));
    r = p.execute("add_modifier", {{"name", "Slab"}, {"type", "melt"}});
    CHECK(!r.ok && contains(error_of(r), "unknown modifier type"));
}

void test_boolean_modifier() {
    test::context = "boolean modifier";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Drill"}, {"radius", 0.3}, {"depth", 3}}).ok);
    CommandResult r = p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill"}});
    CHECK(r.ok && r.data.contains("note"));
    CHECK(!object_named(p, "Drill").visible);
    const double drilled = ops::signed_volume(*object_named(p, "Block").shown_mesh());
    CHECK(drilled < 8.0 - 0.5 && drilled > 7.0);

    // Moving the hidden tool moves the hole; moving it away removes it.
    CHECK(p.execute("set_transform", {{"name", "Drill"}, {"location", {0.5, 0, 0}}}).ok);
    CHECK(near(ops::signed_volume(*object_named(p, "Block").shown_mesh()), drilled, 1e-3));
    CHECK(p.execute("set_transform", {{"name", "Drill"}, {"location", {5, 0, 0}}}).ok);
    CHECK(near(ops::signed_volume(*object_named(p, "Block").shown_mesh()), 8.0, 1e-3));

    // Bevel after the boolean rounds the cut edges too.
    CHECK(p.execute("set_transform", {{"name", "Drill"}, {"location", {0, 0, 0}}}).ok);
    r = p.execute("add_modifier", {{"name", "Block"}, {"type", "bevel"}, {"width", 0.05}});
    CHECK(r.ok && ops::is_closed(*object_named(p, "Block").shown_mesh()));

    // Deleting the tool keeps the command working but warns.
    r = p.execute("delete_objects", {{"names", {"Drill"}}});
    CHECK(r.ok && r.data.contains("warnings") && contains(r.data["warnings"][0].get<std::string>(), "no longer exists"));
    CHECK(p.execute("undo").ok && p.scene().find_by_name("Drill") != nullptr);

    // Loops are refused.
    r = p.execute("add_modifier", {{"name", "Drill"}, {"type", "boolean"}, {"object", "Block"}});
    CHECK(!r.ok && contains(error_of(r), "loop"));
    r = p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Block"}});
    CHECK(!r.ok && contains(error_of(r), "its own"));
    // An open tool is refused when added.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}}).ok);
    r = p.execute("add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Sheet"}});
    CHECK(!r.ok && contains(error_of(r), "'Sheet'"));
    CHECK(object_named(p, "Sheet").visible);  // rolled back

    // Apply bakes the result into the object's own shape.
    const std::size_t shown_vertices = object_named(p, "Block").shown_mesh()->vertex_count();
    r = p.execute("apply_modifiers", {{"name", "Block"}});
    CHECK(r.ok && object_named(p, "Block").modifiers.empty());
    CHECK(object_named(p, "Block").mesh->vertex_count() == shown_vertices);

    r = p.execute("set_visibility", {{"names", {"Drill"}}, {"visible", true}});
    CHECK(r.ok && object_named(p, "Drill").visible);
    r = p.execute("get_scene");
    CHECK(r.ok && !r.data["objects"][0].contains("visible"));
}

void write_file(const std::filesystem::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
}

bool import_fails(const std::vector<std::uint8_t>& bytes, const std::string& part) {
    try {
        io::import_gltf(bytes, nullptr);
    } catch (const std::invalid_argument& e) {
        return contains(e.what(), part);
    }
    return false;
}

void test_import() {
    test::context = "glTF import";
    // Round trip through our own exporter: transforms, materials and shapes survive.
    Scene scene;
    scene.add("Box", std::make_shared<const Mesh>(ops::make_box({1, 2, 3})),
              Transform{.translation = {1, 2, 3}, .rotation = {10, 20, 30}, .scale = {1, 2, 0.5f}},
              Material{.base_color = glm::vec3(0.2f, 0.4f, 0.6f), .roughness = 0.3f, .metallic = 1.0f});
    scene.add("Hidden", std::make_shared<const Mesh>(ops::make_cube()));
    scene.objects_for_update()[1].visible = false;
    const io::ImportResult back = io::import_gltf(io::export_glb(scene), nullptr);
    CHECK(back.objects.size() == 1 && back.objects[0].name == "Box");  // hidden objects are not exported
    const io::ImportedObject& box = back.objects[0];
    CHECK(approx(box.transform.translation, glm::vec3(1, 2, 3), 1e-4f));
    CHECK(approx(box.transform.rotation, glm::vec3(10, 20, 30), 1e-2f));
    CHECK(approx(box.transform.scale, glm::vec3(1, 2, 0.5f), 1e-4f));
    CHECK(approx(box.material.base_color, glm::vec3(0.2f, 0.4f, 0.6f)) && box.material.metallic == 1.0f);
    CHECK(near(ops::signed_volume(*box.mesh), 6.0, 1e-3));

    // A JSON .gltf with an embedded buffer: one triangle, no indices, no normals, no material.
    const std::string triangle = R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0,"name":"Tri"}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
        "bufferViews":[{"buffer":0,"byteLength":36}],
        "buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}]})";
    const io::ImportResult tri = io::import_gltf(std::vector<std::uint8_t>(triangle.begin(), triangle.end()), nullptr);
    CHECK(tri.objects.size() == 1 && tri.objects[0].mesh->triangle_count() == 1);
    // glTF (0, 1, 0) is up, which is Shapeword's +Z.
    const glm::vec4 apex = tri.objects[0].transform.matrix() * glm::vec4(tri.objects[0].mesh->positions[2], 1.0f);
    CHECK(approx(glm::vec3(apex), glm::vec3(0, 0, 1), 1e-5f));

    // Broken files are rejected with a message, never read out of bounds.
    std::vector<std::uint8_t> glb = io::export_glb(scene);
    CHECK(import_fails(std::vector<std::uint8_t>(glb.begin(), glb.begin() + 40), "truncated"));
    std::string bad_index = triangle;
    bad_index.replace(bad_index.find("\"count\":3"), 9, "\"count\":9");
    CHECK(import_fails(std::vector<std::uint8_t>(bad_index.begin(), bad_index.end()), "runs past"));
    std::string no_version = R"({"asset":{"version":"1.0"}})";
    CHECK(import_fails(std::vector<std::uint8_t>(no_version.begin(), no_version.end()), "2.0"));
    std::string unknown = R"({"asset":{"version":"2.0"},"extensionsRequired":["EXT_not_a_real_extension"]})";
    CHECK(import_fails(std::vector<std::uint8_t>(unknown.begin(), unknown.end()), "EXT_not_a_real_extension"));
    CHECK(import_fails({'n', 'o', 'p', 'e'}, "neither"));

    // Through the command: relative paths, offset, scale, and buffer files that escape the folder.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_import_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Original"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("export_gltf", {{"path", "cube.glb"}}).ok);
    CommandResult r = p.execute("import_gltf", {{"path", "cube.glb"}, {"location", {5, 0, 0}}, {"scale", 0.5}});
    CHECK(r.ok && r.data["created"] == json::array({"Original.001"}));
    const Object* copy = p.scene().find_by_name("Original.001");
    CHECK(copy && approx(copy->transform.translation, glm::vec3(5, 0, 0.5f), 1e-4f) && approx(copy->transform.scale, glm::vec3(0.5f)));
    CHECK(p.execute("undo").ok && p.scene().objects().size() == 1);

    write_file(dir / "escape.gltf", R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
        "bufferViews":[{"buffer":0,"byteLength":36}], "buffers":[{"byteLength":36,"uri":"../secret.bin"}]})");
    r = p.execute("import_gltf", {{"path", "escape.gltf"}});
    CHECK(!r.ok && contains(error_of(r), "outside its folder"));
    r = p.execute("import_gltf", {{"path", "cube.obj"}});
    CHECK(!r.ok && contains(error_of(r), ".glb, .gltf or .fbx"));
    r = p.execute("import_gltf", {{"path", "missing.glb"}});
    CHECK(!r.ok && contains(error_of(r), "cannot read"));
    std::filesystem::remove_all(dir);
}

}  // namespace

void run_modifier_tests() {
    test_import();
    test_bevel();
    test_modifier_stack();
    test_boolean_modifier();
}
