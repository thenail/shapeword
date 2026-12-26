// Phase 48: grass, fur and hair grown out of a surface (grow_hair).

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/hair.hpp"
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

// A flat square, 2 m across, facing up at z = 0.
Mesh square() {
    Mesh m;
    m.positions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    m.normals.assign(4, glm::vec3(0, 0, 1));
    m.indices = {0, 1, 2, 0, 2, 3};
    return m;
}

float lowest_z(const Mesh& m) {
    float z = 1e9f;
    for (const glm::vec3& p : m.positions) z = std::min(z, p.z);
    return z;
}

float highest_z(const Mesh& m) {
    float z = -1e9f;
    for (const glm::vec3& p : m.positions) z = std::max(z, p.z);
    return z;
}

void test_counts_and_shape() {
    std::printf("  strands by area, blades stand up from the surface\n");
    ops::HairOptions o;
    o.density = 500.0f;  // 4 square meters: 2000 blades
    const ops::HairResult r = ops::grow_hair(square(), o);
    CHECK(r.strands == 2000);
    CHECK(r.wanted == 2000);
    const std::size_t per = static_cast<std::size_t>(o.segments) * 3 + 1;
    CHECK(r.mesh.positions.size() == 2000 * per);
    CHECK(r.mesh.normals.size() == r.mesh.positions.size());
    CHECK(r.mesh.uvs.size() == r.mesh.positions.size());
    CHECK(r.mesh.indices.size() % 3 == 0);
    for (const std::uint32_t i : r.mesh.indices) CHECK(i < r.mesh.positions.size());
    CHECK(lowest_z(r.mesh) > -0.01f);
    CHECK(highest_z(r.mesh) > 0.1f && highest_z(r.mesh) <= o.length + 1e-4f);
    for (const glm::vec2& uv : r.mesh.uvs) CHECK(uv.x >= 0.0f && uv.x <= 1.0f && uv.y >= 0.0f && uv.y <= 1.0f);

    o.max_strands = 300;
    const ops::HairResult capped = ops::grow_hair(square(), o);
    CHECK(capped.strands == 300 && capped.wanted == 2000);
}

void test_same_seed_same_strands() {
    std::printf("  the same seed gives the same strands, another seed others\n");
    ops::HairOptions o;
    o.style = ops::HairStyle::Hair;
    o.density = 200.0f;
    o.curl = 0.5f;
    o.clump = 0.5f;
    o.segments = 8;
    const ops::HairResult a = ops::grow_hair(square(), o);
    const ops::HairResult b = ops::grow_hair(square(), o);
    CHECK(a.mesh.positions.size() == b.mesh.positions.size());
    CHECK(std::memcmp(a.mesh.positions.data(), b.mesh.positions.data(), a.mesh.positions.size() * sizeof(glm::vec3)) == 0);
    o.seed = 2;
    const ops::HairResult c = ops::grow_hair(square(), o);
    CHECK(c.mesh.positions.size() == a.mesh.positions.size());
    CHECK(std::memcmp(a.mesh.positions.data(), c.mesh.positions.data(), a.mesh.positions.size() * sizeof(glm::vec3)) != 0);
}

void test_droop_lowers_tips() {
    std::printf("  droop bends strands down, out of a wall\n");
    // A wall facing +X: strands start sideways and droop pulls the tips down.
    Mesh wall;
    wall.positions = {{0, -1, 0}, {0, 1, 0}, {0, 1, 2}, {0, -1, 2}};
    wall.normals.assign(4, glm::vec3(1, 0, 0));
    wall.indices = {0, 1, 2, 0, 2, 3};
    ops::HairOptions o;
    o.style = ops::HairStyle::Hair;
    o.length = 0.3f;
    o.density = 100.0f;
    o.randomness = 0.0f;
    o.segments = 8;
    o.droop = 0.0f;
    const ops::HairResult straight = ops::grow_hair(wall, o);
    o.droop = 1.0f;
    const ops::HairResult hanging = ops::grow_hair(wall, o);
    // Tips are the last vertex of each strand.
    const std::size_t per = 8 * 3 + 1;
    double out_straight = 0.0, out_hanging = 0.0, drop = 0.0;
    for (std::size_t s = 0; s < straight.strands; ++s) {
        const std::size_t tip = s * per + per - 1;
        out_straight += straight.mesh.positions[tip].x;
        out_hanging += hanging.mesh.positions[tip].x;
        drop += straight.mesh.positions[tip].z - hanging.mesh.positions[tip].z;
    }
    CHECK(out_straight / straight.strands > 0.25);
    CHECK(out_hanging / straight.strands < 0.2);
    CHECK(drop / straight.strands > 0.1);
}

void test_slope_filter() {
    std::printf("  grass grows only where the surface faces up\n");
    const Mesh ball = ops::make_uv_sphere(1.0f, 32, 16);
    ops::HairOptions o;
    o.density = 300.0f;
    o.max_slope = 30.0f;
    const ops::HairResult r = ops::grow_hair(ball, o);
    CHECK(r.strands > 50);
    // Every root (the middle of a blade's first ring) is near the top of the ball.
    const std::size_t per = static_cast<std::size_t>(o.segments) * 3 + 1;
    for (std::size_t s = 0; s < r.strands; ++s) CHECK(r.mesh.positions[s * per + 1].z > 0.8f);

    bool threw = false;
    Mesh under = square();
    for (glm::vec3& n : under.normals) n = -n;
    under.indices = {0, 2, 1, 0, 3, 2};
    try {
        ops::grow_hair(under, o);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_grow_hair_tool() {
    std::printf("  grow_hair: a lawn that moves with its ground, regrown in place\n");
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"size", 2.0}, {"location", {3, 0, 0.5}}});
    const CommandResult r = run(p, "grow_hair", {{"target", "Lawn"}, {"density", 500}});
    const Object* grass = p.scene().find_by_name("Lawn grass");
    CHECK(grass != nullptr);
    if (!grass) return;
    CHECK(grass->kind == "hair");
    CHECK(grass->parent == p.scene().find_by_name("Lawn")->id);
    CHECK(r.data.at("strands").get<int>() > 1000);
    CHECK(grass->material.image != nullptr);  // root-to-tip colors
    // The blades stand on the lawn where it is.
    const glm::mat4 world = p.scene().world_matrix(*grass);
    float low = 1e9f;
    for (const glm::vec3& v : grass->mesh->positions) low = std::min(low, glm::vec3(world * glm::vec4(v, 1.0f)).z);
    CHECK(std::abs(low - 0.5f) < 0.01f);

    // Moving the lawn moves the grass.
    run(p, "set_transform", {{"name", "Lawn"}, {"location", {3, 0, 1.5}}});
    const glm::mat4 moved = p.scene().world_matrix(*p.scene().find_by_name("Lawn grass"));
    CHECK(std::abs(moved[3].z - world[3].z - 1.0f) < 1e-4f);

    // Growing again with the same name replaces it.
    const CommandResult again = run(p, "grow_hair", {{"target", "Lawn"}, {"density", 100}, {"color", "#406020"}});
    CHECK(again.data.value("replaced", false));
    CHECK(p.scene().find_by_name("Lawn grass 2") == nullptr);
    CHECK(again.data.at("strands").get<int>() < r.data.at("strands").get<int>());
    CHECK(p.scene().find_by_name("Lawn grass")->material.image == nullptr);  // one color

    // Fur on a ball grows all over it, and asks nothing of the slope.
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.2}, {"location", {0, 0, 1}}});
    const CommandResult fur = run(p, "grow_hair", {{"target", "Ball"}, {"style", "fur"}, {"max_strands", 2000}});
    CHECK(fur.data.at("strands").get<int>() == 2000);
    CHECK(fur.data.contains("warnings"));
    const Object* coat = p.scene().find_by_name("Ball fur");
    CHECK(coat && lowest_z(*coat->mesh) < -0.19f);

    // Errors.
    CHECK(!p.execute("grow_hair", {{"target", "Nothing"}}).ok);
    CHECK(!p.execute("grow_hair", {{"target", "Lawn"}, {"style", "feathers"}}).ok);
    CHECK(!p.execute("grow_hair", {{"target", "Lawn"}, {"droop", 2}}).ok);
    CHECK(!p.execute("grow_hair", {{"target", "Lawn"}, {"length", -1}}).ok);
    run(p, "create_light", {{"type", "point"}, {"name", "Lamp"}});
    CHECK(!p.execute("grow_hair", {{"target", "Lamp"}}).ok);
}

// More ground than strands: they go where the camera looks, dense near it, and what is out of the picture stays bare.
void test_meadow() {
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Meadow"}, {"size", 80.0}});
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -30, 1.6}}, {"look_at", {0, 0, 1.0}}, {"lens", 35}});
    const CommandResult r = run(p, "grow_hair", {{"target", "Meadow"}, {"max_strands", 60000}});
    CHECK(r.data.contains("spread") && !r.data.contains("warnings"));
    const Object* grass = p.scene().find_by_name("Meadow grass");
    if (!grass) return;
    const std::size_t each = 13;  // corners of a blade
    CHECK(grass->mesh->positions.size() > 50000 * each && grass->mesh->positions.size() <= 60000 * each);
    // Per square meter of ground, straight ahead of the camera.
    const auto density = [&](float x0, float y0, float x1, float y1) {
        int n = 0;
        for (std::size_t v = 0; v < grass->mesh->positions.size(); v += each) {
            const glm::vec3& root = grass->mesh->positions[v];
            if (root.x > x0 && root.x < x1 && root.y > y0 && root.y < y1) ++n;
        }
        return static_cast<float>(n) / ((x1 - x0) * (y1 - y0));
    };
    const float near = density(-0.5f, -27.5f, 0.5f, -26.5f), middle = density(-3, -15, 3, -9), far = density(-5, 20, 5, 30);
    std::printf("  meadow: %.0f blades per square meter near, %.0f and %.1f further away\n", near, middle, far);
    CHECK(near > 1100 && middle < 0.6f * near && far < 0.5f * middle && far > 1.0f);
    CHECK(density(-39, -39, 39, -31) == 0.0f && density(30, -28, 39, -20) == 0.0f);
    // The same call gives the same grass.
    const std::shared_ptr<const Mesh> first = grass->mesh;
    run(p, "grow_hair", {{"target", "Meadow"}, {"max_strands", 60000}});
    CHECK(p.scene().find_by_name("Meadow grass")->mesh->positions == first->positions);
}

}  // namespace

void run_phase48_tests() {
    test_meadow();
    test_counts_and_shape();
    test_same_seed_same_strands();
    test_droop_lowers_tips();
    test_slope_filter();
    test_grow_hair_tool();
}
