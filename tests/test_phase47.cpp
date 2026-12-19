// Phase 47: rolling resistance, so rolled and spun things come to rest the way they do on a real
// floor, faster skinning and bevels, and booleans that give the same result every time.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    std::fflush(stdout);
    return r;
}

glm::vec3 world_location(const CommandProcessor& p, const char* name) {
    return glm::vec3(p.scene().world_matrix(*p.scene().find_by_name(name))[3]);
}

bool still_moving(const CommandResult& r) {
    for (const json& d : r.data.at("dropped")) {
        if (d.value("still_moving", false)) return true;
    }
    return false;
}

void floor_and_ball(CommandProcessor& p) {
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Floor"}, {"dimensions", {40, 4, 0.2}}, {"location", {0, 0, -0.1}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.1}, {"location", {0, 0, 0.1}}});
}

void test_rolled_ball() {
    test::context = "physics: rolling resistance";
    float distance[2] = {};
    bool moving[2] = {};
    const float rolling[2] = {0.005f, 0.05f};
    for (int k = 0; k < 2; ++k) {
        CommandProcessor p;
        floor_and_ball(p);
        const CommandResult r = run(p, "drop_objects", {{"names", {"Ball"}}, {"time", 8}, {"rolling", rolling[k]},
                                                        {"each", {{"Ball", {{"velocity", {2, 0, 0}}, {"spin", {0, 1146, 0}}}}}}});
        distance[k] = world_location(p, "Ball").x;
        moving[k] = still_moving(r);
    }
    std::printf("  a ball rolled at 2 m/s: %.2f m on a smooth floor, %.2f m on wood%s\n", distance[0], distance[1],
                moving[1] ? " (still rolling)" : "");
    CHECK(distance[0] > 2.0f * distance[1]);
    CHECK(distance[1] > 0.5f && distance[1] < 8.0f);
    CHECK(!moving[1]);
}

void test_spun_ball() {
    test::context = "physics: spinning stops";
    // A ball spun in place touches the floor at one point, where friction cannot slow the spin:
    // only rolling resistance stops it.
    bool moving[2] = {};
    const float rolling[2] = {0.0f, 0.05f};
    for (int k = 0; k < 2; ++k) {
        CommandProcessor p;
        floor_and_ball(p);
        const CommandResult r = run(p, "drop_objects", {{"names", {"Ball"}}, {"time", 4}, {"rolling", rolling[k]},
                                                        {"each", {{"Ball", {{"spin", {0, 0, 720}}}}}}});
        moving[k] = still_moving(r);
    }
    std::printf("  a spun ball after 4 s: %s without rolling resistance, %s with it\n", moving[0] ? "spinning" : "still",
                moving[1] ? "spinning" : "still");
    CHECK(moving[0]);
    CHECK(!moving[1]);
}

void test_rolling_each() {
    test::context = "physics: rolling per object";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Floor"}, {"dimensions", {40, 4, 0.2}}, {"location", {0, 0, -0.1}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Bowling"}, {"radius", 0.1}, {"location", {0, -1, 0.1}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Carpet"}, {"radius", 0.1}, {"location", {0, 1, 0.1}}});
    const json push = {{"velocity", {2, 0, 0}}, {"spin", {0, 1146, 0}}};
    json each = {{"Bowling", push}, {"Carpet", push}};
    each["Bowling"]["rolling"] = 0.005;
    each["Carpet"]["rolling"] = 0.3;
    run(p, "drop_objects", {{"names", {"Bowling", "Carpet"}}, {"time", 6}, {"each", each}});
    const float far = world_location(p, "Bowling").x, near = world_location(p, "Carpet").x;
    std::printf("  rolled side by side: %.2f m and %.2f m\n", far, near);
    CHECK(far > 2.0f * near);
    CHECK(!p.execute("drop_objects", {{"names", {"Bowling"}}, {"rolling", 2}}).ok);
}

void test_pile_settles() {
    test::context = "physics: a pile settles";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Floor"}, {"dimensions", {10, 10, 0.2}}, {"location", {0, 0, -0.1}}});
    json names = json::array();
    for (int i = 0; i < 40; ++i) {
        const std::string name = "Piece" + std::to_string(i);
        const float x = 0.3f * static_cast<float>(i % 4) - 0.45f, y = 0.3f * static_cast<float>((i / 4) % 4) - 0.45f;
        const float z = 0.5f + 0.35f * static_cast<float>(i / 16);
        const char* shape = i % 3 == 0 ? "uv_sphere" : (i % 3 == 1 ? "cylinder" : "cube");
        run(p, "create_primitive", {{"shape", shape}, {"name", name}, {"scale", {0.12, 0.12, 0.12}}, {"location", {x, y, z}},
                                    {"rotation", {17.0 * i, 29.0 * i, 0}}});
        names.push_back(name);
    }
    const CommandResult r = run(p, "drop_objects", {{"names", names}, {"time", 5}});
    int moving = 0;
    for (const json& d : r.data.at("dropped")) moving += d.value("still_moving", false) ? 1 : 0;
    std::printf("  40 spheres, cylinders and cubes after 5 s: %d still moving, settled in %.2f s\n", moving, r.data.at("seconds").get<double>());
    CHECK(moving <= 2);
}

void test_boolean_repeats() {
    test::context = "boolean: the same every time";
    // A ball drilled by 24 cylinders, three times over: the same triangles each time (the counter
    // Manifold numbers meshes by keeps growing between them, which used to change the result).
    std::vector<Mesh> drills;
    for (int i = 0; i < 24; ++i) {
        const float z = 1.0f - (2.0f * static_cast<float>(i) + 1.0f) / 24.0f, r = std::sqrt(1.0f - z * z);
        const float a = 2.39996323f * static_cast<float>(i);
        const glm::vec3 d(r * std::cos(a), r * std::sin(a), z);
        Mesh drill = ops::make_cylinder(0.08f, 1.0f, 32);
        // Turn the cylinder's z axis onto d and put its middle on the surface.
        const glm::vec3 axis = glm::cross(glm::vec3(0, 0, 1), d);
        const float s = glm::length(axis), c = d.z;
        glm::mat3 turn(1.0f);
        if (s > 1e-6f) {
            const glm::vec3 k = axis / s;
            const glm::mat3 K(0, k.z, -k.y, -k.z, 0, k.x, k.y, -k.x, 0);
            turn = glm::mat3(1.0f) + s * K + (1.0f - c) * K * K;
        }
        for (glm::vec3& p : drill.positions) p = turn * p + d;
        for (glm::vec3& n : drill.normals) n = turn * n;
        drills.push_back(std::move(drill));
    }
    const Mesh ball = ops::make_uv_sphere(1.0f, 64, 32);
    const Mesh first = ops::boolean(ball, drills, ops::BooleanOp::Difference);
    bool same = true;
    for (int k = 0; k < 2; ++k) {
        const Mesh again = ops::boolean(ball, drills, ops::BooleanOp::Difference);
        same = same && again.indices == first.indices && again.positions.size() == first.positions.size() &&
               std::memcmp(again.positions.data(), first.positions.data(), first.positions.size() * sizeof(glm::vec3)) == 0;
    }
    std::printf("  24 holes, three times: %zu triangles, %s\n", first.triangle_count(), same ? "the same each time" : "DIFFERENT");
    CHECK(same);
}

}  // namespace

void run_phase47_tests() {
    test_boolean_repeats();
    test_rolled_ball();
    test_spun_ball();
    test_rolling_each();
    test_pile_settles();
}
