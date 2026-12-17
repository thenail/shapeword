// Phase 29: things that fall and settle on each other.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/physics.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

glm::vec3 world_location(const Scene& scene, const std::string& name) {
    return glm::vec3(scene.world_matrix(*scene.find_by_name(name))[3]);
}

glm::vec3 world_axis(const Scene& scene, const std::string& name, const glm::vec3& axis) {
    return glm::normalize(glm::mat3(scene.world_matrix(*scene.find_by_name(name))) * axis);
}

Bounds bounds_of(const Scene& scene, const std::string& name) {
    return scene.world_bounds(*scene.find_by_name(name));
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void test_hull() {
    test::context = "convex hull";
    std::vector<glm::vec3> cube;
    for (int i = 0; i < 8; ++i) cube.emplace_back(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
    cube.emplace_back(0, 0, 0);  // inside: not a corner
    cube.emplace_back(0.5f, 0.2f, 1.0f);  // on a face
    const ops::ConvexHull hull = ops::convex_hull(cube);
    CHECK(hull.points.size() == 8 && hull.triangles.size() == 12);
    // Outward winding: every corner is behind every face.
    for (const auto& t : hull.triangles) {
        const glm::vec3 n = glm::cross(hull.points[t[1]] - hull.points[t[0]], hull.points[t[2]] - hull.points[t[0]]);
        CHECK(glm::dot(n, hull.points[t[0]]) > 0.0f);
    }
    // Many points on a sphere: sampled down to a few dozen corners.
    std::vector<glm::vec3> ball;
    for (int i = 0; i < 2000; ++i) {
        const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / 2000.0f;
        const float r = std::sqrt(1.0f - z * z);
        ball.emplace_back(r * std::cos(2.39996f * static_cast<float>(i)), r * std::sin(2.39996f * static_cast<float>(i)), z);
    }
    const ops::ConvexHull round = ops::convex_hull(ball);
    CHECK(round.points.size() >= 40 && round.points.size() <= 72);
    CHECK(ops::convex_hull({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}).triangles.empty());  // flat
}

void test_drop_on_ground() {
    test::context = "drop onto the ground";
    CommandProcessor p;
    // A cube dropped from 3 m lands flat; one dropped on its corner tips over onto a face.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Flat"}, {"location", {0, 0, 3}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Tipped"}, {"location", {5, 0, 3}}, {"rotation", {35, 20, 10}}}).ok);
    const auto start = std::chrono::steady_clock::now();
    const CommandResult r = p.execute("drop_objects", {{"names", {"Flat", "Tipped"}}});
    std::printf("  two cubes: %.0f ms, %.2f s simulated\n", seconds_since(start) * 1000.0, r.ok ? r.data["seconds"].get<double>() : 0.0);
    CHECK(r.ok && !r.data.contains("warnings"));
    const Scene& s = p.scene();
    CHECK(test::approx(world_location(s, "Flat"), glm::vec3(0, 0, 1), 0.01f));
    CHECK(world_axis(s, "Flat", {0, 0, 1}).z > 0.999f);
    CHECK(std::abs(bounds_of(s, "Tipped").min.z) < 0.01f);
    CHECK(test::approx(world_location(s, "Tipped").z, 1.0f, 0.01f));  // on a face, not balanced on an edge
    const float up = std::max({std::abs(world_axis(s, "Tipped", {1, 0, 0}).z), std::abs(world_axis(s, "Tipped", {0, 1, 0}).z),
                               std::abs(world_axis(s, "Tipped", {0, 0, 1}).z)});
    CHECK(up > 0.999f);
    CHECK(p.execute("undo").ok && test::approx(world_location(p.scene(), "Flat"), glm::vec3(0, 0, 3)));
}

void test_stack_and_bowl() {
    test::context = "piles and bowls";
    CommandProcessor p;
    // Three boxes dropped one above the other stack up.
    for (int i = 0; i < 3; ++i) {
        CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Box" + std::to_string(i)}, {"dimensions", {0.6, 0.6, 0.4}},
                                             {"location", {0.02 * i, 0, 0.5 + 0.6 * i}}, {"rotation", {0, 0, 10 * i}}}).ok);
    }
    auto start = std::chrono::steady_clock::now();
    CommandResult r = p.execute("drop_objects", {{"names", {"Box0", "Box1", "Box2"}}});
    std::printf("  stack of three: %.0f ms, %.2f s simulated\n", seconds_since(start) * 1000.0, r.ok ? r.data["seconds"].get<double>() : 0.0);
    CHECK(r.ok && !r.data.contains("warnings"));
    for (int i = 0; i < 3; ++i) {
        const std::string name = "Box" + std::to_string(i);
        CHECK(test::approx(world_location(p.scene(), name).z, 0.2f + 0.4f * static_cast<float>(i), 0.01f));
        CHECK(world_axis(p.scene(), name, {0, 0, 1}).z > 0.999f);
    }

    // A ball dropped off-center into a bowl rolls to the bottom inside it.
    CHECK(p.execute("create_lathe", {{"name", "Bowl"}, {"profile", {{0, 0}, {0.5, 0.02}, {0.8, 0.2}, {1.0, 0.5}}}, {"location", {4, 0, 0}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Bowl"}, {"type", "solidify"}, {"thickness", 0.03}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.15}, {"location", {4.5, 0.2, 1.2}}}).ok);
    start = std::chrono::steady_clock::now();
    r = p.execute("drop_objects", {{"names", {"Ball"}}, {"time", 20}});
    std::printf("  ball in a bowl: %.0f ms, %.2f s simulated\n", seconds_since(start) * 1000.0, r.ok ? r.data["seconds"].get<double>() : 0.0);
    CHECK(r.ok);
    const glm::vec3 ball = world_location(p.scene(), "Ball");
    CHECK(glm::length(glm::vec2(ball) - glm::vec2(4, 0)) < 0.6f);  // on the flat floor, inside the rim
    CHECK(ball.z > 0.1f && ball.z < 0.3f);  // on the bowl's floor, not through it

    // Things dropped above a table land on its top; one beside it lands on the ground under it.
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}, {"location", {-4, 0, 0}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Book"}, {"dimensions", {0.3, 0.2, 0.05}}, {"location", {-4, 0, 1.5}}, {"rotation", {20, 10, 30}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {-4, 0.7, 1.5}}}).ok);
    r = p.execute("drop_objects", {{"names", {"Book", "Crate"}}});
    CHECK(r.ok);
    const float top = bounds_of(p.scene(), "Table").max.z;
    CHECK(std::abs(bounds_of(p.scene(), "Book").min.z - top) < 0.01f);
    CHECK(std::abs(bounds_of(p.scene(), "Crate").min.z) < 0.01f);
}

void test_drop_options() {
    test::context = "drop_objects options";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Die"}, {"size", 0.2}, {"location", {0, 0, 2}}, {"rotation", {30, 40, 0}}}).ok);
    CommandResult r = p.execute("drop_objects", {{"names", {"Die"}}, {"animate", true}, {"start", 1}, {"fps", 24}});
    CHECK(r.ok && r.data["keys"].get<int>() > 10);
    const Object& die = *p.scene().find_by_name("Die");
    CHECK(die.animation.location.size() == die.animation.rotation.size());
    CHECK(test::approx(die.animation.location.front().time, 1.0f) && test::approx(die.animation.location.front().value, glm::vec3(0, 0, 2)));
    CHECK(test::approx(die.animation.location.back().value, die.transform.translation, 1e-4f));
    // Half way down after about 0.45 s of falling (2 m less the half size, under gravity).
    const Scene mid = posed(p.scene(), 1.45f);
    CHECK(std::abs(glm::vec3(mid.world_matrix(*mid.find_by_name("Die"))[3]).z - (2.0f - 0.5f * 9.81f * 0.45f * 0.45f)) < 0.05f);
    // Keys turn smoothly: no step between keys swings more than a few tens of degrees.
    float worst = 0.0f;
    for (std::size_t i = 1; i < die.animation.rotation.size(); ++i) {
        const glm::vec3 d = glm::abs(die.animation.rotation[i].value - die.animation.rotation[i - 1].value);
        worst = std::max({worst, d.x, d.y, d.z});
    }
    CHECK(worst < 60.0f);

    // No ground: it falls away.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Lost"}, {"location", {10, 0, 2}}}).ok);
    r = p.execute("drop_objects", {{"names", {"Lost"}}, {"ground", false}, {"time", 5}});
    CHECK(r.ok && r.data.contains("warnings") && r.data["dropped"][0].contains("fell_away"));
    // Short time: still moving, and it says so.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "High"}, {"location", {20, 0, 50}}}).ok);
    r = p.execute("drop_objects", {{"names", {"High"}}, {"time", 0.5}});
    CHECK(r.ok && r.data["dropped"][0].contains("still_moving"));

    // A flat sheet falls too; a parent's children fall with it.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}, {"size", 1}, {"location", {-10, 0, 1}}, {"rotation", {20, 0, 0}}}).ok);
    CHECK(p.execute("drop_objects", {{"names", {"Sheet"}}}).ok);
    CHECK(bounds_of(p.scene(), "Sheet").max.z < 0.02f);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Body"}, {"size", 0.5}, {"location", {-20, 0, 2}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Head"}, {"size", 0.3}, {"location", {0, 0, 0.4}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Head"}}, {"parent", "Body"}, {"keep_transform", false}}).ok);
    r = p.execute("drop_objects", {{"names", {"Body", "Head"}}});
    CHECK(r.ok && r.data["dropped"].size() == 1);
    CHECK(std::abs(bounds_of(p.scene(), "Body").min.z) < 0.01f || std::abs(bounds_of(p.scene(), "Head").min.z) < 0.01f);

    // Mistakes.
    CHECK(!p.execute("drop_objects", {{"names", {"Nope"}}}).ok);
    CHECK(!p.execute("drop_objects", {{"names", {"Die"}}, {"friction", 5}}).ok);
    CHECK(!p.execute("drop_objects", {{"names", {"Die"}}, {"fps", 24}}).ok);  // without animate
    CHECK(p.execute("create_camera", {{"name", "Cam"}}).ok);
    CHECK(!p.execute("drop_objects", {{"names", {"Cam"}}}).ok);
}

}  // namespace

void run_phase29_tests() {
    test_hull();
    test_drop_on_ground();
    test_stack_and_bowl();
    test_drop_options();
}
