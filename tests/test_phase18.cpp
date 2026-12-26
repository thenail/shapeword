// Phase 18: exposure warnings, the tiles pattern, clearer advice for lights inside glowing objects,
// and scatter_objects avoiding only the objects it is told to.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/scene_check.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void test_exposure() {
    test::context = "exposure";
    auto picture = [](std::uint8_t first, std::uint8_t rest, std::size_t first_count) {
        std::vector<std::uint8_t> rgb(100 * 3, rest);
        std::fill(rgb.begin(), rgb.begin() + static_cast<std::ptrdiff_t>(first_count * 3), first);
        return rgb;
    };
    const std::vector<std::uint8_t> white = picture(255, 255, 0);
    const auto over = exposure_warning(white.data(), 100);
    CHECK(over && over->find("100% of the picture is pure white") != std::string::npos);
    const std::vector<std::uint8_t> black = picture(0, 0, 0);
    const auto under = exposure_warning(black.data(), 100);
    CHECK(under && under->find("nearly black") != std::string::npos);
    // A grey picture, or a white backdrop behind a subject, is fine.
    const std::vector<std::uint8_t> grey = picture(128, 128, 0);
    CHECK(!exposure_warning(grey.data(), 100));
    const std::vector<std::uint8_t> backdrop = picture(255, 90, 45);
    CHECK(!exposure_warning(backdrop.data(), 100));
    CHECK(!exposure_warning(nullptr, 0));
}

void test_tiles() {
    test::context = "tiles";
    Material m;
    m.pattern = Pattern::Tiles;
    m.base_color = glm::vec3(0.9f);
    m.pattern_color = glm::vec3(0.2f, 0.3f, 0.4f);
    // Grout on the tile borders (every half repeat), tile color in the middle of a tile.
    CHECK(ops::pattern_color(m, 0.5f, 0.25f) == m.pattern_color);
    CHECK(ops::pattern_color(m, 0.0f, 0.3f) == m.pattern_color);
    const glm::vec3 tile = ops::pattern_color(m, 0.25f, 0.25f);
    CHECK(tile.r > 0.8f && tile.r < 1.0f && tile.r == tile.g);
    // The grout lies low, the tile faces high.
    CHECK(ops::pattern_height(m, 0.5f, 0.25f) < 0.1f);
    CHECK(ops::pattern_height(m, 0.25f, 0.25f) > 0.99f);

    // Through the commands and a saved scene.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_p18";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Splash"}, {"pattern", "tiles"}, {"pattern_scale", 0.3}}).ok);
    CHECK(p.execute("save_scene", {{"path", "p18.shapeword"}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "p18.shapeword"}}).ok);
    const Object* splash = q.scene().find_by_name("Splash");
    CHECK(splash && splash->material.pattern == Pattern::Tiles);
    CHECK(q.execute("get_scene").data.dump().find("\"tiles\"") != std::string::npos);
    std::filesystem::remove_all(dir);
}

void test_light_in_glow() {
    test::context = "light inside a glowing object";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Flame"}, {"radius", 0.05}, {"location", {0, 0, 1}},
                                          {"emission", "#ffaa44"}, {"emission_strength", 10}}).ok);
    CHECK(p.execute("create_light", {{"name", "Glow"}, {"type", "point"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.1}, {"location", {2, 0, 1}}}).ok);
    CHECK(p.execute("create_light", {{"name", "Lost"}, {"type", "point"}, {"location", {2, 0, 1}}}).ok);
    std::string glowing, plain;
    for (const ops::SceneIssue& issue : ops::check_scene(p.scene()).issues) {
        if (issue.kind != "light_inside") continue;
        if (issue.message.find("'Flame'") != std::string::npos) glowing = issue.message;
        if (issue.message.find("'Ball'") != std::string::npos) plain = issue.message;
    }
    CHECK(glowing.find("emission_strength") != std::string::npos);
    CHECK(!plain.empty() && plain.find("emission_strength") == std::string::npos);
}

void test_avoid_list() {
    test::context = "scatter avoid list";
    // A path strip and a big bench block on a lawn; trees told to avoid only the path stay off it
    // but may stand through the bench.
    auto lawn = [](CommandProcessor& p) {
        CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"size", 10}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "cone"}, {"name", "Tree"}, {"radius", 0.2}, {"depth", 1}, {"location", {0, 0, 20}}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Path"}, {"dimensions", {10, 1, 0.05}}, {"location", {0, 0, 0.025}}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Bench"}, {"dimensions", {10, 3, 0.05}}, {"location", {0, 3, 0.025}}}).ok);
    };
    CommandProcessor p;
    lawn(p);
    const CommandResult r = p.execute("scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"count", 60}, {"seed", 5},
                                                          {"uncovered_only", false}, {"avoid_objects", {"Path"}}});
    CHECK(r.ok);
    int on_path = 0, on_bench = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.parent == 0 || o.name.rfind("Tree", 0) != 0) continue;
        const Bounds b = p.scene().world_bounds(o);
        if (b.max.y > -0.5f && b.min.y < 0.5f) ++on_path;
        if (b.max.y > 1.5f && b.min.y < 4.5f) ++on_bench;
    }
    CHECK(on_path == 0 && on_bench > 0);

    // One named is avoided when it is hidden too: a flat marker that keeps a clearing free.
    CommandProcessor h;
    lawn(h);
    CHECK(h.execute("set_visibility", {{"names", {"Path"}}, {"visible", false}}).ok);
    CHECK(h.execute("scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"count", 60}, {"seed", 5}, {"avoid_objects", {"Path"}}}).ok);
    int copies = 0;
    for (const Object& o : h.scene().objects()) {
        if (o.parent == 0 || o.name.rfind("Tree", 0) != 0) continue;
        ++copies;
        const Bounds b = h.scene().world_bounds(o);
        CHECK(b.max.y <= -0.45f || b.min.y >= 0.45f);
    }
    CHECK(copies > 20 && !h.scene().find_by_name("Path")->visible);

    CommandProcessor q;
    lawn(q);
    CHECK(!q.execute("scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"avoid_objects", {"Nowhere"}}}).ok);
    CHECK(!q.execute("scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"avoid_objects", {1, 2}}}).ok);
}

}  // namespace

void run_phase18_tests() {
    test_exposure();
    test_tiles();
    test_light_in_glow();
    test_avoid_list();
}
