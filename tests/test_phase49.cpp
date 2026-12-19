// Phase 49: UV unwrapping: seams, patches flattened as least squares conformal maps, and packing.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/subdivide.hpp"
#include "shapeword/ops/uv_project.hpp"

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

struct Quality {
    std::size_t islands = 0;
    std::size_t flipped = 0;   // triangles facing the other way from the rest
    double stretch = 0.0;      // 95th over 5th percentile of UV area per surface area
    double overlap = 0.0;      // share of covered texels covered more than once
    double used = 0.0;         // share of the square covered
    bool inside = true;        // every coordinate in 0..1
};

Quality measure(const Mesh& m) {
    Quality q;
    const std::size_t triangles = m.indices.size() / 3;
    // Islands: triangles joined through shared vertices (vertices are split at seams).
    std::vector<std::uint32_t> parent(m.positions.size());
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<std::uint32_t>(i);
    const auto root = [&](std::uint32_t c) {
        while (parent[c] != c) c = parent[c] = parent[parent[c]];
        return c;
    };
    for (std::size_t t = 0; t < triangles; ++t) {
        for (int k = 1; k < 3; ++k) parent[root(m.indices[3 * t + static_cast<std::size_t>(k)])] = root(m.indices[3 * t]);
    }
    // Vertices at the same place with the same coordinates are one (meshes split them for normals).
    std::map<std::array<long long, 5>, std::uint32_t> same;
    for (std::size_t v = 0; v < m.positions.size(); ++v) {
        const std::array<long long, 5> key{std::llround(m.positions[v].x * 1e5), std::llround(m.positions[v].y * 1e5), std::llround(m.positions[v].z * 1e5),
                                           std::llround(m.uvs[v].x * 1e5), std::llround(m.uvs[v].y * 1e5)};
        const auto [it, inserted] = same.emplace(key, static_cast<std::uint32_t>(v));
        if (!inserted) parent[root(static_cast<std::uint32_t>(v))] = root(it->second);
    }
    std::set<std::uint32_t> roots;
    for (std::size_t t = 0; t < triangles; ++t) roots.insert(root(m.indices[3 * t]));
    q.islands = roots.size();

    std::vector<double> ratio;
    std::size_t positive = 0, negative = 0;
    constexpr int kGrid = 512;
    std::vector<std::uint8_t> cover(kGrid * kGrid, 0);
    for (std::size_t t = 0; t < triangles; ++t) {
        const glm::vec3 a = m.positions[m.indices[3 * t]], b = m.positions[m.indices[3 * t + 1]], c = m.positions[m.indices[3 * t + 2]];
        const glm::vec2 ua = m.uvs[m.indices[3 * t]], ub = m.uvs[m.indices[3 * t + 1]], uc = m.uvs[m.indices[3 * t + 2]];
        for (const glm::vec2& u : {ua, ub, uc}) {
            if (!(u.x >= -1e-5f && u.x <= 1.0f + 1e-5f && u.y >= -1e-5f && u.y <= 1.0f + 1e-5f)) q.inside = false;
        }
        const double area3 = 0.5 * glm::length(glm::cross(b - a, c - a));
        const double area2 = 0.5 * (static_cast<double>(ub.x - ua.x) * (uc.y - ua.y) - static_cast<double>(uc.x - ua.x) * (ub.y - ua.y));
        if (area2 > 0.0) ++positive;
        if (area2 < 0.0) ++negative;
        if (area3 > 1e-12) ratio.push_back(std::abs(area2) / area3);
        // Texels whose centers fall inside.
        const glm::vec2 lo = glm::min(ua, glm::min(ub, uc)) * static_cast<float>(kGrid), hi = glm::max(ua, glm::max(ub, uc)) * static_cast<float>(kGrid);
        for (int y = std::max(0, static_cast<int>(lo.y)); y <= std::min(kGrid - 1, static_cast<int>(hi.y)); ++y) {
            for (int x = std::max(0, static_cast<int>(lo.x)); x <= std::min(kGrid - 1, static_cast<int>(hi.x)); ++x) {
                const glm::vec2 p((static_cast<float>(x) + 0.5f) / kGrid, (static_cast<float>(y) + 0.5f) / kGrid);
                const auto side = [](glm::vec2 p0, glm::vec2 p1, glm::vec2 p2) { return (p1.x - p0.x) * (p2.y - p0.y) - (p2.x - p0.x) * (p1.y - p0.y); };
                const float d1 = side(ua, ub, p), d2 = side(ub, uc, p), d3 = side(uc, ua, p);
                const bool in = (d1 >= 0 && d2 >= 0 && d3 >= 0) || (d1 <= 0 && d2 <= 0 && d3 <= 0);
                if (in && cover[static_cast<std::size_t>(y * kGrid + x)] < 255) ++cover[static_cast<std::size_t>(y * kGrid + x)];
            }
        }
    }
    q.flipped = std::min(positive, negative);
    std::sort(ratio.begin(), ratio.end());
    if (!ratio.empty()) {
        const double low = ratio[ratio.size() / 20], high = ratio[ratio.size() - 1 - ratio.size() / 20];
        q.stretch = low > 0.0 ? high / low : 1e9;
    }
    std::size_t covered = 0, twice = 0;
    for (const std::uint8_t c : cover) {
        covered += c > 0;
        twice += c > 1;
    }
    q.overlap = covered ? static_cast<double>(twice) / static_cast<double>(covered) : 0.0;
    q.used = static_cast<double>(covered) / (kGrid * kGrid);
    return q;
}

Quality unwrap_and_measure(const char* what, const Mesh& mesh, const ops::UnwrapOptions& options = {}) {
    const auto start = std::chrono::steady_clock::now();
    const Mesh out = ops::project_uvs(mesh, ops::UvProjection::Unwrap, 2, 0.0f, options);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const Quality q = measure(out);
    std::printf("    %-28s %6zu tris  %4zu islands  stretch %5.2f  overlap %.4f  used %.2f  flipped %zu  %.1f ms\n", what,
                mesh.indices.size() / 3, q.islands, q.stretch, q.overlap, q.used, q.flipped, ms);
    CHECK(out.indices.size() == mesh.indices.size());
    CHECK(q.inside);
    CHECK(q.flipped == 0);
    return q;
}

void test_shapes() {
    std::printf("  unwrapping shapes: few islands, little stretch, no overlap\n");
    {
        const Quality q = unwrap_and_measure("cube", ops::make_cube());
        CHECK(q.islands == 6);
        CHECK(q.stretch < 1.01);
        CHECK(q.overlap < 0.005);
    }
    {
        const Quality q = unwrap_and_measure("uv sphere 64x32", ops::make_uv_sphere(1.0f, 64, 32));
        CHECK(q.islands >= 2 && q.islands <= 8);
        CHECK(q.stretch < 6.0);
        CHECK(q.overlap < 0.01);
    }
    {
        const Quality q = unwrap_and_measure("cylinder", ops::make_cylinder(0.5f, 2.0f, 48));
        CHECK(q.islands <= 6);
        CHECK(q.stretch < 1.5);
        CHECK(q.overlap < 0.01);
    }
    {
        const Quality q = unwrap_and_measure("torus", ops::make_torus());
        CHECK(q.islands <= 8);
        CHECK(q.stretch < 4.0);
        CHECK(q.overlap < 0.01);
    }
    {
        // A smooth blob: a subdivided cube, no sharp edges to cut along.
        const Mesh blob = ops::subdivide(ops::make_cube(), 3);
        const Quality q = unwrap_and_measure("subdivided cube", blob);
        CHECK(q.islands <= 12);
        CHECK(q.stretch < 6.0);
        CHECK(q.overlap < 0.01);
    }
    {
        const Mesh big = ops::subdivide(ops::make_cube(), 5);
        const Quality q = unwrap_and_measure("subdivided cube, level 5", big);
        CHECK(q.overlap < 0.01);
    }
}

void test_seams() {
    std::printf("  seams: a path cuts a cylinder's side open into one piece\n");
    // An open tube (no caps): it needs one cut along its length to lie flat.
    Mesh tube = ops::make_cylinder(0.5f, 2.0f, 48);
    {
        Mesh side;
        side.positions = tube.positions;
        side.normals = tube.normals;
        for (std::size_t t = 0; t < tube.indices.size(); t += 3) {
            const glm::vec3 n = glm::cross(tube.positions[tube.indices[t + 1]] - tube.positions[tube.indices[t]],
                                           tube.positions[tube.indices[t + 2]] - tube.positions[tube.indices[t]]);
            if (std::abs(glm::normalize(n).z) > 0.5f) continue;
            side.indices.insert(side.indices.end(), {tube.indices[t], tube.indices[t + 1], tube.indices[t + 2]});
        }
        tube = side;
    }
    ops::UnwrapOptions options;
    options.seam_angle = 180.0f;
    options.seams = {{glm::vec3(0.0f, -0.5f, -1.0f), glm::vec3(0.0f, -0.5f, 1.0f)}};
    const Quality q = unwrap_and_measure("open tube, seam down the front", tube, options);
    CHECK(q.islands == 1);
    CHECK(q.stretch < 1.05);
    CHECK(q.overlap < 0.005);
}

void test_modifier() {
    std::printf("  the uv_project modifier unwraps, with seams that move with the object\n");
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"location", {2, 0, 1}}});
    run(p, "add_modifier", {{"name", "Ball"}, {"type", "uv_project"}, {"projection", "unwrap"}, {"seams", {{{2, -1, 1}, {2, 0, 2}}}}});
    const CommandResult r = run(p, "get_scene", json::object());
    const std::string text = r.data.dump();
    CHECK(text.find("\"unwrap\"") != std::string::npos);
    const Object* ball = p.scene().find_by_name("Ball");
    CHECK(ball && ball->modifiers.size() == 1 && ball->modifiers[0].uv_seams.size() == 1);
    if (ball && !ball->modifiers.empty() && !ball->modifiers[0].uv_seams.empty()) {
        // Kept in the ball's own coordinates.
        CHECK(glm::length(ball->modifiers[0].uv_seams[0][0] - glm::vec3(0, -1, 0)) < 1e-4f);
    }
    CHECK(ball && ball->shown_mesh() && ball->shown_mesh()->uvs.size() == ball->shown_mesh()->positions.size());
    if (!ball || ball->modifiers.empty()) return;
    const std::string modifier = ball->modifiers[0].name;
    CHECK(!p.execute("set_modifier", {{"name", "Ball"}, {"modifier", modifier}, {"seam_angle", 200}}).ok);
    CHECK(!p.execute("set_modifier", {{"name", "Ball"}, {"modifier", modifier}, {"seams", {{{0, 0, 0}}}}}).ok);
    CHECK(!p.execute("set_modifier", {{"name", "Ball"}, {"modifier", modifier}, {"projection", "peel"}}).ok);
    // Scene files keep the unwrap and its seams.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p49";
    std::filesystem::create_directories(dir);
    run(p, "set_modifier", {{"name", "Ball"}, {"modifier", modifier}, {"seam_angle", 45}});
    run(p, "save_scene", {{"path", (dir / "unwrap.shapeword").string()}, {"overwrite", true}});
    CommandProcessor q;
    run(q, "open_scene", {{"path", (dir / "unwrap.shapeword").string()}});
    const Object* again = q.scene().find_by_name("Ball");
    CHECK(again && again->modifiers.size() == 1);
    if (again && again->modifiers.size() == 1) {
        CHECK(again->modifiers[0].uv_projection == 5);
        CHECK(again->modifiers[0].uv_seam_angle == 45.0f);
        CHECK(again->modifiers[0].uv_seams.size() == 1 && again->modifiers[0].uv_seams[0].size() == 2);
    }

    run(p, "set_modifier", {{"name", "Ball"}, {"modifier", modifier}, {"seams", json::array()}, {"seam_angle", 180}});
    CHECK(p.scene().find_by_name("Ball")->modifiers[0].uv_seams.empty());
}

}  // namespace

void run_phase49_tests() {
    test_shapes();
    test_seams();
    test_modifier();
}
