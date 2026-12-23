// Lofts through cross-sections, and terrain.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/loft.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/terrain.hpp"

using namespace shapeword;
using nlohmann::json;
using ops::LoftEnds;
using ops::LoftSection;

namespace {

template <typename F>
bool refuses(F f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

bool close(float a, float b, float by) { return std::abs(a - b) <= by; }

void test_lofts() {
    test::context = "lofts";
    // A cylinder, in every direction: closed, facing outward, of the right volume and size.
    for (const glm::vec3& d : {glm::vec3(0, 0, 1), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0), glm::vec3(-1, 0, 0), glm::vec3(1, 1, 0.5f), glm::vec3(0.1f, 0, 1)}) {
        const glm::vec3 along = glm::normalize(d);
        const Mesh m = ops::make_loft({{along * -1.0f, {2, 2}}, {along * 0.3f, {2, 2}}, {along * 3.0f, {2, 2}}});
        CHECK(m.validate().empty() && ops::is_closed(m));
        CHECK(close(static_cast<float>(ops::signed_volume(m)), 12.566f, 0.06f));
    }
    // x to the right seen from the first section to the last, y up; upright: the world's.
    const std::vector<glm::vec2> flag = {{0, 0}, {2, 0}, {0, 1}};
    Bounds b = ops::make_loft({{{0, 0, 0}, {}, 1, flag}, {{0, 5, 0}, {}, 1, flag}}).bounds();
    CHECK(close(b.max.x, 2, 0.1f) && close(b.min.x, 0, 0.01f) && close(b.max.z, 1, 0.1f) && close(b.min.z, 0, 0.01f) && close(b.max.y, 5, 1e-4f));
    for (const float up : {1.0f, -1.0f}) {
        b = ops::make_loft({{{0, 0, 0}, {}, 1, flag}, {{0, 0, 3 * up}, {}, 1, flag}}).bounds();
        CHECK(close(b.max.x, 2, 0.1f) && close(b.min.x, 0, 0.01f) && close(b.max.y, 1, 0.1f) && close(b.min.y, 0, 0.01f));
    }
    // Through each section, without swinging out between unevenly spaced ones.
    const Mesh bottle = ops::make_loft({{{0, 0, 0}, {1, 1}, 0.2f}, {{0, 0, 2}, {1, 1}, 0.4f}, {{0, 0, 2.3f}, {0.3f, 0.3f}}, {{0, 0, 3}, {0.3f, 0.3f}}});
    CHECK(ops::is_closed(bottle));
    b = bottle.bounds();
    CHECK(b.max.x < 0.505f && b.max.x > 0.49f && close(b.max.z, 3, 1e-4f) && close(b.min.z, 0, 1e-4f));
    // From a rectangle to an ellipse.
    const auto area = [](float round) {
        return ops::signed_volume(ops::make_loft({{{0, 0, 0}, {1, 1}, round}, {{0, 0, 1}, {1, 1}, round}}, true, LoftEnds::Flat, 128));
    };
    CHECK(close(static_cast<float>(area(1.0f)), 0.785f, 0.01f) && area(0.5f) > 0.88 && area(0.0f) > 0.98 && area(0.0f) <= 1.0);
    // Ends.
    const Mesh round = ops::make_loft({{{0, 0, 0}, {1, 1}}, {{0, 0, 2}, {1, 1}}}, true, LoftEnds::Round);
    CHECK(ops::is_closed(round) && round.bounds().max.z > 2.2f && round.bounds().min.z < -0.2f && ops::signed_volume(round) > 1.6);
    CHECK(!ops::is_closed(ops::make_loft({{{0, 0, 0}, {1, 1}}, {{0, 0, 2}, {1, 1}}}, true, LoftEnds::Open)));
    const Mesh pointed = ops::make_loft({{{0, 0, 0}, {0, 0}}, {{0, 1, 0}, {1, 1}}, {{0, 2, 0}, {0, 0}}});
    CHECK(pointed.validate().empty() && ops::signed_volume(pointed) > 0.3);
    // A bend, and an outline drawn clockwise.
    CHECK(ops::signed_volume(ops::make_loft({{{0, 0, 0}, {1, 1}}, {{0, 3, 0}, {1, 1}}, {{2, 5, 1}, {1, 1}}, {{5, 5, 3}, {0.5f, 1}}})) > 3.0);
    CHECK(ops::signed_volume(ops::make_loft({{{0, 0, 0}, {}, 1, {{0, 0}, {0, 1}, {2, 0}}}, {{0, 5, 0}, {}, 1, flag}})) > 4.5);

    CHECK(refuses([] { ops::make_loft({{{0, 0, 0}, {1, 1}}}); }));
    CHECK(refuses([] { ops::make_loft({{{0, 0, 0}, {1, 1}}, {{0, 0, 0}, {2, 2}}}); }));
    CHECK(refuses([] { ops::make_loft({{{0, 0, 0}, {1, 1}}, {{0, 0, 2}, {1, 1}}, {{0, 0, 1}, {1, 1}}}); }));
    CHECK(refuses([] { ops::make_loft({{{0, 0, 0}, {-1, 1}}, {{0, 0, 2}, {1, 1}}}); }));
    CHECK(refuses([] { ops::make_loft({{{0, 0, 0}, {}, 1, {{0, 0}, {1, 1}, {2, 2}}}, {{0, 0, 2}, {1, 1}}}); }));
    CHECK(refuses([] { ops::make_loft({{{0, 0, NAN}, {1, 1}}, {{0, 0, 2}, {1, 1}}}); }));
}

float height_at(const Mesh& m, float x, float y) {
    float best = 1e30f, z = 0.0f;
    for (const glm::vec3& p : m.positions) {
        const float d = glm::length(glm::vec2(p.x - x, p.y - y));
        if (d < best) {
            best = d;
            z = p.z;
        }
    }
    return z;
}

void test_terrain() {
    test::context = "terrain";
    using ops::TerrainSettings;
    using ops::TerrainStyle;
    for (const TerrainStyle style : {TerrainStyle::Hills, TerrainStyle::Mountains, TerrainStyle::Dunes, TerrainStyle::Canyon, TerrainStyle::Island}) {
        TerrainSettings s;
        s.size = {80, 60};
        s.height = 12;
        s.style = style;
        s.detail = 80;
        const Mesh m = ops::make_terrain(s);
        const Bounds b = m.bounds();
        CHECK(m.validate().empty());
        CHECK(close(b.min.x, -40, 1e-3f) && close(b.max.x, 40, 1e-3f) && close(b.max.y, 30, 1e-3f) && close(b.min.z, 0, 1e-3f));
        CHECK(b.max.z > 5.0f && b.max.z < 15.0f);
        CHECK(std::all_of(m.normals.begin(), m.normals.end(), [](const glm::vec3& n) { return n.z > 0.0f; }));
        // The same again; another seed is another ground.
        CHECK(ops::make_terrain(s).positions == m.positions);
        s.seed = 2;
        CHECK(ops::make_terrain(s).positions != m.positions);
        s.base = 2;
        const Mesh block = ops::make_terrain(s);
        CHECK(ops::is_closed(block) && ops::signed_volume(block) > 80 * 60 * 2 && close(block.bounds().min.z, -2, 1e-3f));
    }
    // An island ends under water all around: its rim is its lowest part.
    TerrainSettings s;
    s.style = TerrainStyle::Island;
    s.detail = 60;
    s.erosion = 0;
    const Mesh island = ops::make_terrain(s);
    CHECK(height_at(island, -50, -50) < 0.5f && height_at(island, 50, 0) < 0.5f);
    // Peaks and flats are where they were put.
    s = {};
    s.height = 4;
    s.detail = 100;
    s.erosion = 0.3f;
    s.peaks = {{{20, 20}, 15, 30, false}};
    s.flats = {{{-25, -20}, 10, 0, false}, {{25, -30}, 6, 2.5f, true}};
    const Mesh m = ops::make_terrain(s);
    CHECK(height_at(m, 20, 20) > height_at(m, -40, 40) + 18.0f);
    CHECK(close(height_at(m, -25, -20), height_at(m, -31, -17), 1e-3f));
    CHECK(close(height_at(m, 25, -30), 2.5f, 1e-3f) && close(height_at(m, 28, -28), 2.5f, 1e-3f));
    for (const auto& change : std::vector<void (*)(TerrainSettings&)>{[](TerrainSettings& t) { t.size.x = 0; }, [](TerrainSettings& t) { t.detail = 5000; },
                                                                      [](TerrainSettings& t) { t.erosion = 2; }, [](TerrainSettings& t) { t.height = NAN; },
                                                                      [](TerrainSettings& t) { t.peaks = {{{0, 0}, 0, 1, false}}; }}) {
        TerrainSettings bad;
        change(bad);
        CHECK(refuses([&] { ops::make_terrain(bad); }));
    }
}

void test_surface_tools() {
    test::context = "loft and terrain tools";
    CommandProcessor p;
    CommandResult r = p.execute("apply_scene", {{"objects",
        {{"Ground", {{"make", {{"terrain", {60, 40}}, {"style", "mountains"}, {"detail", 40}, {"flats", {{{"at", {0, 0}}, {"radius", 8}}}}}}, {"material", "grass"}}},
         {"Hull", {{"make", {{"loft", {{{"at", {0, 0, 0}}, {"size", {0.2, 0.4}}}, {{"at", {0, 2, 0}}, {"size", {2, 1}}, {"round", 0.5}}, {{"at", {0, 5, 0.1}}, {"size", {1.6, 1}}}}}, {"ends", "round"}}},
                   {"location", {0, 0}}, {"on", "Ground"}}}}}});
    CHECK(r.ok);
    if (!r.ok) std::fprintf(stderr, "  %s\n", r.data.dump().c_str());
    const Object* hull = p.scene().find_by_name("Hull");
    const Object* ground = p.scene().find_by_name("Ground");
    CHECK(hull != nullptr && ground != nullptr && hull->recipe_holds() && ground->recipe_holds());
    if (hull != nullptr && ground != nullptr) CHECK(p.scene().world_bounds(*hull).min.z > p.scene().world_bounds(*ground).min.z);
    CHECK(p.execute("create_terrain").ok);
    // Without a location the sections are where they say.
    r = p.execute("create_loft", {{"name", "Pod"}, {"sections", {{{"at", {10, 0, 5}}, {"size", {1, 1}}}, {{"at", {10, 2, 5}}, {"size", {1, 1}}}}}});
    CHECK(r.ok && glm::length(p.scene().world_bounds(*p.scene().find_by_name("Pod")).center() - glm::vec3(10, 1, 5)) < 1e-3f);
    for (const json& bad : {json::object(), json{{"sections", 5}}, json{{"sections", {1, 2}}}, json{{"sections", {{{"at", {0, 0, 0}}}, {{"at", {0, 0, 1}}}}}},
                            json{{"sections", {{{"at", {0, 0, 0}}, {"size", {1, 1}}, {"round", 2}}, {{"at", {0, 0, 1}}, {"size", {1, 1}}}}}}}) {
        CHECK(!p.execute("create_loft", bad).ok);
    }
    CHECK(!p.execute("create_terrain", {{"size", "big"}}).ok && !p.execute("create_terrain", {{"style", "moon"}}).ok);
    CHECK(!p.execute("create_terrain", {{"peaks", {{{"at", {0, 0}}, {"height", 3}}}}}).ok);
}

}  // namespace

void run_surface_tests() {
    test_lofts();
    test_terrain();
    test_surface_tools();
}
