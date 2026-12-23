// Phase 64: sculpting described in words. Strokes (raise, carve, smooth, crease, fold, wrinkles,
// roughen, ...) around a point, along a path, over picked faces or everywhere; the surface grows
// finer where they reach and stays closed.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/sculpt.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

ops::SharedVertexMesh sphere() { return ops::weld(ops::make_uv_sphere(1.0f, 32, 16)); }

// Every edge is shared by exactly two triangles: no cracks.
bool closed(const ops::SharedVertexMesh& g) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edges;
    for (std::size_t t = 0; t + 2 < g.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            std::uint32_t a = g.indices[t + static_cast<std::size_t>(k)], b = g.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            if (a > b) std::swap(a, b);
            ++edges[{a, b}];
        }
    }
    for (const auto& [e, n] : edges) {
        if (n != 2) return false;
    }
    return true;
}

float farthest_along(const ops::SharedVertexMesh& g, const glm::vec3& axis) {
    float best = -1e9f;
    for (const glm::vec3& p : g.positions) best = std::max(best, glm::dot(p, axis));
    return best;
}

float radius_at(const ops::SharedVertexMesh& g, const glm::vec3& direction) {
    // The distance from the center of the vertex nearest the direction.
    float best = -2.0f, r = 0.0f;
    for (const glm::vec3& p : g.positions) {
        const float c = glm::dot(glm::normalize(p), direction);
        if (c > best) {
            best = c;
            r = glm::length(p);
        }
    }
    return r;
}

void test_raise_and_carve() {
    test::context = "raise and carve";
    ops::SculptStroke raise;
    raise.tool = ops::SculptTool::Raise;
    raise.at = glm::vec3(0, 0, 1);
    raise.radius = 0.4f;
    raise.strength = 0.15f;
    const ops::SharedVertexMesh before = sphere();
    const ops::SculptResult r = ops::sculpt(before, {raise}, {});
    CHECK(r.added_triangles > 0);
    CHECK(r.geometry.indices.size() / 3 == before.indices.size() / 3 + r.added_triangles);
    CHECK(closed(r.geometry));
    const float top = farthest_along(r.geometry, {0, 0, 1});
    CHECK(top > 1.13f && top < 1.17f);
    CHECK(r.strokes.size() == 1 && r.strokes[0].vertices > 0 && std::abs(r.strokes[0].moved - 0.15f) < 0.01f);
    // Far from the stroke nothing moved.
    CHECK(std::abs(radius_at(r.geometry, {0, 0, -1}) - 1.0f) < 1e-3f);
    CHECK(std::abs(radius_at(r.geometry, {1, 0, 0}) - 1.0f) < 0.01f);

    ops::SculptStroke carve = raise;
    carve.tool = ops::SculptTool::Carve;
    carve.at = glm::vec3(1, 0, 0);
    const ops::SculptResult c = ops::sculpt(before, {carve}, {});
    CHECK(std::abs(radius_at(c.geometry, {1, 0, 0}) - 0.85f) < 0.01f);
    CHECK(closed(c.geometry));

    // The detail asked for: edges near the stroke get no longer than it.
    ops::SculptOptions fine;
    fine.detail = 0.03f;
    const ops::SculptResult f = ops::sculpt(before, {raise}, fine);
    CHECK(f.added_triangles > r.added_triangles);
    float longest = 0.0f;
    for (std::size_t t = 0; t + 2 < f.geometry.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 a = f.geometry.positions[f.geometry.indices[t + static_cast<std::size_t>(k)]];
            const glm::vec3 b = f.geometry.positions[f.geometry.indices[t + static_cast<std::size_t>((k + 1) % 3)]];
            if (glm::distance(glm::vec3(0, 0, 1), a) < 0.2f && glm::distance(glm::vec3(0, 0, 1), b) < 0.2f) longest = std::max(longest, glm::distance(a, b));
        }
    }
    CHECK(longest > 0.0f && longest < 0.03f * 2.5f);  // raised afterwards, so a little stretched

    // Too many triangles is an error, not a hang.
    ops::SculptOptions capped;
    capped.detail = 0.002f;
    capped.max_triangles = 20000;
    bool threw = false;
    try {
        ops::sculpt(before, {raise}, capped);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_smooth_and_flatten() {
    test::context = "smooth and flatten";
    ops::SculptStroke rough;
    rough.tool = ops::SculptTool::Roughen;
    rough.radius = 3.0f;  // everywhere
    rough.strength = 0.05f;
    rough.spacing = 0.2f;
    ops::SculptOptions options;
    options.detail = 0.08f;
    const ops::SculptResult r = ops::sculpt(sphere(), {rough}, options);
    const auto spread = [](const ops::SharedVertexMesh& g) {
        float lo = 1e9f, hi = -1e9f;
        for (const glm::vec3& p : g.positions) {
            lo = std::min(lo, glm::length(p));
            hi = std::max(hi, glm::length(p));
        }
        return hi - lo;
    };
    CHECK(spread(r.geometry) > 0.03f);
    CHECK(closed(r.geometry));

    ops::SculptStroke smooth;
    smooth.tool = ops::SculptTool::Smooth;
    smooth.radius = 3.0f;
    smooth.strength = 0.8f;
    smooth.passes = 10;
    const ops::SculptResult s = ops::sculpt(r.geometry, {smooth}, options);
    CHECK(spread(s.geometry) < spread(r.geometry) * 0.6f);

    ops::SculptStroke flatten;
    flatten.tool = ops::SculptTool::Flatten;
    flatten.at = glm::vec3(0, 0, 1);
    flatten.radius = 0.5f;
    flatten.strength = 1.0f;
    flatten.falloff = ops::SculptFalloff::Constant;
    const ops::SculptResult f = ops::sculpt(sphere(), {flatten}, {});
    // The cap is pulled toward one plane: the top comes down.
    CHECK(farthest_along(f.geometry, {0, 0, 1}) < 0.99f);
}

void test_paths() {
    test::context = "crease, fold and wrinkles along a path";
    const ops::SharedVertexMesh plane = ops::weld(ops::make_plane(2.0f));
    ops::SculptStroke crease;
    crease.tool = ops::SculptTool::Crease;
    crease.path = {{-0.8f, 0, 0}, {0.8f, 0, 0}};
    crease.radius = 0.15f;
    crease.strength = 0.05f;
    const ops::SculptResult c = ops::sculpt(plane, {crease}, {});
    float lowest = 0.0f, lowest_off = 0.0f;
    for (const glm::vec3& p : c.geometry.positions) {
        if (std::abs(p.y) < 0.02f && std::abs(p.x) < 0.6f) lowest = std::min(lowest, p.z);
        if (std::abs(p.y) > 0.4f) lowest_off = std::min(lowest_off, p.z);
    }
    std::printf("  crease: %.4f deep on its line, %.4f away from it, %zu triangles added\n", lowest, lowest_off, c.added_triangles);
    CHECK(lowest < -0.04f);
    CHECK(lowest_off > -1e-4f);
    CHECK(c.added_triangles > 50);

    ops::SculptStroke fold = crease;
    fold.tool = ops::SculptTool::Fold;
    fold.strength = 0.05f;
    const ops::SculptResult f = ops::sculpt(plane, {fold}, {});
    float highest = 0.0f, dip = 0.0f;
    for (const glm::vec3& p : f.geometry.positions) {
        if (std::abs(p.x) < 0.6f && std::abs(p.y) < 0.02f) highest = std::max(highest, p.z);
        if (std::abs(p.x) < 0.6f) dip = std::min(dip, p.z);
    }
    CHECK(highest > 0.04f);
    CHECK(dip < -0.002f);  // the dips beside the ridge

    ops::SculptStroke wrinkles = crease;
    wrinkles.tool = ops::SculptTool::Wrinkles;
    wrinkles.radius = 0.3f;
    wrinkles.spacing = 0.06f;
    wrinkles.strength = 0.01f;
    const ops::SculptResult w = ops::sculpt(plane, {wrinkles}, {});
    // Several grooves across the path: the height, averaged in 1 cm strips along it, dips again and again.
    float strip[50] = {};
    int in_strip[50] = {};
    for (const glm::vec3& p : w.geometry.positions) {
        if (std::abs(p.x) >= 0.3f || std::abs(p.y) >= 0.25f) continue;
        const int k = std::clamp(static_cast<int>((p.y + 0.25f) / 0.01f), 0, 49);
        strip[k] += p.z;
        ++in_strip[k];
    }
    int turns = 0;
    for (int k = 1; k + 1 < 50; ++k) {
        if (in_strip[k - 1] == 0 || in_strip[k] == 0 || in_strip[k + 1] == 0) continue;
        const float before = strip[k - 1] / static_cast<float>(in_strip[k - 1]), here = strip[k] / static_cast<float>(in_strip[k]);
        const float after = strip[k + 1] / static_cast<float>(in_strip[k + 1]);
        if (here < before - 1e-4f && here < after - 1e-4f) ++turns;  // a groove's bottom
    }
    std::printf("  wrinkles: %d grooves across the path\n", turns);
    CHECK(turns >= 4);

    bool threw = false;
    ops::SculptStroke bad = crease;
    bad.path = {{0, 0, 0}};
    try {
        ops::sculpt(plane, {bad}, {});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

void test_speed() {
    test::context = "sculpting speed";
    // A head's strokes, one at a time: each should take a moment, not most of a minute.
    const ops::SharedVertexMesh head = ops::weld(ops::make_uv_sphere(0.5f, 32, 16));
    std::vector<ops::SculptStroke> strokes(4);
    strokes[0].tool = ops::SculptTool::Raise;
    strokes[0].at = glm::vec3(0, -0.5f, 0);
    strokes[0].radius = 0.15f;
    strokes[0].strength = 0.12f;
    strokes[1].tool = ops::SculptTool::Crease;
    strokes[1].path = {{-0.25f, -0.42f, 0.25f}, {0.25f, -0.42f, 0.25f}};
    strokes[1].radius = 0.06f;
    strokes[1].strength = 0.02f;
    strokes[2].tool = ops::SculptTool::Wrinkles;
    strokes[2].path = {{-0.3f, -0.3f, 0.4f}, {0.3f, -0.3f, 0.4f}};
    strokes[2].radius = 0.12f;
    strokes[2].spacing = 0.04f;
    strokes[2].strength = 0.006f;
    strokes[3].tool = ops::SculptTool::Smooth;
    strokes[3].strength = 0.3f;
    strokes[3].passes = 3;
#ifdef NDEBUG
    const double limit = 3.0;
#else
    const double limit = 15.0;  // debug code runs 10-20 times slower
#endif
    ops::SharedVertexMesh g = head;
    for (std::size_t i = 0; i < strokes.size(); ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        ops::SculptResult r = ops::sculpt(g, {strokes[i]}, {});
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  stroke %zu: %.2f s, %zu triangles\n", i + 1, seconds, r.geometry.indices.size() / 3);
        std::fflush(stdout);
        g = std::move(r.geometry);
        CHECK(seconds < limit);
    }
}

void test_command() {
    test::context = "sculpt command";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Head"}, {"location", {0, 0, 2}}}).ok);
    const std::size_t before = p.scene().find_by_name("Head")->mesh->triangle_count();
    CommandResult r = p.execute("sculpt", {{"name", "Head"},
                                           {"strokes", {{{"tool", "raise"}, {"at", {0, -1, 2}}, {"radius", 0.3}, {"strength", 0.1}},
                                                        {{"tool", "crease"}, {"path", {{-0.4, -0.9, 2.3}, {0.4, -0.9, 2.3}}}, {"radius", 0.1}, {"strength", 0.02}},
                                                        {{"tool", "smooth"}}}}});
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    const Object* head = p.scene().find_by_name("Head");
    CHECK(head->mesh->triangle_count() > before);
    CHECK(r.data["triangles"]["after"].get<std::size_t>() == head->mesh->triangle_count());
    CHECK(r.data["strokes"].size() == 3 && r.data["strokes"][0]["moved_vertices"].get<int>() > 0);
    // The nose points out of the front (-y), in world space though the object sits at z = 2.
    float front = 0.0f;
    for (const glm::vec3& v : head->mesh->positions) front = std::min(front, v.y);
    CHECK(front < -1.05f);
    CHECK(p.execute("undo", json::object()).ok);
    CHECK(p.scene().find_by_name("Head")->mesh->triangle_count() == before);

    // Faces on a box: raise the top.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Rock"}, {"size", 1}}).ok);
    r = p.execute("sculpt", {{"name", "Rock"}, {"strokes", {{{"tool", "raise"}, {"faces", {{"facing", "up"}}}, {"radius", 0.1}, {"strength", 0.1}}}}});
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    float top = -1e9f;
    for (const glm::vec3& v : p.scene().find_by_name("Rock")->mesh->positions) top = std::max(top, v.z);
    CHECK(top > 0.59f);

    // Errors that say what to do.
    r = p.execute("sculpt", {{"name", "Rock"}, {"strokes", {{{"tool", "smooth"}, {"strength", 2}}}}});
    CHECK(!r.ok && r.data.dump().find("0..1") != std::string::npos);
    r = p.execute("sculpt", {{"name", "Rock"}, {"strokes", {{{"tool", "raise"}, {"at", {0, 0, 0}}, {"path", {{0, 0, 0}, {1, 0, 0}}}}}}});
    CHECK(!r.ok && r.data.dump().find("one of") != std::string::npos);
    r = p.execute("sculpt", {{"name", "Rock"}, {"strokes", {{{"tool", "raise"}, {"faces", {{"facing", "up"}, {"within", {{"min", {5, 5, 5}}, {"max", {6, 6, 6}}}}}}}}}});
    CHECK(!r.ok && r.data.dump().find("picks no face") != std::string::npos);
    r = p.execute("sculpt", {{"name", "Rock"}, {"strokes", {{{"tool", "raise"}, {"at", {20, 20, 20}}}}}});
    CHECK(r.ok && r.data.contains("warnings"));
}

}  // namespace

void run_phase64_tests() {
    test_raise_and_carve();
    test_smooth_and_flatten();
    test_paths();
    test_speed();
    test_command();
}
