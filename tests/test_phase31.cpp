// Phase 31: a leaner, faster bevel on curved surfaces.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "check.hpp"
#include "shapeword/ops/bevel.hpp"
#include "shapeword/ops/boolean.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;

namespace {

Mesh drill(float r, float depth, const glm::vec3& direction, const glm::vec3& center) {
    const glm::vec3 d = glm::normalize(direction);
    const float tilt = std::acos(std::clamp(d.z, -1.0f, 1.0f));
    const float turn = std::atan2(d.x, -d.y);
    glm::mat4 m = glm::translate(glm::mat4(1.0f), center);
    m = glm::rotate(m, turn, glm::vec3(0, 0, 1));
    m = glm::rotate(m, tilt, glm::vec3(1, 0, 0));
    return ops::transformed(ops::make_cylinder(r, depth, 32), m);
}

Mesh drilled_ball(int holes) {
    std::vector<Mesh> tools;
    for (int i = 0; i < holes; ++i) {
        const float z = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(holes);
        const float r = std::sqrt(1.0f - z * z), a = 2.39996323f * static_cast<float>(i);
        const glm::vec3 d(r * std::cos(a), r * std::sin(a), z);
        tools.push_back(drill(0.08f, 1.0f, d, d * 0.9f));
    }
    return ops::boolean(ops::make_uv_sphere(1.0f, 64, 32), tools, ops::BooleanOp::Difference);
}

// The share of edges whose two faces meet at more than `degrees`.
double share_sharper(const Mesh& mesh, float degrees) {
    const ops::SharedVertexMesh welded = ops::weld(mesh);
    std::map<std::pair<std::uint32_t, std::uint32_t>, glm::vec3> first;
    std::size_t edges = 0, sharp = 0;
    for (std::size_t t = 0; t * 3 < welded.indices.size(); ++t) {
        const std::uint32_t* c = &welded.indices[t * 3];
        const glm::vec3 n = glm::cross(welded.positions[c[1]] - welded.positions[c[0]], welded.positions[c[2]] - welded.positions[c[0]]);
        if (glm::length(n) < 1e-12f) continue;
        for (int k = 0; k < 3; ++k) {
            const std::pair<std::uint32_t, std::uint32_t> e = std::minmax(c[k], c[(k + 1) % 3]);
            const auto [it, added] = first.emplace(e, glm::normalize(n));
            if (added) continue;
            ++edges;
            if (glm::degrees(std::acos(std::clamp(glm::dot(it->second, glm::normalize(n)), -1.0f, 1.0f))) > degrees) ++sharp;
        }
    }
    return edges ? static_cast<double>(sharp) / static_cast<double>(edges) : 0.0;
}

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

void test_lean_bevel() {
    test::context = "lean bevel on a drilled ball";
    // The benchmark's ball: 40 blind holes, 80 rims, a 1 cm round in 3 steps.
    const Mesh ball = drilled_ball(40);
    const auto start = std::chrono::steady_clock::now();
    const ops::BevelResult round = ops::bevel(ball, 0.01f, 3);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    CHECK(round.used_width == 0.01f);
    CHECK(ops::is_closed(round.mesh));
    // Rounded in 30 degree steps; a few slivers where boolean cuts meet stay sharper (as before).
    CHECK(share_sharper(round.mesh, 45.0f) < 0.001);
    CHECK(std::abs(ops::signed_volume(round.mesh) - ops::signed_volume(ball)) < 1e-3);
    // The strips pair the points on both sides of each rim instead of zigzagging between them, and
    // the surface is cut only where it must be: under five triangles out per triangle in (it was 8.6).
    const double growth = static_cast<double>(round.mesh.triangle_count()) / static_cast<double>(ball.triangle_count());
    CHECK(growth < 5.0);
    std::printf("    40 holes beveled: %zu -> %zu triangles (x%.1f) in %.0f ms\n", ball.triangle_count(), round.mesh.triangle_count(), growth, ms);

    // A single hole, rounded in many steps: the strip still has one row per point around the rim.
    const Mesh one = drilled_ball(1);
    const ops::BevelResult fine = ops::bevel(one, 0.02f, 8);
    CHECK(fine.used_width == 0.02f && ops::is_closed(fine.mesh));
    CHECK(sharpest_edge(fine.mesh) < 20.0f);
}

}  // namespace

void run_phase31_tests() {
    test_lean_bevel();
}
