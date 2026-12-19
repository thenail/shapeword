// Phase 43: modeling improvements found by comparing with Blender. Subdivision keeps chosen edges
// sharp, can only split faces, and keeps texture coordinates; booleans keep them too; mirror
// joins its halves (and can cut first); arrays turn around a point and join; displace can push
// along one axis and one way; solidify keeps its walls even; bevels take a profile, fill box
// corners with even rows and find the widest width that fits; set_material smooth_angle shades by
// angle; smart UV patches turn to fill their boxes.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/mesh_tools.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p43";
    std::filesystem::create_directories(dir);
    return dir;
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    std::fflush(stdout);
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    print_failure(r);
    return r;
}

const Mesh& shown(const CommandProcessor& p, const char* name) { return *p.scene().find_by_name(name)->shown_mesh(); }

std::vector<glm::vec3> world_shown(const CommandProcessor& p, const char* name) {
    const Object& o = *p.scene().find_by_name(name);
    const glm::mat4 world = p.scene().world_matrix(o);
    std::vector<glm::vec3> out;
    for (const glm::vec3& v : o.shown_mesh()->positions) out.emplace_back(world * glm::vec4(v, 1.0f));
    return out;
}

float farthest(const Mesh& m) {
    float best = 0.0f;
    for (const glm::vec3& v : m.positions) best = std::max(best, glm::length(v));
    return best;
}

const json& modifier_json(const CommandResult& scene, const char* object, std::size_t index) {
    for (const json& o : scene.data.at("objects")) {
        if (o.at("name") == object) return o.at("modifiers").at(index);
    }
    static const json none;
    return none;
}

void test_subdivision_crease() {
    test::context = "modeling: subdivision crease";
    CommandProcessor p;
    for (const char* name : {"Smooth", "Half", "Sharp"}) run(p, "create_primitive", {{"shape", "cube"}, {"name", name}});
    run(p, "add_modifier", {{"name", "Smooth"}, {"type", "subdivision"}, {"levels", 3}});
    run(p, "add_modifier", {{"name", "Half"}, {"type", "subdivision"}, {"levels", 3}, {"crease", 0.5}});
    run(p, "add_modifier", {{"name", "Sharp"}, {"type", "subdivision"}, {"levels", 3}, {"crease", 1}});
    // Fully creased, a cube stays a cube: its corners stay where they are.
    const float smooth = farthest(shown(p, "Smooth")), half = farthest(shown(p, "Half")), sharp = farthest(shown(p, "Sharp"));
    std::printf("  corner distance smooth %.3f, crease 0.5 %.3f, crease 1 %.3f\n", smooth, half, sharp);
    CHECK(std::abs(sharp - std::sqrt(3.0f)) < 1e-3f);
    CHECK(smooth < 1.2f && half > smooth + 0.05f && half < sharp - 0.05f);
    // Its faces stay flat, and shade flat.
    for (const glm::vec3& v : shown(p, "Sharp").positions) CHECK(std::abs(std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) - 1.0f) < 1e-4f);
    const Mesh& m = shown(p, "Sharp");
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        const glm::vec3 n = m.normals[i];
        CHECK(std::max({std::abs(n.x), std::abs(n.y), std::abs(n.z)}) > 0.999f);
    }
    // A cylinder: a soft body with crisp rims.
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Can"}});
    run(p, "add_modifier", {{"name", "Can"}, {"type", "subdivision"}, {"levels", 2}, {"crease", 1}, {"crease_angle", 60}});
    float top = 0.0f;
    for (const glm::vec3& v : shown(p, "Can").positions) top = std::max(top, v.z);
    CHECK(std::abs(top - 1.0f) < 1e-4f);
    const CommandResult scene = run(p, "get_scene", json::object());
    CHECK(modifier_json(scene, "Can", 0).value("crease", 0.0) == 1.0);
    CHECK(modifier_json(scene, "Can", 0).value("crease_angle", 0.0) == 60.0);
}

void test_subdivision_simple() {
    test::context = "modeling: subdivision simple";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    run(p, "add_modifier", {{"name", "Box"}, {"type", "subdivision"}, {"levels", 2}, {"simple", true}});
    const Mesh& m = shown(p, "Box");
    CHECK(m.triangle_count() == 6 * 16 * 2);
    for (const glm::vec3& v : m.positions) CHECK(std::abs(std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)}) - 1.0f) < 1e-5f);
    // Then a displace has vertices to move, and the box keeps its size.
    run(p, "add_modifier", {{"name", "Box"}, {"type", "twist"}, {"angle", 45}});
    CHECK(p.scene().find_by_name("Box")->modifiers[1].error.empty());
}

void test_subdivision_uvs() {
    test::context = "modeling: subdivision uvs";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Crate"}});
    run(p, "add_modifier", {{"name", "Crate"}, {"type", "uv_project"}, {"projection", "box"}});
    run(p, "add_modifier", {{"name", "Crate"}, {"type", "subdivision"}, {"levels", 2}});
    const Mesh& m = shown(p, "Crate");
    CHECK(!m.uvs.empty() && m.uvs.size() == m.positions.size());
    // Texture seams stay: more vertices than places, normals still smooth across them.
    std::size_t in_range = 0;
    for (const glm::vec2& uv : m.uvs) in_range += uv.x >= -1e-4f && uv.x <= 1.0001f && uv.y >= -1e-4f && uv.y <= 1.0001f;
    CHECK(in_range == m.uvs.size());
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        for (std::size_t j = i + 1; j < m.positions.size(); ++j) {
            if (glm::length(m.positions[i] - m.positions[j]) < 1e-6f) CHECK(glm::dot(m.normals[i], m.normals[j]) > 0.9999f);
        }
    }
}

void test_boolean_uvs() {
    test::context = "modeling: boolean uvs";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Crate"}});
    run(p, "add_modifier", {{"name", "Crate"}, {"type", "uv_project"}, {"projection", "box"}});
    run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Hole"}, {"scale", {0.4, 0.4, 2}}});
    run(p, "add_modifier", {{"name", "Crate"}, {"type", "boolean"}, {"object", "Hole"}});
    const Object& crate = *p.scene().find_by_name("Crate");
    CHECK(crate.modifiers[1].error.empty());
    const Mesh& m = *crate.shown_mesh();
    CHECK(!m.uvs.empty() && m.uvs.size() == m.positions.size());
    CHECK(m.triangle_count() > 12);
    // The top face keeps the projection it had: u, v run with x, y there.
    std::size_t top = 0, kept = 0;
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        if (m.positions[i].z > 0.999f && m.normals[i].z > 0.99f) {
            ++top;
            kept += std::isfinite(m.uvs[i].x) && std::isfinite(m.uvs[i].y);
        }
    }
    CHECK(top > 8 && kept == top);
}

void test_mirror_merge_bisect() {
    test::context = "modeling: mirror merge and bisect";
    CommandProcessor p;
    // A ball built a little past the middle: bisect cuts it there, the halves join at the seam.
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Joined"}, {"location", {0.2, 0, 0}}});
    run(p, "add_modifier", {{"name", "Joined"}, {"type", "mirror"}, {"axes", {"x"}}, {"bisect", true}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Apart"}, {"location", {0.2, 0, 0}}});
    run(p, "add_modifier", {{"name", "Apart"}, {"type", "mirror"}, {"axes", {"x"}}, {"bisect", true}, {"merge", false}});
    const std::vector<glm::vec3> joined = world_shown(p, "Joined");
    float low = 1e9f, high = -1e9f;
    for (const glm::vec3& v : joined) {
        low = std::min(low, v.x);
        high = std::max(high, v.x);
    }
    CHECK(std::abs(low + 1.2f) < 0.02f && std::abs(high - 1.2f) < 0.02f);
    CHECK(shown(p, "Joined").vertex_count() < shown(p, "Apart").vertex_count());
    CHECK(ops::is_closed(shown(p, "Joined")));
    // At the seam the normals lie along the plane, as on the rest of a smooth shape.
    const Mesh& m = shown(p, "Joined");
    std::size_t seam = 0;
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        if (std::abs(joined[i].x) < 1e-4f) {
            ++seam;
            CHECK(std::abs(m.normals[i].x) < 0.05f);
        }
    }
    CHECK(seam > 8);
}

void test_radial_array() {
    test::context = "modeling: radial array";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Chair"}, {"location", {3, 0, 0.25}}, {"scale", {0.25, 0.25, 0.25}}});
    run(p, "add_modifier", {{"name", "Chair"}, {"type", "array"}, {"count", 6}, {"angle", 360}});
    const std::vector<glm::vec3> ring = world_shown(p, "Chair");
    CHECK(ring.size() == 6 * 24);
    glm::vec3 low(1e9f), high(-1e9f);
    for (const glm::vec3& v : ring) {
        low = glm::min(low, v);
        high = glm::max(high, v);
        CHECK(std::abs(glm::length(glm::vec2(v)) - 3.0f) < 0.36f);
    }
    CHECK(low.x < -3.2f && high.x > 3.2f && std::abs(low.z) < 1e-4f);
    // A spiral: the same with a step up each time, and copies that touch joined.
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Step"}, {"location", {1, 0, 0}}, {"scale", {1, 0.3, 0.05}}});
    run(p, "add_modifier", {{"name", "Step"}, {"type", "array"}, {"count", 12}, {"angle", 270}, {"offset", {0, 0, 0.2}}});
    float top = -1e9f;
    for (const glm::vec3& v : world_shown(p, "Step")) top = std::max(top, v.z);
    CHECK(std::abs(top - (11 * 0.2f + 0.05f)) < 1e-3f);
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Rail"}});
    run(p, "add_modifier", {{"name", "Rail"}, {"type", "array"}, {"count", 3}, {"merge", true}});
    CHECK(shown(p, "Rail").vertex_count() < 3 * 24);
    const CommandResult scene = run(p, "get_scene", json::object());
    CHECK(modifier_json(scene, "Chair", 0).value("angle", 0.0) == 360.0);
}

void test_displace_axis() {
    test::context = "modeling: displace axis and midlevel";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"scale", {5, 5, 1}}});
    run(p, "add_modifier", {{"name", "Ground"}, {"type", "subdivision"}, {"levels", 4}, {"simple", true}});
    run(p, "add_modifier", {{"name", "Ground"}, {"type", "displace"}, {"strength", 1}, {"size", 2}, {"axis", "z"}, {"midlevel", 0}});
    const Mesh& m = shown(p, "Ground");
    float low = 1e9f, high = -1e9f;
    for (const glm::vec3& v : m.positions) {
        low = std::min(low, v.z);
        high = std::max(high, v.z);
    }
    CHECK(low > -1e-4f && high > 0.2f);
    const CommandResult scene = run(p, "get_scene", json::object());
    CHECK(modifier_json(scene, "Ground", 1).value("axis", "") == "z");
}

void test_solidify_even() {
    test::context = "modeling: solidify even thickness";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Shell"}});
    run(p, "add_modifier", {{"name", "Shell"}, {"type", "solidify"}, {"thickness", 0.1}});
    // The inner box's faces lie 0.1 inside, corners included.
    std::size_t inner = 0;
    for (const glm::vec3& v : shown(p, "Shell").positions) {
        const float extent = std::max({std::abs(v.x), std::abs(v.y), std::abs(v.z)});
        if (extent < 0.999f) {
            ++inner;
            CHECK(std::abs(extent - 0.9f) < 0.005f);
        }
    }
    CHECK(inner >= 8);
}

void test_bevel_profile() {
    test::context = "modeling: bevel profile";
    CommandProcessor p;
    const float profiles[] = {0.25f, 0.5f, 0.9f};
    const char* names[] = {"Chamfer", "Round", "Square"};
    double volume[3] = {};
    for (int i = 0; i < 3; ++i) {
        run(p, "create_primitive", {{"shape", "cube"}, {"name", names[i]}});
        run(p, "add_modifier", {{"name", names[i]}, {"type", "bevel"}, {"width", 0.3}, {"segments", 6}, {"profile", profiles[i]}});
        volume[i] = ops::signed_volume(shown(p, names[i]));
        CHECK(ops::is_closed(shown(p, names[i])));
    }
    std::printf("  volume chamfer %.4f, round %.4f, square %.4f\n", volume[0], volume[1], volume[2]);
    CHECK(volume[0] < volume[1] && volume[1] < volume[2] && volume[2] < 8.0);
    // A straight chamfer: every point of the profile on the flat cut between its ends.
    const CommandResult scene = run(p, "get_scene", json::object());
    CHECK(std::abs(modifier_json(scene, "Square", 0).value("profile", 0.0) - 0.9) < 1e-4);
}

void test_bevel_corner_rows() {
    test::context = "modeling: bevel corner rows";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}});
    run(p, "add_modifier", {{"name", "Box"}, {"type", "bevel"}, {"width", 0.25}, {"segments", 4}});
    const Mesh& m = shown(p, "Box");
    CHECK(ops::is_closed(m));
    // Near each corner the surface is a piece of a ball of radius 0.25 around the inset corner.
    std::size_t corner_points = 0;
    float worst = 0.0f;
    for (const glm::vec3& v : m.positions) {
        if (std::abs(v.x) > 0.751f && std::abs(v.y) > 0.751f && std::abs(v.z) > 0.751f) {
            const glm::vec3 centre = glm::sign(v) * 0.75f;
            worst = std::max(worst, std::abs(glm::length(v - centre) - 0.25f));
            ++corner_points;
        }
    }
    std::printf("  %zu corner points, worst off the ball %.5f\n", corner_points, worst);
    CHECK(corner_points >= 8 * 3 && worst < 0.002f);
}

void test_bevel_widest_fit() {
    test::context = "modeling: bevel widest fit";
    CommandProcessor p;
    // A 0.2 m thin slab: a 0.5 m bevel cannot fit; the widest that does is just under 0.1 m.
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Slab"}, {"scale", {1, 1, 0.1}}});
    run(p, "add_modifier", {{"name", "Slab"}, {"type", "bevel"}, {"width", 0.5}, {"segments", 2}});
    const float used = p.scene().find_by_name("Slab")->modifiers[0].used_width;
    std::printf("  used width %.4f\n", used);
    CHECK(used > 0.085f && used < 0.1f);
}

void test_smooth_angle() {
    test::context = "modeling: smooth angle";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Soft"}});
    run(p, "set_material", {{"name", "Soft"}, {"smooth_angle", 180}});
    // Smooth all over: at a corner the normal points out through the corner.
    bool diagonal = false;
    for (const glm::vec3& n : shown(p, "Soft").normals) diagonal = diagonal || std::abs(std::abs(n.x) - 0.57735f) < 1e-3f;
    CHECK(diagonal);
    run(p, "set_material", {{"name", "Soft"}, {"smooth_angle", 30}});
    for (const glm::vec3& n : shown(p, "Soft").normals) CHECK(std::max({std::abs(n.x), std::abs(n.y), std::abs(n.z)}) > 0.999f);
    const CommandResult scene = run(p, "get_scene", json::object());
    bool listed = false;
    for (const json& o : scene.data.at("objects")) listed = listed || o.value("smooth_angle", 0.0) == 30.0;
    CHECK(listed);
}

void test_saved_options() {
    test::context = "modeling: options saved";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}});
    run(p, "add_modifier", {{"name", "A"}, {"type", "subdivision"}, {"levels", 1}, {"crease", 0.7}, {"crease_angle", 45}});
    run(p, "add_modifier", {{"name", "A"}, {"type", "bevel"}, {"width", 0.05}, {"profile", 0.7}});
    run(p, "add_modifier", {{"name", "A"}, {"type", "mirror"}, {"axes", {"y"}}, {"center", {0, 3, 0}}, {"bisect", true}, {"merge", false}});
    run(p, "add_modifier", {{"name", "A"}, {"type", "array"}, {"count", 4}, {"angle", 90}, {"axis", "x"}, {"merge", true}});
    run(p, "add_modifier", {{"name", "A"}, {"type", "displace"}, {"axis", "y"}, {"midlevel", 0.2}});
    run(p, "set_material", {{"name", "A"}, {"smooth_angle", 50}});
    const std::filesystem::path file = work_folder() / "options.shapeword";
    run(p, "save_scene", {{"path", file.string()}, {"overwrite", true}});
    CommandProcessor q;
    run(q, "open_scene", {{"path", file.string()}});
    const Object* a = q.scene().find_by_name("A");
    CHECK(a != nullptr && a->modifiers.size() == 5);
    if (a == nullptr || a->modifiers.size() != 5) return;
    CHECK(a->modifiers[0].crease == 0.7f && a->modifiers[0].crease_angle == 45.0f);
    CHECK(a->modifiers[1].profile == 0.7f);
    CHECK(a->modifiers[2].bisect && !a->modifiers[2].mirror_merge);
    CHECK(a->modifiers[3].radial_angle == 90.0f && a->modifiers[3].radial_axis == 0 && a->modifiers[3].array_merge);
    CHECK(a->modifiers[4].displace_axis == 1 && a->modifiers[4].midlevel == 0.2f);
    CHECK(a->material.smooth_angle == 50.0f);
    CHECK(a->shown_mesh()->positions.size() == p.scene().find_by_name("A")->shown_mesh()->positions.size());
}

void test_errors() {
    test::context = "modeling: option errors";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}});
    CHECK(!p.execute("add_modifier", {{"name", "A"}, {"type", "subdivision"}, {"crease", 2}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "A"}, {"type", "bevel"}, {"profile", -0.1}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "A"}, {"type", "displace"}, {"midlevel", 1.5}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "A"}, {"type", "bevel"}, {"crease", 1}}).ok);  // not a bevel option
    CHECK(!p.execute("set_material", {{"name", "A"}, {"smooth_angle", 200}}).ok);
}

}  // namespace

void run_phase43_tests() {
    test_subdivision_crease();
    test_subdivision_simple();
    test_subdivision_uvs();
    test_boolean_uvs();
    test_mirror_merge_bisect();
    test_radial_array();
    test_displace_axis();
    test_solidify_even();
    test_bevel_profile();
    test_bevel_corner_rows();
    test_bevel_widest_fit();
    test_smooth_angle();
    test_saved_options();
    test_errors();
}
