// Phase 11: deform modifiers.

#include <cmath>
#include <cstdio>
#include <string>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/subdivide.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// The average of the vertices whose original z was at the top.
glm::vec3 top_center(const Mesh& before, const Mesh& after) {
    const float top = before.bounds().max.z;
    glm::vec3 sum(0.0f);
    int count = 0;
    for (std::size_t i = 0; i < before.positions.size(); ++i) {
        if (std::abs(before.positions[i].z - top) < 1e-5f) {
            sum += after.positions[i];
            ++count;
        }
    }
    return count > 0 ? sum / static_cast<float>(count) : glm::vec3(0.0f);
}

bool unit_normals(const Mesh& mesh) {
    for (const glm::vec3& n : mesh.normals) {
        if (std::abs(glm::length(n) - 1.0f) > 1e-3f) return false;
    }
    return mesh.normals.size() == mesh.positions.size();
}

void test_deform_ops() {
    test::context = "deform operations";
    // A column 2 m tall from z = 0, centered on the z axis.
    const Mesh column = ops::transformed(ops::make_cylinder(0.1f, 2.0f, 16), glm::mat4(1.0f));
    Mesh shifted = column;
    for (glm::vec3& p : shifted.positions) p.z += 1.0f;
    // Bend 90 degrees toward x: the top ends at (R, 0, R) with R = 2 / (pi / 2). (Loose: the
    // cylinder's repeated seam vertex shifts the average a little.)
    const Mesh bent = ops::bend(shifted, 2, 0, 90.0f);
    const float radius = 2.0f / glm::half_pi<float>();
    CHECK(test::approx(top_center(shifted, bent), glm::vec3(radius, 0.0f, radius), 5e-3f));
    CHECK(unit_normals(bent) && bent.positions.size() > shifted.positions.size());  // refined along its length
    // The other way, and no bend at all.
    CHECK(test::approx(top_center(shifted, ops::bend(shifted, 2, 0, -90.0f)), glm::vec3(-radius, 0.0f, radius), 5e-3f));
    // No bend keeps the shape but has the bent one's vertices (so shape keys made from a bend fit).
    const Mesh straight = ops::bend(shifted, 2, 0, 0.0f);
    CHECK(straight.positions.size() == bent.positions.size());
    CHECK(test::approx(straight.bounds().min, shifted.bounds().min, 1e-6f) && test::approx(straight.bounds().max, shifted.bounds().max, 1e-6f));
    CHECK(test::throws_invalid_argument([&] { ops::bend(shifted, 2, 2, 45.0f); }));
    // The base stays put.
    for (std::size_t i = 0; i < shifted.positions.size(); ++i) {
        if (shifted.positions[i].z < 1e-5f) CHECK(test::approx(bent.positions[i], shifted.positions[i], 1e-5f));
    }

    // Refining keeps the shape exactly and opens no cracks; then a plain bar bends smoothly.
    const Mesh bar = ops::make_box(glm::vec3(0.2f, 0.2f, 2.0f));
    const Mesh fine = ops::refine_along(bar, 2, 0.1f);
    bool short_edges = true;
    for (std::size_t t = 0; t + 2 < fine.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const float extent = std::abs(fine.positions[fine.indices[t + k]].z - fine.positions[fine.indices[t + (k + 1) % 3]].z);
            if (extent > 0.1f + 1e-5f) short_edges = false;
        }
    }
    CHECK(short_edges && fine.positions.size() > bar.positions.size());
    CHECK(std::abs(ops::signed_volume(fine) - ops::signed_volume(bar)) < 1e-5);
    CHECK(ops::is_closed(ops::with_auto_smooth_normals(ops::weld(fine))));
    const Mesh arch = ops::bend(bar, 2, 0, 180.0f);
    CHECK(ops::is_closed(ops::with_auto_smooth_normals(ops::weld(arch))));
    CHECK(std::abs(ops::signed_volume(arch) - 0.08) < 0.004);  // bending keeps the volume, nearly
    CHECK(arch.bounds().max.z < 1.4f && arch.bounds().max.x > 1.2f);  // a U: up and back down

    // Twist a box 90 degrees: the top's corner (1, 1) turns to (-1, 1); the bottom stays.
    const Mesh box = ops::make_cube(2.0f);
    const Mesh twisted = ops::twist(box, 2, 90.0f);
    for (std::size_t i = 0; i < box.positions.size(); ++i) {
        const glm::vec3 p = box.positions[i];
        if (p.z > 0.0f && p.x > 0.0f && p.y > 0.0f) CHECK(test::approx(twisted.positions[i], glm::vec3(-1, 1, 1), 1e-4f));
        if (p.z < 0.0f) CHECK(test::approx(twisted.positions[i], p, 1e-6f));
    }
    // Taper to a point: the top collapses onto the center line.
    const Mesh spire = ops::taper(box, 2, 0.0f);
    for (std::size_t i = 0; i < box.positions.size(); ++i) {
        if (box.positions[i].z > 0.0f) CHECK(test::approx(spire.positions[i], glm::vec3(0, 0, 1), 1e-5f));
    }
    CHECK(unit_normals(spire));
    CHECK(test::approx(ops::taper(box, 0, 2.0f).bounds().max.y, 2.0f, 1e-5f));  // flares to twice the width at +x

    // Displace: bounded, repeatable, and split corners move together (the cube stays closed).
    const Mesh moved = ops::displace(box, 0.2f, 0.7f, 5);
    float most = 0.0f;
    bool together = true;
    for (std::size_t i = 0; i < box.positions.size(); ++i) {
        most = std::max(most, glm::distance(moved.positions[i], box.positions[i]));
        for (std::size_t j = i + 1; j < box.positions.size(); ++j) {
            if (box.positions[i] == box.positions[j] && !test::approx(moved.positions[i], moved.positions[j], 1e-5f)) together = false;
        }
    }
    CHECK(most > 0.01f && most <= 0.2f + 1e-5f && together);
    CHECK(ops::displace(box, 0.2f, 0.7f, 5).positions == moved.positions);
    CHECK(ops::displace(box, 0.2f, 0.7f, 6).positions != moved.positions);
    const Mesh rock = ops::displace(ops::subdivide(box, 3), 0.15f, 0.8f, 1);
    CHECK(ops::is_closed(rock) && unit_normals(rock));

    // Solidify: a 2 x 2 plane becomes a closed slab of 4 * thickness, below the plane.
    const Mesh slab = ops::solidify(ops::make_plane(2.0f), 0.1f);
    CHECK(ops::is_closed(slab));
    CHECK(std::abs(ops::signed_volume(slab) - 0.4) < 1e-3);
    CHECK(test::approx(slab.bounds().min.z, -0.1f, 1e-5f) && test::approx(slab.bounds().max.z, 0.0f, 1e-5f));
    // A closed shape becomes a hollow shell: its volume is the walls only.
    const Mesh shell = ops::solidify(ops::make_cube(2.0f), 0.1f);
    CHECK(ops::signed_volume(shell) > 0.0 && ops::signed_volume(shell) < 8.0 - 1.6 * 1.6 * 1.6 + 0.5);
}

void test_deform_modifiers() {
    test::context = "deform modifiers";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Post"}, {"dimensions", {0.2, 0.2, 2}}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Post"}, {"type", "array"}, {"count", 1 + 1}, {"offset", {0, 0, 0}}}).ok);
    CHECK(p.execute("remove_modifier", {{"name", "Post"}, {"modifier", "Array"}}).ok);
    // Enough slices to bend smoothly.
    CHECK(p.execute("add_modifier", {{"name", "Post"}, {"type", "subdivision"}, {"levels", 3}}).ok);
    CommandResult r = p.execute("add_modifier", {{"name", "Post"}, {"type", "bend"}, {"angle", 90}});
    CHECK(r.ok);
    const json bend = r.data["updated"]["modifiers"][1];
    CHECK(bend["type"] == "bend" && bend["axis"] == "z" && bend["toward"] == "x" && bend["angle"] == 90);
    // Bent over: it is now wider than tall.
    const glm::vec3 size = p.scene().world_bounds(*p.scene().find_by_name("Post")).size();
    CHECK(size.x > 0.8f && size.z < 1.6f);
    CHECK(contains(error_of(p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Bend"}, {"toward", "z"}})), "different axis"));
    CHECK(contains(error_of(p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Bend"}, {"thickness", 1}})), "does not apply"));
    CHECK(p.execute("set_modifier", {{"name", "Post"}, {"modifier", "Bend"}, {"axis", "x"}}).ok);  // toward moves off x by itself
    CHECK(p.execute("get_scene").data["objects"][0]["modifiers"][1]["toward"] == "z");

    // Displace and solidify get defaults from the object's size.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}, {"size", 4}}).ok);
    r = p.execute("add_modifier", {{"name", "Sheet"}, {"type", "solidify"}});
    CHECK(r.ok && std::abs(r.data["updated"]["modifiers"][0]["thickness"].get<float>() - 0.08f) < 1e-4f);
    r = p.execute("add_modifier", {{"name", "Sheet"}, {"type", "displace"}, {"seed", 3}});
    CHECK(r.ok && std::abs(r.data["updated"]["modifiers"][1]["strength"].get<float>() - 0.2f) < 1e-4f);
    CHECK(!p.execute("add_modifier", {{"name", "Sheet"}, {"type", "solidify"}, {"thickness", 0}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "Sheet"}, {"type", "taper"}, {"factor", -1}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Sheet"}, {"type", "twist"}, {"axis", "y"}, {"angle", 30}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Sheet"}, {"type", "taper"}, {"factor", 0.3}}).ok);

    // Scene files keep them.
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    const Object& sheet = *loaded.scene.find_by_name("Sheet");
    CHECK(sheet.modifiers.size() == 4 && sheet.modifiers[1].type == ModifierType::Displace && sheet.modifiers[1].seed == 3);
    CHECK(sheet.modifiers[2].type == ModifierType::Twist && sheet.modifiers[2].deform_axis == 1 && test::approx(sheet.modifiers[2].deform_angle, 30.0f));
    CHECK(sheet.modifiers[3].type == ModifierType::Taper && test::approx(sheet.modifiers[3].taper, 0.3f));
    const Object& post = *loaded.scene.find_by_name("Post");
    CHECK(post.modifiers[1].type == ModifierType::Bend && post.modifiers[1].deform_axis == 0 && post.modifiers[1].bend_toward == 2);
}

}  // namespace

void run_phase11_tests() {
    test_deform_ops();
    test_deform_modifiers();
}
