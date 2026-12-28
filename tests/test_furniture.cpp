// Ready-made furniture of 2.0: every kind in every style and in several sizes is closed, light, exactly as large as
// asked for and stands on the ground; books stay on their shelves; and nothing in it alarms the scene check.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/generators.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/scene_check.hpp"

using namespace shapeword;
using nlohmann::json;
using ops::FurnitureKind;
using ops::FurnitureStyle;

namespace {

Bounds bounds_of(const ops::Generated& g) {
    Bounds all;
    for (const ops::GeneratedPart& part : g.parts) all.expand(part.mesh.bounds());
    return all;
}

std::size_t triangles_of(const ops::Generated& g) {
    std::size_t n = 0;
    for (const ops::GeneratedPart& part : g.parts) n += part.mesh.triangle_count();
    return n;
}

struct Kind {
    FurnitureKind kind;
    const char* name;
    std::vector<glm::vec3> sizes;  // besides its own
};

const std::vector<Kind>& kinds() {
    static const std::vector<Kind> list = {
        {FurnitureKind::Table, "table", {{0.5f, 0.5f, 0.5f}, {3.0f, 1.0f, 0.74f}, {1.1f, 0.6f, 0.4f}, {0.3f, 0.25f, 0.2f}}},
        {FurnitureKind::Chair, "chair", {{0.4f, 0.42f, 0.8f}, {0.6f, 0.6f, 1.15f}, {0.25f, 0.28f, 0.5f}}},
        {FurnitureKind::Sofa, "sofa", {{1.1f, 0.7f, 0.7f}, {1.5f, 0.8f, 0.78f}, {3.2f, 1.05f, 0.9f}}},
        {FurnitureKind::Armchair, "armchair", {{0.7f, 0.7f, 0.72f}, {1.1f, 1.0f, 1.0f}}},
        {FurnitureKind::LoungeChair, "lounge_chair", {{0.6f, 0.65f, 0.7f}, {0.85f, 0.9f, 1.0f}}},
        {FurnitureKind::Counter, "counter", {{0.5f, 0.5f, 0.85f}, {3.6f, 0.65f, 0.92f}}},
        {FurnitureKind::Curtains, "curtains", {{1.2f, 0.1f, 1.6f}, {4.0f, 0.2f, 2.8f}}},
        {FurnitureKind::Cushion, "cushion", {{0.3f, 0.1f, 0.3f}, {0.6f, 0.15f, 0.35f}}},
        {FurnitureKind::Picture, "picture", {{0.3f, 0.02f, 0.4f}, {1.6f, 0.04f, 1.0f}}},
        {FurnitureKind::Books, "books", {{0.12f, 0.15f, 0.2f}, {1.2f, 0.2f, 0.3f}}},
    };
    return list;
}

void test_shapes() {
    for (const Kind& k : kinds()) {
        std::vector<glm::vec3> sizes = k.sizes;
        sizes.push_back(ops::default_dimensions(k.kind));
        std::size_t most = 0;
        for (const FurnitureStyle style : {FurnitureStyle::Modern, FurnitureStyle::Classic}) {
            for (const glm::vec3& size : sizes) {
                const std::string label = std::string(k.name) + (style == FurnitureStyle::Classic ? " classic " : " ") + std::to_string(size.x);
                test::context = label.c_str();
                ops::FurnitureOptions o;
                o.kind = k.kind;
                o.style = style;
                o.dimensions = size;
                const ops::Generated g = ops::make_furniture(o);
                const Bounds b = bounds_of(g);
                const glm::vec3 low(-0.5f * size.x, -0.5f * size.y, 0.0f), high(0.5f * size.x, 0.5f * size.y, size.z);
                for (int a = 0; a < 3; ++a) CHECK(std::abs(b.min[a] - low[a]) < 0.001f && std::abs(b.max[a] - high[a]) < 0.001f);
                for (const ops::GeneratedPart& part : g.parts) {
                    CHECK(part.mesh.validate().empty());
                    CHECK(ops::is_closed(part.mesh));
                    CHECK(ops::signed_volume(part.mesh) > 0.0);
                    if (!ops::is_closed(part.mesh)) std::printf("    not closed: %s%s\n", k.name, part.suffix.c_str());
                }
                if (size.x < 2.5f) most = std::max(most, triangles_of(g));
                // The same again, triangle by triangle.
                CHECK(ops::make_furniture(o).parts[0].mesh.positions == g.parts[0].mesh.positions);
            }
        }
        std::printf("  %s: at most %zu triangles\n", k.name, most);
        CHECK(most <= 20000);
    }
    test::context = "simple";
    ops::FurnitureOptions o;
    o.kind = FurnitureKind::Table;
    const std::size_t modern = triangles_of(ops::make_furniture(o));
    o.style = FurnitureStyle::Simple;
    CHECK(ops::make_furniture(o).parts.size() == 1 && triangles_of(ops::make_furniture(o)) != modern);
}

void test_filled() {
    for (const glm::vec3 size : {glm::vec3(0.9f, 0.32f, 1.8f), glm::vec3(0.5f, 0.25f, 0.9f), glm::vec3(1.8f, 0.3f, 2.2f)}) {
        std::size_t before = 0;
        for (const float filled : {0.0f, 0.3f, 0.8f, 1.0f}) {
            for (std::uint32_t seed = 1; seed <= 12; ++seed) {
                const std::string label = "bookcase " + std::to_string(size.x) + " filled " + std::to_string(filled) + " seed " + std::to_string(seed);
                test::context = label.c_str();
                ops::FurnitureOptions o;
                o.kind = FurnitureKind::Bookcase;
                o.dimensions = size;
                o.filled = filled;
                o.seed = seed;
                const ops::Generated g = ops::make_furniture(o);
                CHECK((g.parts.size() > 1) == (filled > 0.0f));
                // All of it between the sides, below the top and above the plinth.
                for (std::size_t i = 1; i < g.parts.size(); ++i) {
                    const Bounds b = g.parts[i].mesh.bounds();
                    const bool inside = b.min.x > -0.5f * size.x + 0.02f && b.max.x < 0.5f * size.x - 0.02f && b.min.y > -0.5f * size.y && b.max.y < 0.5f * size.y - 0.008f && b.min.z > 0.079f && b.max.z < size.z - 0.02f;
                    CHECK(inside);
                    if (!inside) std::printf("    %s: x %.3f..%.3f y %.3f..%.3f z %.4f..%.3f\n", g.parts[i].suffix.c_str(), b.min.x, b.max.x, b.min.y, b.max.y, b.min.z, b.max.z);
                    CHECK(g.parts[i].mesh.validate().empty() && ops::is_closed(g.parts[i].mesh));
                }
                if (seed == 1 && filled != 0.8f) {
                    CHECK(triangles_of(g) >= before);
                    before = triangles_of(g);
                }
                if (size.x < 1.0f) CHECK(triangles_of(g) <= 26000);
            }
        }
    }
    test::context = "loose cushions";
    for (int n = 0; n <= 5; ++n) {
        ops::FurnitureOptions o;
        o.kind = FurnitureKind::Sofa;
        o.throw_cushions = n;
        const ops::Generated g = ops::make_furniture(o);
        CHECK(g.parts.size() == 3u + static_cast<std::size_t>(n));
        const Bounds b = bounds_of(g);
        CHECK(std::abs(b.max.z - 0.82f) < 0.001f);
    }
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    return r;
}

void test_in_a_scene() {
    test::context = "in a scene";
    for (const char* style : {"modern", "classic", "simple"}) {
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 200}});  // large ground makes the check no coarser
        float x = -14.0f;
        for (const Kind& k : kinds()) {
            json args = {{"kind", k.name}, {"name", k.name}, {"style", style}, {"location", {x, 0, 0}}, {"rotation", {0, 0, 17}}};
            if (k.kind == FurnitureKind::Sofa) args["cushions"] = 4;
            if (k.kind == FurnitureKind::Armchair) args["cushions"] = 1;
            if (k.kind == FurnitureKind::Counter) args["splashback"] = 0.5;
            if (k.kind == FurnitureKind::Chair || k.kind == FurnitureKind::Counter) args["accent_color"] = "#3f7f8c";
            run(p, "create_furniture", args);
            x += 3.4f;
        }
        for (int seed = 1; seed <= 4; ++seed) {
            run(p, "create_furniture", {{"kind", "bookcase"}, {"name", "Books " + std::to_string(seed)}, {"filled", 0.3 * seed > 1 ? 1.0 : 0.3 * seed}, {"seed", seed}, {"location", {2 * seed, 4, 0}}});
            run(p, "create_furniture", {{"kind", "picture"}, {"name", "Picture " + std::to_string(seed)}, {"seed", seed}, {"location", {2 * seed, 6, 0}}});
        }
        // Things set down on them.
        run(p, "apply_scene", {{"capture", false}, {"objects", {
            {"Lamp", {{"make", {{"furniture", "table_lamp"}}}, {"on", "table"}}},
            {"Mug", {{"make", {{"shape", "cylinder"}, {"radius", 0.04}, {"depth", 0.09}}}, {"on", "counter"}}}}}});
        const float top = p.scene().world_bounds(*p.scene().find_by_name("Lamp")).min.z;
        CHECK(std::abs(top - 0.75f) < 0.002f);
        for (const ops::SceneIssue& issue : ops::check_scene(p.scene()).issues) {
            std::printf("    %s: %s\n", style, issue.message.c_str());
            CHECK(false);
        }
    }
}

void test_settings() {
    test::context = "settings";
    CommandProcessor p;
    // A lit shade glows warm in the usual cloth and in the color of a cloth that is given; tiles are glazed.
    run(p, "create_furniture", {{"kind", "table_lamp"}, {"name", "Linen"}});
    run(p, "create_furniture", {{"kind", "table_lamp"}, {"name", "Blue"}, {"accent_color", "#3060c0"}});
    run(p, "create_furniture", {{"kind", "counter"}, {"name", "Tiled"}, {"splashback", 0.5}});
    const glm::vec3 linen = p.scene().find_by_name("Linen shade")->material.emission, blue = p.scene().find_by_name("Blue shade")->material.emission;
    CHECK(linen.r > 1.5f * linen.g && linen.g > 1.5f * linen.b && blue.b > 1.5f * blue.r);
    CHECK(p.scene().find_by_name("Tiled tiles")->material.roughness < 0.1f);
    run(p, "delete_objects", {{"names", {"Linen", "Blue", "Tiled"}}});
    // Made again with fewer cushions, and with none.
    const auto count = [&] {
        return std::count_if(p.scene().objects().begin(), p.scene().objects().end(), [](const Object& o) { return o.name.rfind("Sofa cushion ", 0) == 0; });
    };
    for (const int n : {3, 1, 0, 2}) {
        run(p, "apply_scene", {{"capture", false}, {"objects", {{"Sofa", {{"make", {{"furniture", "sofa"}, {"cushions", n}}}, {"on", "ground"}}}}}});
        CHECK(count() == n);
    }
    const json made = run(p, "get_scene_document", json::object()).data["objects"]["Sofa"]["make"];
    CHECK(made["cushions"] == 2);

    for (const json& wrong : {json{{"kind", "table"}, {"filled", 0.5}}, json{{"kind", "bookcase"}, {"filled", 1.5}}, json{{"kind", "chair"}, {"cushions", 1}},
                              json{{"kind", "sofa"}, {"cushions", 40}}, json{{"kind", "table"}, {"style", "gothic"}}, json{{"kind", "counter"}, {"splashback", 9}},
                              json{{"kind", "books"}, {"drawn", 1}}, json{{"kind", "picture"}, {"image", "nowhere.png"}}}) {
        const std::size_t before = p.scene().objects().size();
        CHECK(!p.execute("create_furniture", wrong).ok);
        CHECK(p.scene().objects().size() == before);
    }
    // A lounge chair's preset is its wood, a counter's color its doors.
    run(p, "create_furniture", {{"kind", "lounge_chair"}, {"name", "Easier"}, {"material", "walnut"}});
    CHECK(p.scene().find_by_name("Easier cushions")->material.pattern != Pattern::Timber);  // which stays cloth
    run(p, "create_furniture", {{"kind", "lounge_chair"}, {"name", "Easy"}, {"material", "walnut"}, {"accent_color", "#204060"}});
    CHECK(p.scene().find_by_name("Easy")->material.pattern == Pattern::Timber);
    CHECK(p.scene().find_by_name("Easy cushions")->material.base_color.b > p.scene().find_by_name("Easy cushions")->material.base_color.r);
}

}  // namespace

void run_furniture_tests() {
    test_shapes();
    test_filled();
    test_in_a_scene();
    test_settings();
}
