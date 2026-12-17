// Phase 27: bevel on curved surfaces (holes drilled into a ball, a can with holes in its side), and
// mesh repair.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/bevel.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/remesh.hpp"

using namespace shapeword;

namespace {

// A cylinder of radius r and the given depth, its axis along `direction`, centered at `center`.
Mesh drill(float r, float depth, const glm::vec3& direction, const glm::vec3& center) {
    const glm::vec3 d = glm::normalize(direction);
    const float tilt = std::acos(std::clamp(d.z, -1.0f, 1.0f));
    const float turn = std::atan2(d.x, -d.y);
    glm::mat4 m = glm::translate(glm::mat4(1.0f), center);
    m = glm::rotate(m, turn, glm::vec3(0, 0, 1));
    m = glm::rotate(m, tilt, glm::vec3(1, 0, 0));
    return ops::transformed(ops::make_cylinder(r, depth, 32), m);
}

// Spread over a sphere: the golden-angle spiral.
std::vector<glm::vec3> directions(int count) {
    std::vector<glm::vec3> out;
    for (int i = 0; i < count; ++i) {
        const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(count);
        const float r = std::sqrt(1.0f - z * z), a = 2.39996323f * static_cast<float>(i);
        out.emplace_back(r * std::cos(a), r * std::sin(a), z);
    }
    return out;
}

Mesh drilled_ball(int holes, int segments = 64, int rings = 32) {
    std::vector<Mesh> tools;
    for (const glm::vec3& d : directions(holes)) tools.push_back(drill(0.08f, 1.0f, d, d));
    return ops::boolean(ops::make_uv_sphere(1.0f, segments, rings), tools, ops::BooleanOp::Difference);
}

// The largest angle, in degrees, between the faces on either side of any edge.
float sharpest_edge(const Mesh& mesh) {
    const ops::SharedVertexMesh welded = ops::weld(mesh);
    std::map<std::pair<std::uint32_t, std::uint32_t>, glm::vec3> first;
    float sharpest = 0.0f;
    for (std::size_t t = 0; t * 3 < welded.indices.size(); ++t) {
        const std::uint32_t* c = &welded.indices[t * 3];
        const glm::vec3 n = glm::cross(welded.positions[c[1]] - welded.positions[c[0]], welded.positions[c[2]] - welded.positions[c[0]]);
        if (glm::length(n) < 1e-12f) continue;
        for (int k = 0; k < 3; ++k) {
            const std::pair<std::uint32_t, std::uint32_t> e = std::minmax(c[k], c[(k + 1) % 3]);
            const auto [it, added] = first.emplace(e, glm::normalize(n));
            if (added) continue;
            sharpest = std::max(sharpest, glm::degrees(std::acos(std::clamp(glm::dot(it->second, glm::normalize(n)), -1.0f, 1.0f))));
        }
    }
    return sharpest;
}

bool normals_sound(const Mesh& mesh) {
    if (mesh.normals.size() != mesh.positions.size()) return false;
    return std::all_of(mesh.normals.begin(), mesh.normals.end(), [](const glm::vec3& n) {
        return std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z) && std::abs(glm::length(n) - 1.0f) < 1e-3f;
    });
}

void test_bevel_drilled_ball() {
    test::context = "bevel: a ball with a hole";
    const Mesh ball = drilled_ball(1);
    CHECK(sharpest_edge(ball) > 80.0f);
    const ops::BevelResult round = ops::bevel(ball, 0.01f, 3);
    CHECK(round.used_width == 0.01f);
    CHECK(ops::is_closed(round.mesh));
    CHECK(normals_sound(round.mesh));
    CHECK(round.mesh.triangle_count() > ball.triangle_count());
    CHECK(sharpest_edge(round.mesh) < 45.0f);  // the 90 degree rims are now steps of about 30
    // The rim at the top loses a sliver of material and the one at the bottom of the hole gains about
    // as much: the volume barely changes.
    CHECK(std::abs(ops::signed_volume(round.mesh) - ops::signed_volume(ball)) < 1e-4);
    // Still inside the ball.
    const glm::vec3 size = round.mesh.bounds().size();
    CHECK(size.x <= 2.0001f && size.y <= 2.0001f && size.z <= 2.0001f);

    const ops::BevelResult chamfer = ops::bevel(ball, 0.02f, 1);
    CHECK(chamfer.used_width == 0.02f && ops::is_closed(chamfer.mesh) && normals_sound(chamfer.mesh));
    CHECK(sharpest_edge(chamfer.mesh) < 60.0f);
}

void test_bevel_many_holes() {
    test::context = "bevel: a ball with many holes";
    const Mesh ball = drilled_ball(12, 48, 24);
    const ops::BevelResult round = ops::bevel(ball, 0.01f, 2);
    CHECK(round.used_width == 0.01f);
    CHECK(ops::is_closed(round.mesh));
    CHECK(normals_sound(round.mesh));
    CHECK(sharpest_edge(round.mesh) < 60.0f);
}

void test_bevel_can_with_side_holes() {
    test::context = "bevel: a can with holes through its side";
    // The can's rims and the two holes the cross-drill leaves in its curved side.
    const Mesh can = ops::boolean(ops::make_cylinder(1.0f, 2.0f, 48), drill(0.25f, 3.0f, {1, 0, 0}, {0, 0, 0}), ops::BooleanOp::Difference);
    const ops::BevelResult round = ops::bevel(can, 0.03f, 3);
    CHECK(round.used_width == 0.03f);
    CHECK(ops::is_closed(round.mesh));
    CHECK(normals_sound(round.mesh));
    CHECK(sharpest_edge(round.mesh) < 45.0f);
    CHECK(test::approx(round.mesh.bounds().size().z, 2.0f, 1e-3f));
}

void test_bevel_curved_robustness() {
    test::context = "bevel: curved surfaces, many widths";
    // Whatever the width, a closed result with sound normals, or a clear refusal; never a crash.
    const std::vector<Mesh> shapes = {drilled_ball(3, 32, 16),
                                      ops::boolean(ops::make_uv_sphere(1.0f, 32, 16), ops::make_cube(1.2f), ops::BooleanOp::Difference),
                                      ops::boolean(ops::make_cylinder(1.0f, 1.0f, 24), drill(0.3f, 3.0f, {1, 1, 0}, {0, 0, 0.1f}),
                                                   ops::BooleanOp::Difference)};
    for (const Mesh& shape : shapes) {
        for (const float width : {0.003f, 0.05f, 2.0f}) {
            for (const int segments : {1, 4}) {
                try {
                    const ops::BevelResult r = ops::bevel(shape, width, segments);
                    CHECK(ops::is_closed(r.mesh));
                    CHECK(normals_sound(r.mesh));
                    CHECK(r.used_width > 0.0f && r.used_width <= width);
                } catch (const std::invalid_argument&) {
                    // A refusal is an answer.
                }
            }
        }
    }
}

// Vertices minus edges plus faces of the welded surface: 2 for a closed shell like a ball, 0 for
// a ring, 4 for two separate balls.
long euler_characteristic(const Mesh& mesh) {
    const ops::SharedVertexMesh welded = ops::weld(mesh);
    std::set<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (std::size_t t = 0; t * 3 < welded.indices.size(); ++t) {
        for (int k = 0; k < 3; ++k) edges.insert(std::minmax(welded.indices[t * 3 + k], welded.indices[t * 3 + (k + 1) % 3]));
    }
    return static_cast<long>(welded.positions.size()) - static_cast<long>(edges.size()) + static_cast<long>(welded.indices.size() / 3);
}

void test_weld() {
    test::context = "weld";
    // Loose triangles, as in an STL file, with one corner a little off: not closed until welded.
    Mesh loose = ops::flat_shaded(ops::make_cube(2.0f));
    loose.positions[0] += glm::vec3(4e-5f, 0.0f, 0.0f);
    CHECK(!ops::is_closed(loose));
    const ops::WeldResult welded = ops::merge_by_distance(loose, 1e-4f);
    CHECK(ops::is_closed(welded.mesh));
    CHECK(welded.mesh.triangle_count() == 12);
    CHECK(welded.merged == loose.positions.size() - 8);
    CHECK(test::approx(static_cast<float>(ops::signed_volume(welded.mesh)), 8.0f, 1e-3f));
    // Closer than the distance only: a small cube stays a cube, a large distance collapses it away.
    CHECK(ops::merge_by_distance(ops::make_cube(0.01f), 1e-4f).mesh.triangle_count() == 12);
    CHECK(ops::merge_by_distance(ops::make_cube(0.01f), 0.1f).mesh.triangle_count() == 0);
    // A wall of no thickness inside a shape (two triangles back to back) goes.
    Mesh doubled = ops::make_cube(2.0f);
    const Mesh inner = ops::make_plane(2.0f);
    ops::append(doubled, inner);
    Mesh flipped = inner;
    for (std::size_t t = 0; t < flipped.indices.size(); t += 3) std::swap(flipped.indices[t + 1], flipped.indices[t + 2]);
    ops::append(doubled, flipped);
    CHECK(ops::merge_by_distance(doubled, 1e-4f).mesh.triangle_count() == 12);
    CHECK(test::throws_invalid_argument([] { ops::merge_by_distance(ops::make_cube(), -1.0f); }));
}

void test_decimate() {
    test::context = "decimate";
    const Mesh ball = ops::make_uv_sphere(1.0f, 64, 32);
    const Mesh light = ops::decimate(ball, 0.25f);
    CHECK(light.triangle_count() <= ball.triangle_count() / 4 + 2);
    CHECK(light.triangle_count() > ball.triangle_count() / 5);
    CHECK(ops::is_closed(light));
    CHECK(euler_characteristic(light) == 2);
    CHECK(std::abs(ops::signed_volume(light) - ops::signed_volume(ball)) < 0.02 * ops::signed_volume(ball));
    CHECK(test::approx(light.bounds().size(), ball.bounds().size(), 0.02f));
    // A ring stays a ring.
    const Mesh ring = ops::make_torus(1.0f, 0.25f, 64, 24);
    const Mesh lighter = ops::decimate(ring, 0.1f);
    CHECK(ops::is_closed(lighter) && euler_characteristic(lighter) == 0);
    CHECK(lighter.triangle_count() <= ring.triangle_count() / 10 + 2);
    // A box stays closed.
    const Mesh kept = ops::decimate(ops::merge_by_distance(ops::make_box({2, 1, 0.5f}), 0.0f).mesh, 0.5f);
    CHECK(ops::is_closed(kept));
    CHECK(ops::decimate(ball, 1.0f).triangle_count() == ball.triangle_count());
    CHECK(test::throws_invalid_argument([] { ops::decimate(ops::make_cube(), 0.0f); }));
}

void test_remesh() {
    test::context = "remesh";
    // Two cubes overlapping, not joined: remeshed into one shell without the walls inside.
    Mesh pair = ops::make_cube(2.0f);
    ops::append(pair, ops::transformed(ops::make_cube(2.0f), glm::translate(glm::mat4(1.0f), glm::vec3(1, 0, 0))));
    const Mesh shell = ops::voxel_remesh(pair, 0.05f);
    CHECK(ops::is_closed(shell));
    CHECK(euler_characteristic(shell) == 2);
    CHECK(std::abs(ops::signed_volume(shell) - 12.0) < 0.3);  // 8 + 8 - 4 overlapping
    CHECK(test::approx(shell.bounds().size(), glm::vec3(3, 2, 2), 0.06f));
    // A ring keeps its hole; a ball with holes through it stays one closed piece.
    const Mesh ring = ops::voxel_remesh(ops::make_torus(1.0f, 0.25f), 0.04f);
    CHECK(ops::is_closed(ring) && euler_characteristic(ring) == 0);
    const Mesh holes = ops::voxel_remesh(drilled_ball(6, 32, 16), 0.03f);
    CHECK(ops::is_closed(holes) && euler_characteristic(holes) == 2);
    // Holes in the surface (triangles missing) do not leak: the rebuilt part is closed and as big.
    Mesh holed = ops::make_uv_sphere(1.0f, 32, 16);
    holed.indices.erase(holed.indices.begin() + 300, holed.indices.begin() + 312);
    holed.indices.erase(holed.indices.begin() + 900, holed.indices.begin() + 903);
    CHECK(!ops::is_closed(holed));
    const Mesh mended = ops::voxel_remesh(holed, 0.04f);
    CHECK(ops::is_closed(mended) && euler_characteristic(mended) == 2);
    CHECK(test::approx(mended.bounds().size(), glm::vec3(2.0f), 0.08f));
    CHECK(std::abs(ops::signed_volume(mended) - ops::signed_volume(ops::make_uv_sphere(1.0f, 32, 16))) < 0.1);
    // A crack narrower than a cell closes; a thin sheet with nothing inside leaves nothing.
    Mesh cracked = ops::make_cube(2.0f);
    ops::append(cracked, ops::transformed(ops::make_cube(2.0f), glm::translate(glm::mat4(1.0f), glm::vec3(2.01f, 0, 0))));
    CHECK(euler_characteristic(ops::voxel_remesh(cracked, 0.05f)) == 2);
    CHECK(test::throws_invalid_argument([] { ops::voxel_remesh(ops::make_plane(), 0.05f); }));
    // Too fine for the object: refused, with the size that works.
    CHECK(test::throws_invalid_argument([] { ops::voxel_remesh(ops::make_cube(100.0f), 0.01f); }));
    const float smallest = ops::smallest_voxel_size(ops::make_cube(100.0f));
    CHECK(smallest > 0.3f && smallest < 0.5f);
}

void test_cleanup_modifiers() {
    test::context = "weld, decimate and remesh modifiers";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"segments", 64}, {"rings", 32}}).ok);
    const std::size_t full = p.scene().find_by_name("Ball")->shown_mesh()->triangle_count();
    CHECK(p.execute("add_modifier", {{"name", "Ball"}, {"type", "decimate"}, {"ratio", 0.2}}).ok);
    CHECK(p.scene().find_by_name("Ball")->shown_mesh()->triangle_count() <= full / 5 + 2);
    CHECK(p.execute("set_modifier", {{"name", "Ball"}, {"modifier", "Decimate"}, {"ratio", 0.5}}).ok);
    CHECK(p.scene().find_by_name("Ball")->shown_mesh()->triangle_count() > full / 3);
    CHECK(!p.execute("set_modifier", {{"name", "Ball"}, {"modifier", "Decimate"}, {"ratio", 2}}).ok);
    CHECK(!p.execute("add_modifier", {{"name", "Ball"}, {"type", "decimate"}, {"voxel_size", 0.1}}).ok);

    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "A"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "B"}, {"location", {1, 0, 1}}}).ok);
    CHECK(p.execute("boolean", {{"target", "A"}, {"tools", {"B"}}, {"operation", "union"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "A"}, {"type", "remesh"}}).ok);  // default: 1% of its size
    const Object& a = *p.scene().find_by_name("A");
    CHECK(a.modifiers.back().error.empty() && test::approx(a.modifiers.back().voxel_size, 0.03f, 1e-4f));
    CHECK(ops::is_closed(*a.shown_mesh()));
    CHECK(!p.execute("set_modifier", {{"name", "A"}, {"modifier", "Remesh"}, {"voxel_size", 0.0001}}).ok);  // far too fine
    CHECK(p.execute("add_modifier", {{"name", "A"}, {"type", "weld"}, {"distance", 0.001}}).ok);

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase27";
    std::filesystem::create_directories(dir);
    p.set_export_directory(dir);
    CHECK(p.execute("save_scene", {{"path", "m.shapeword"}, {"overwrite", true}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "m.shapeword"}}).ok);
    const Object* ball = q.scene().find_by_name("Ball");
    const Object* block = q.scene().find_by_name("A");
    CHECK(ball && ball->modifiers.size() == 1 && ball->modifiers[0].type == ModifierType::Decimate && test::approx(ball->modifiers[0].ratio, 0.5f));
    CHECK(block && block->modifiers.size() == 2 && block->modifiers[0].type == ModifierType::Remesh &&
          block->modifiers[1].type == ModifierType::Weld && test::approx(block->modifiers[1].merge_distance, 0.001f));
    std::filesystem::remove_all(dir);
}

void test_export_repair() {
    test::context = "export_mesh repair";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase27_repair";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    // A lathe whose profile stays off the axis is an open tube; a plane is a sheet with no inside.
    CHECK(p.execute("create_lathe", {{"name", "Tube"}, {"profile", {{0.5, 0}, {0.6, 1}}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {3, 0, 0}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}, {"location", {-3, 0, 0}}}).ok);
    CHECK(!ops::is_closed(*p.scene().find_by_name("Tube")->shown_mesh()));
    const CommandResult plain = p.execute("export_mesh", {{"path", "plain.stl"}});
    CHECK(plain.ok && plain.data.contains("warnings") && !plain.data.contains("repaired"));
    const CommandResult mended = p.execute("export_mesh", {{"path", "mended.stl"}, {"repair", true}});
    CHECK(mended.ok && mended.data.contains("repaired") && mended.data["repaired"].size() == 1);
    if (mended.ok && mended.data.contains("repaired")) {
        const std::string how = mended.data["repaired"][0].get<std::string>();
        CHECK(how.find("Tube") != std::string::npos && how.find("closed shell") != std::string::npos);
    }
    // Only the sheet is still open; the scene itself is as it was.
    CHECK(mended.ok && mended.data.contains("warnings") && mended.data["warnings"][0].get<std::string>().find("Sheet") != std::string::npos &&
          mended.data["warnings"][0].get<std::string>().find("Tube") == std::string::npos);
    CHECK(!ops::is_closed(*p.scene().find_by_name("Tube")->shown_mesh()));
    CHECK(!p.execute("export_mesh", {{"path", "x.stl"}, {"repair", "yes"}}).ok);
    // Read back: the tube is one closed solid now.
    CHECK(p.execute("export_mesh", {{"path", "tube.stl"}, {"names", {"Tube"}}, {"repair", true}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    const CommandResult in = q.execute("import_mesh", {{"path", "tube.stl"}});
    CHECK(in.ok);
    if (in.ok) {
        const Object* tube = q.scene().find_by_name(in.data["created"][0].get<std::string>());
        CHECK(tube && ops::is_closed(*tube->shown_mesh()));
    }
    std::filesystem::remove_all(dir);
}

}  // namespace

void run_phase27_tests() {
    test_bevel_drilled_ball();
    test_bevel_many_holes();
    test_bevel_can_with_side_holes();
    test_bevel_curved_robustness();
    test_weld();
    test_decimate();
    test_remesh();
    test_cleanup_modifiers();
    test_export_repair();
}
