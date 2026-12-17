// Phase 12: texture coordinates and collections.

#include <cmath>
#include <filesystem>
#include <string>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/uv_project.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// The coordinates at the vertex nearest to `point`.
glm::vec2 uv_near(const Mesh& mesh, const glm::vec3& point) {
    std::size_t best = 0;
    for (std::size_t i = 1; i < mesh.positions.size(); ++i) {
        if (glm::distance(mesh.positions[i], point) < glm::distance(mesh.positions[best], point)) best = i;
    }
    return mesh.uvs[best];
}

bool no_seam_jumps(const Mesh& mesh) {
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const float a = mesh.uvs[mesh.indices[t]].x, b = mesh.uvs[mesh.indices[t + 1]].x, c = mesh.uvs[mesh.indices[t + 2]].x;
        if (std::max({a, b, c}) - std::min({a, b, c}) > 0.5f) return false;
    }
    return true;
}

double uv_area(const Mesh& mesh, std::size_t t) {
    const glm::vec2 a = mesh.uvs[mesh.indices[t]], b = mesh.uvs[mesh.indices[t + 1]], c = mesh.uvs[mesh.indices[t + 2]];
    return 0.5 * std::abs(static_cast<double>((b - a).x) * (c - a).y - static_cast<double>((b - a).y) * (c - a).x);
}

double area(const Mesh& mesh, std::size_t t) {
    const glm::vec3 a = mesh.positions[mesh.indices[t]], b = mesh.positions[mesh.indices[t + 1]], c = mesh.positions[mesh.indices[t + 2]];
    return 0.5 * glm::length(glm::cross(b - a, c - a));
}

void test_projections() {
    test::context = "uv projections";
    // Cylinder: the front (-y) at mid height is the middle of the image; the seam is at the back.
    const Mesh can = ops::make_cylinder(1.0f, 2.0f, 32);
    const Mesh wrapped = ops::project_uvs(can, ops::UvProjection::Cylinder, 2);
    CHECK(wrapped.uvs.size() == wrapped.positions.size() && wrapped.triangle_count() == can.triangle_count());
    CHECK(wrapped.positions.size() > can.positions.size());  // split along the seam
    CHECK(test::approx(uv_near(wrapped, glm::vec3(0, -1, 1)), glm::vec2(0.5f, 0.0f), 1e-3f));  // front top
    CHECK(test::approx(uv_near(wrapped, glm::vec3(0, -1, -1)), glm::vec2(0.5f, 1.0f), 1e-3f)); // front bottom
    // Reading left to right from outside: a little to the viewer's right (+x seen from the front) is further along.
    CHECK(uv_near(wrapped, glm::vec3(std::sin(0.4f), -std::cos(0.4f), 1)).x > 0.5f);
    CHECK(no_seam_jumps(wrapped));
    // Sphere: the poles are the top and bottom rows.
    const Mesh globe = ops::project_uvs(ops::make_uv_sphere(1.0f, 32, 16), ops::UvProjection::Sphere, 2);
    CHECK(test::approx(uv_near(globe, glm::vec3(0, 0, 1)).y, 0.0f, 1e-3f) && test::approx(uv_near(globe, glm::vec3(0, 0, -1)).y, 1.0f, 1e-3f));
    CHECK(test::approx(uv_near(globe, glm::vec3(0, -1, 0)), glm::vec2(0.5f, 0.5f), 0.04f));
    CHECK(no_seam_jumps(globe));
    // Plane from above: the top-left corner (min x, max y) is (0, 0); tiling repeats per meter.
    const Mesh floor = ops::make_plane(4.0f);
    CHECK(test::approx(uv_near(ops::project_uvs(floor, ops::UvProjection::Plane, 2), glm::vec3(-2, 2, 0)), glm::vec2(0, 0), 1e-5f));
    CHECK(test::approx(uv_near(ops::project_uvs(floor, ops::UvProjection::Plane, 2, 0.5f), glm::vec3(2, 2, 0)), glm::vec2(4, -4), 1e-4f));
    // Box: the front face reads upright from the front.
    const Mesh box = ops::project_uvs(ops::make_cube(2.0f), ops::UvProjection::Box, 2);
    bool front_ok = false;
    for (std::size_t i = 0; i < box.positions.size(); ++i) {
        if (box.positions[i] == glm::vec3(-1, -1, 1) && box.normals[i].y < -0.5f) front_ok = test::approx(box.uvs[i], glm::vec2(0, 0), 1e-5f);
    }
    CHECK(front_ok);
    // Smart: every face of a cube gets its own patch, all inside the square, none overlapping, at one scale.
    const Mesh cube = ops::make_cube(2.0f);
    const Mesh smart = ops::project_uvs(cube, ops::UvProjection::Smart);
    bool inside = true;
    for (const glm::vec2& c : smart.uvs) inside = inside && c.x >= 0.0f && c.x <= 1.0f && c.y >= 0.0f && c.y <= 1.0f;
    double total = 0.0;
    const double ratio = uv_area(smart, 0) / area(smart, 0);
    bool uniform = true;
    for (std::size_t t = 0; t + 2 < smart.indices.size(); t += 3) {
        total += uv_area(smart, t);
        uniform = uniform && std::abs(uv_area(smart, t) / area(smart, t) - ratio) < 1e-4 * ratio + 1e-9;
    }
    CHECK(inside && uniform && total > 0.3 && total <= 1.0);
    // No two patches overlap: sample the square and count how many triangles cover each point.
    int overlaps = 0;
    for (int y = 0; y < 40; ++y) {
        for (int x = 0; x < 40; ++x) {
            const glm::vec2 p((x + 0.5f) / 40.0f, (y + 0.5f) / 40.0f);
            int covering = 0;
            for (std::size_t t = 0; t + 2 < smart.indices.size(); t += 3) {
                const glm::vec2 a = smart.uvs[smart.indices[t]], b = smart.uvs[smart.indices[t + 1]], c = smart.uvs[smart.indices[t + 2]];
                const auto side = [](glm::vec2 o, glm::vec2 d, glm::vec2 q) { return (d.x - o.x) * (q.y - o.y) - (d.y - o.y) * (q.x - o.x); };
                const float s1 = side(a, b, p), s2 = side(b, c, p), s3 = side(c, a, p);
                if ((s1 > 0 && s2 > 0 && s3 > 0) || (s1 < 0 && s2 < 0 && s3 < 0)) ++covering;
            }
            if (covering > 1) ++overlaps;
        }
    }
    CHECK(overlaps == 0);
    // A smooth sphere stays inside the square too.
    const Mesh ball = ops::project_uvs(ops::make_uv_sphere(1.0f, 24, 12), ops::UvProjection::Smart);
    bool ball_inside = true;
    for (const glm::vec2& c : ball.uvs) ball_inside = ball_inside && c.x >= -1e-5f && c.x <= 1.0f + 1e-5f && c.y >= -1e-5f && c.y <= 1.0f + 1e-5f;
    CHECK(ball_inside);
}

void test_uv_modifier() {
    test::context = "uv_project modifier";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Crate"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Crate"}, {"type", "bevel"}}).ok);  // bevel drops coordinates...
    CommandResult r = p.execute("add_modifier", {{"name", "Crate"}, {"type", "uv_project"}});
    CHECK(r.ok && contains(r.data.value("note", std::string()), "'uv'"));  // ...the projection after it brings them back
    CHECK(r.data["updated"]["modifiers"][1]["projection"] == "smart");
    const Object& crate = *p.scene().find_by_name("Crate");
    CHECK(crate.material.image_mapping == ImageMapping::UV && crate.shown_mesh()->uvs.size() == crate.shown_mesh()->positions.size());
    CHECK(p.execute("set_modifier", {{"name", "Crate"}, {"modifier", "Uv_project"}, {"projection", "cylinder"}, {"axis", "x"}}).ok);
    CHECK(p.execute("get_scene").data["objects"][0]["modifiers"][1]["axis"] == "x");
    CHECK(contains(error_of(p.execute("set_modifier", {{"name", "Crate"}, {"modifier", "Uv_project"}, {"projection", "cone"}})), "projection"));
    CHECK(contains(error_of(p.execute("set_modifier", {{"name", "Crate"}, {"modifier", "Uv_project"}, {"thickness", 1}})), "does not apply"));
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    const Modifier& m = loaded.scene.find_by_name("Crate")->modifiers[1];
    CHECK(m.type == ModifierType::UvProject && m.uv_projection == 2 && m.deform_axis == 0);
}

void test_collections() {
    test::context = "collections";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_collection_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {1, 1, 0.1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Leg"}, {"size", 0.1}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Leg"}}, {"parent", "Table"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Lamp"}}).ok);
    CommandResult r = p.execute("set_collection", {{"names", {"Table"}}, {"collection", "Furniture"}});
    CHECK(r.ok && r.data["changed"] == 2 && r.data["collection"]["objects"] == 2);  // the leg comes along
    CHECK(p.scene().find_by_name("Leg")->collection == "Furniture");
    r = p.execute("get_scene", {{"collection", "Furniture"}});
    CHECK(r.ok && r.data["objects"].size() == 2 && r.data["matching"] == 2 && r.data["objects"][0]["collection"] == "Furniture");
    CHECK(r.data["collections"][0]["name"] == "Furniture" && r.data["collections"][0]["objects"] == 2);
    CHECK(p.execute("get_scene", {{"parent", "Table"}}).data["objects"].size() == 1);
    // Act on the whole collection.
    CHECK(p.execute("set_visibility", {{"collection", "Furniture"}, {"visible", false}}).ok);
    CHECK(!p.scene().find_by_name("Table")->visible && !p.scene().find_by_name("Leg")->visible && p.scene().find_by_name("Lamp")->visible);
    CHECK(p.execute("set_visibility", {{"collection", "Furniture"}, {"visible", true}}).ok);
    r = p.execute("export_gltf", {{"path", "furniture.glb"}, {"collection", "Furniture"}});
    CHECK(r.ok && r.data["object_count"] == 2);
    CHECK(contains(error_of(p.execute("set_visibility", {{"collection", "Plants"}, {"visible", false}})), "'Furniture'"));
    CHECK(contains(error_of(p.execute("set_visibility", {{"visible", false}})), "'names' or 'collection'"));
    // Scene files keep collections.
    CHECK(io::load_scene(io::save_scene(p.scene(), "test")).scene.find_by_name("Leg")->collection == "Furniture");
    // Out again, then deleting a collection.
    CHECK(p.execute("set_collection", {{"names", {"Leg"}}, {"collection", ""}}).ok && p.scene().find_by_name("Leg")->collection.empty());
    CHECK(p.execute("set_collection", {{"names", {"Leg"}}, {"collection", "Furniture"}}).ok);
    r = p.execute("delete_objects", {{"collection", "Furniture"}});
    CHECK(r.ok && r.data["count"] == 2 && p.scene().objects().size() == 1);

    // Big scenes: the listing stops at 150 and points to filters; the summary counts.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Field"}, {"size", 40}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Stone"}, {"size", 0.1}, {"location", {0, 0, 9}}}).ok);
    CHECK(p.execute("scatter_objects", {{"source", "Stone"}, {"target", "Field"}, {"count", 200}, {"uncovered_only", false}}).ok);
    r = p.execute("get_scene");
    CHECK(r.ok && r.data["objects"].size() == 150 && contains(r.data["truncated"], "filter") && r.data["object_count"] == 204);
    r = p.execute("get_scene", {{"summary", true}});
    CHECK(r.ok && !r.data.contains("objects") && r.data["kinds"]["cube"] == 201 && r.data["large_groups"][0]["children"] == 200);
    CHECK(p.execute("get_scene", {{"parent", "Stone scatter"}}).data["objects"].size() == 200);
    std::filesystem::remove_all(dir);
}

}  // namespace

void run_phase12_tests() {
    test_projections();
    test_uv_modifier();
    test_collections();
}
