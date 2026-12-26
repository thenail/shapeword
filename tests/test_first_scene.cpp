// What a first scene is made of: solid wood whose grain follows each part and turns to floorboards on broad
// things, presets that keep their character in another color, tubes placed by their points with and without a
// parent, and a scene check that leaves fitted parts alone and sees a stem go through the side of its vase.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/scene_check.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* command, const json& args) {
    CommandResult r = p.execute(command, args);
    CHECK(r.ok);
    if (!r.ok) std::fprintf(stderr, "  %s: %s\n", command, r.data.dump().c_str());
    return r;
}

const Object& get(const CommandProcessor& p, const char* name) { return *p.scene().find_by_name(name); }

Bounds world_box(const CommandProcessor& p, const char* name) {
    const Object& o = get(p, name);
    const glm::mat4 w = p.scene().world_matrix(o);
    Bounds b;
    for (const glm::vec3& v : o.shown_mesh()->positions) b.expand(glm::vec3(w * glm::vec4(v, 1.0f)));
    return b;
}

int count_issues(const CommandProcessor& p, const std::string& kind) {
    int n = 0;
    for (const ops::SceneIssue& issue : ops::check_scene(p.scene()).issues) n += issue.kind == kind ? 1 : 0;
    return n;
}

void test_grain() {
    test::context = "first scene: the grain follows each part";
    CommandProcessor p;
    run(p, "create_furniture", {{"kind", "table"}, {"name", "Table"}, {"material", "oak"}});
    const Object& table = get(p, "Table");
    CHECK(table.material.pattern == Pattern::Timber);
    const ops::MeshParts parts = ops::mesh_parts(*table.shown_mesh());
    CHECK(parts.sizes.size() == 9);  // a top, four legs and four aprons
    CHECK(parts.of_vertex.size() == table.shown_mesh()->positions.size());
    int up = 0, along_x = 0, along_y = 0;
    for (const glm::vec3& size : parts.sizes) {
        const int turn = ops::timber_turn(size);
        up += turn == 2 ? 1 : 0;
        along_x += turn == 1 ? 1 : 0;
        along_y += turn == 0 ? 1 : 0;
    }
    CHECK(up == 4 && along_x == 3 && along_y == 2);
    CHECK(ops::shown_pattern(Pattern::Timber, parts, glm::vec3(1.0f)) == Pattern::Timber);

    // As broad as a floor: boards. A cube scaled to a post: its grain runs up.
    const ops::MeshParts cube = ops::mesh_parts(ops::make_cube(2.0f));
    CHECK(cube.sizes.size() == 1 && cube.of_vertex.empty());
    CHECK(ops::shown_pattern(Pattern::Timber, cube, {2.5f, 2.0f, 0.02f}) == Pattern::Wood);
    CHECK(ops::shown_pattern(Pattern::Timber, cube, {0.05f, 0.05f, 1.0f}) == Pattern::Timber);
    CHECK(ops::shown_pattern(Pattern::Marble, cube, {2.5f, 2.0f, 0.02f}) == Pattern::Marble);
    CHECK(ops::timber_turn({0.1f, 0.1f, 2.0f}) == 2 && ops::timber_turn({2.0f, 0.1f, 0.1f}) == 1 && ops::timber_turn({0.1f, 2.0f, 0.1f}) == 0);

    // Turned to Z, v runs up on the sides that hold Z, and the axes say the same as the coordinates.
    for (const glm::vec3& n : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0)}) {
        const glm::vec2 a = ops::pattern_uv({0.1f, 0.2f, 0.3f}, n, 1.0f, 2), b = ops::pattern_uv({0.1f, 0.2f, 0.8f}, n, 1.0f, 2);
        CHECK(test::approx(b - a, glm::vec2(0.0f, 0.5f)));
        glm::vec3 u, v;
        ops::pattern_axes(n, 2, u, v);
        CHECK(test::approx(v, glm::vec3(0, 0, 1)));
    }
    // The tile repeats without a seam.
    for (int i = 0; i < 20; ++i) {
        const float u = 0.05f * static_cast<float>(i) + 0.013f, v = 0.037f * static_cast<float>(i) + 0.007f;
        CHECK(test::approx(ops::pattern_weights(Pattern::Timber, u, v), ops::pattern_weights(Pattern::Timber, u + 1.0f, v + 1.0f), 2e-2f));
    }
}

void test_wood_words() {
    test::context = "first scene: wood and planks by name";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}, {"pattern", "wood"}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "B"}, {"pattern", "planks"}, {"location", {4, 0, 0}}});
    CHECK(get(p, "A").material.pattern == Pattern::Timber && get(p, "B").material.pattern == Pattern::Wood);
    // What the document says is what it takes back.
    const json document = run(p, "get_scene_document", json::object()).data;
    CHECK(document["objects"]["A"]["make"].dump().find("planks") == std::string::npos);
    CommandProcessor q;
    run(q, "apply_scene", {{"objects", document["objects"]}, {"capture", false}});
    CHECK(get(q, "A").material.pattern == Pattern::Timber && get(q, "B").material.pattern == Pattern::Wood);
}

void test_tinted_presets() {
    test::context = "first scene: a preset in another color";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Oak"}, {"material", "oak"}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "White"}, {"material", {{"preset", "oak"}, {"color", "#f0f0f0"}}}, {"location", {4, 0, 0}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Own"}, {"material", {{"preset", "oak"}, {"color", "#f0f0f0"}, {"pattern_color", "#101010"}}}, {"location", {8, 0, 0}}});
    const Material &oak = get(p, "Oak").material, &white = get(p, "White").material, &own = get(p, "Own").material;
    for (int c = 0; c < 3; ++c) CHECK(test::approx(white.pattern_color[c] / white.base_color[c], oak.pattern_color[c] / oak.base_color[c], 1e-3f));
    CHECK(own.pattern_color.r < 0.01f);
}

void test_tube_places() {
    test::context = "first scene: a tube's location moves its points";
    CommandProcessor p;
    const json stem = {{"tube", {{0, 0, 0.02}, {0.01, 0, 0.2}, {0.04, 0, 0.4}}}, {"radius", 0.004}};
    run(p, "apply_scene", {{"capture", false}, {"objects", {
        {"Vase", {{"make", {{"shape", "box"}, {"dimensions", {0.1, 0.1, 0.2}}}}, {"location", {1, 2, 0.5}}}},
        {"Free", {{"make", stem}, {"location", {1, 2, 0.5}}}},
        {"Part", {{"make", stem}, {"parent", "Vase"}, {"location", {0, 0, 0}}}},
        {"Bare", {{"make", stem}, {"parent", "Vase"}}},
        {"Turned", {{"make", stem}, {"location", {1, 2, 0.5}}, {"rotation", {0, 0, 90}}}},
        {"Turned part", {{"make", stem}, {"parent", "Vase"}, {"location", {0, 0, 0}}, {"rotation", {0, 0, 90}}}}}}});
    const Bounds free = world_box(p, "Free");
    CHECK(test::approx(free.min.z, 0.52f, 0.004f) && test::approx(free.max.z, 0.9f, 0.004f));
    for (const char* name : {"Part", "Bare"}) CHECK(test::approx(world_box(p, name).min, free.min, 1e-3f) && test::approx(world_box(p, name).max, free.max, 1e-3f));
    CHECK(test::approx(world_box(p, "Turned").max, world_box(p, "Turned part").max, 1e-3f));

    // Moved later by the same rule.
    for (const char* name : {"Free", "Part"}) {
        const Bounds was = world_box(p, name);
        const glm::vec3 to = std::string(name) == "Free" ? glm::vec3(1, 2, 0.6f) : glm::vec3(0, 0, 0.1f);
        run(p, "apply_scene", {{"capture", false}, {"objects", {{name, {{"location", {to.x, to.y, to.z}}}}}}});
        CHECK(test::approx(world_box(p, name).min - was.min, glm::vec3(0, 0, 0.1f), 1e-3f));
    }
    // And read back into another scene, everything stands where it stood.
    const json document = run(p, "get_scene_document", json::object()).data;
    CommandProcessor q;
    run(q, "apply_scene", {{"objects", document["objects"]}, {"capture", false}});
    for (const char* name : {"Free", "Part", "Bare", "Turned", "Turned part"}) {
        CHECK(test::approx(world_box(q, name).min, world_box(p, name).min, 1e-3f) && test::approx(world_box(q, name).max, world_box(p, name).max, 1e-3f));
    }
    // Applied to the scene it came from it changes nothing.
    const Bounds before = world_box(p, "Turned part");
    run(p, "apply_scene", {{"objects", document["objects"]}, {"capture", false}});
    CHECK(test::approx(world_box(p, "Turned part").min, before.min, 1e-3f));
}

json box(double x, double y, double z, double sx, double sy, double sz) {
    return {{"make", {{"shape", "box"}, {"dimensions", {sx, sy, sz}}}}, {"location", {x, y, z}}};
}

void test_fitted() {
    test::context = "first scene: fitted parts are no mistake";
    CommandProcessor p;
    run(p, "apply_scene", {{"capture", false}, {"objects", {
        {"Wall", box(0, 0, 1.5, 4, 0.12, 3)}, {"Window frame", box(0, 0, 1.5, 1.2, 0.16, 1.2)},
        {"Mirror frame", box(3, 0, 1.5, 0.6, 0.03, 0.9)}, {"Mirror", box(3, -0.01, 1.5, 0.52, 0.02, 0.82)},
        {"Bar left", box(6, 0, 1, 0.06, 0.07, 1.3)}, {"Bar bottom", box(6.55, 0, 0.4, 1.16, 0.07, 0.06)}}}});
    CHECK(count_issues(p, "intersecting") == 0 && count_issues(p, "buried") == 0);

    test::context = "first scene: real collisions are still told";
    CommandProcessor q;
    run(q, "apply_scene", {{"capture", false}, {"objects", {
        {"Stool", box(0, 0, 0.25, 0.4, 0.4, 0.5)}, {"Chest", box(0, 0.2, 0.4, 0.8, 0.5, 0.8)},
        {"Book", box(3.0, 0, 1.0, 0.03, 0.2, 0.25)}, {"Box", box(3.12, 0, 1.0, 0.25, 0.3, 0.3)},
        {"Twin", box(6, 0, 0.5, 1, 1, 1)}, {"Other twin", box(6.5, 0, 0.5, 1, 1, 1)}}}});
    CHECK(count_issues(q, "buried") == 1);  // the stool in the chest
    CHECK(count_issues(q, "intersecting") == 2);  // it too, and the book in the box
    CHECK(count_issues(q, "coplanar_faces") == 1);  // the twins
}

void test_pierced_vase() {
    test::context = "first scene: a stem through the side of its vase";
    CommandProcessor p;
    const auto stem = [](double lean) { return json{{"make", {{"tube", {{0, 0, 0.02}, {0.5 * lean, 0, 0.2}, {lean, 0, 0.4}}}, {"radius", 0.003}}}, {"parent", "Vase"}}; };
    run(p, "apply_scene", {{"capture", false}, {"objects", {
        {"Vase", {{"make", {{"lathe", {{0, 0}, {0.05, 0}, {0.07, 0.1}, {0.03, 0.22}, {0.026, 0.22}, {0.065, 0.1}, {0.045, 0.008}, {0, 0.008}}}}}, {"location", {0, 0, 0.8}}}},
        {"Straight", stem(0.0)}, {"Leaning", stem(0.03)}, {"Through", stem(0.3)},
        {"Cup", {{"make", {{"lathe", {{0, 0}, {0.03, 0}, {0.04, 0.08}, {0.036, 0.08}, {0.027, 0.005}, {0, 0.005}}}}}, {"location", {1, 0, 0}}}},
        {"Handle", {{"make", {{"tube", {{0.035, 0, 0.065}, {0.065, 0, 0.05}, {0.034, 0, 0.02}}}, {"radius", 0.004}}}, {"parent", "Cup"}}},
        {"Spoon", {{"make", {{"tube", {{-0.01, 0, 0.012}, {0.02, 0, 0.07}, {0.05, 0, 0.13}}}, {"radius", 0.002}}}, {"parent", "Cup"}}}}}});
    std::string told;
    int pierced = 0;
    for (const ops::SceneIssue& issue : ops::check_scene(p.scene()).issues) {
        if (issue.kind != "pierces") continue;
        ++pierced;
        told = issue.message;
        std::printf("  %s\n", told.c_str());
    }
    CHECK(pierced == 1 && told.find("'Through' goes through the side of 'Vase'") != std::string::npos);
}

void test_order_and_groups() {
    test::context = "first scene: what shows first is told first, alike things once";
    CommandProcessor p;
    json objects = {{"Post", box(0, 0, 0.5, 1, 1, 1)}, {"Post too", box(0.5, 0.1, 0.5, 1, 1.1, 1)}, {"Table", box(5, 0, 0.35, 2, 1, 0.7)}};
    for (int i = 1; i <= 4; ++i) objects["Plate " + std::to_string(i)] = box(4.2 + 0.4 * i, 0, 0.73, 0.2, 0.2, 0.02);
    run(p, "apply_scene", {{"capture", false}, {"objects", objects}});
    const json issues = run(p, "check_scene", json::object()).data["issues"];
    CHECK(!issues.empty() && issues[0]["kind"] == "floating" && issues[0].value("times", 1) == 4);
}

// A window pane keeps next to nothing of the sun from what is behind it; a tree does.
void test_sun_through_glass() {
    test::context = "first scene: the sun comes in through window glass";
    const auto light = [](const json& between) {
        CommandProcessor p;
        json objects = {{"Floor", {{"make", {{"shape", "box"}, {"dimensions", {1, 1, 0.1}}}}, {"location", {0, 0, -0.05}}, {"material", {{"color", "#808080"}, {"roughness", 1}}}}}};
        if (!between.is_null()) objects["Between"] = between;
        run(p, "apply_scene", {{"capture", false}, {"objects", objects}});
        run(p, "set_environment", {{"sun_direction", {0, 1, 0.5}}, {"sun_strength", 5}, {"ambient", 0}});
        run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -0.01, 1.2}}, {"look_at", {0, 0, 0}}, {"lens", 100}, {"active", true}});
        render::RenderSettings s;
        s.width = s.height = 32;
        s.samples = 16;
        s.denoise = false;
        double sum = 0.0;
        for (const std::uint8_t v : render::render(p.scene(), s).rgb) sum += v;
        return sum / (32.0 * 32.0 * 3.0);
    };
    json pane = box(0, 1.0, 0.6, 3, 0.008, 1.2), board = pane;
    pane["material"] = "glass";
    const double open = light(nullptr), glazed = light(pane), shut = light(board);
    std::printf("  a floor in the sun: %.1f levels, behind glass %.1f, behind a board %.1f\n", open, glazed, shut);
    CHECK(open > 60.0 && glazed > 0.97 * open && shut < 0.1 * open);
}

void test_bush_and_grass() {
    test::context = "first scene: a bush has leaves, a lawn blades";
    CommandProcessor p;
    run(p, "create_tree", {{"style", "bush"}, {"name", "Bush"}});
    const Mesh& bush = *p.scene().find_by_name("Bush")->shown_mesh();
    CHECK(bush.validate().empty() && bush.triangle_count() > 20000 && bush.triangle_count() < 100000);
    // Its leaves do not hide what is stuck in it from the scene check: a lantern deep in it is told, a bird near its top is seen.
    CommandProcessor s;
    run(s, "apply_scene", {{"capture", false}, {"objects", {{"Shrub", {{"make", {{"tree", "bush"}, {"height", 1}}}}}, {"Crate", box(0.3, 0, 0.3, 0.6, 0.6, 0.6)}, {"Lantern", box(0, 0, 0.3, 0.1, 0.1, 0.1)}, {"Bird", box(0, 0, 0.8, 0.1, 0.1, 0.1)}}}});
    CHECK(count_issues(s, "hidden_inside") == 1 && count_issues(s, "buried") + count_issues(s, "intersecting") >= 1);
    // Leaves are closed, so it prints: every edge has a triangle on both sides, running opposite ways.
    // By place, not by number: a leaf's upper and lower side have corners of their own, for their normals.
    using Place = std::array<float, 3>;
    const auto place = [&](std::size_t i) {
        const glm::vec3& at = bush.positions[bush.indices[i]];
        return Place{at.x, at.y, at.z};
    };
    std::map<std::pair<Place, Place>, int> edges;
    const std::size_t leaves = bush.indices.size() - 3 * 8000;  // the last thousand leaves
    for (std::size_t i = leaves; i < bush.indices.size(); i += 3) {
        for (std::size_t k = 0; k < 3; ++k) ++edges[{place(i + k), place(i + (k + 1) % 3)}];
    }
    bool closed = true;
    for (const auto& [edge, count] : edges) closed = closed && count == 1 && edges.contains({edge.second, edge.first});
    CHECK(closed);
    // A lawn takes another color like any preset, its blades with it, and is saved as grass.
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"size", 20}, {"material", "grass"}});
    const Material green = p.scene().find_by_name("Lawn")->material;
    run(p, "set_material", {{"names", {"Lawn"}}, {"material", "grass"}, {"color", "#b0a050"}});
    const Material dry = p.scene().find_by_name("Lawn")->material;
    CHECK(green.pattern == Pattern::Grass && dry.pattern == Pattern::Grass && dry.base_color.r > green.base_color.r && dry.pattern_color.r > green.pattern_color.r);
    CHECK(io::load_scene(io::save_scene(p.scene(), "test")).scene.find_by_name("Lawn")->material.pattern == Pattern::Grass);
}

}  // namespace

void run_first_scene_tests() {
    test_grain();
    test_wood_words();
    test_tinted_presets();
    test_tube_places();
    test_fitted();
    test_pierced_vase();
    test_order_and_groups();
    test_sun_through_glass();
    test_bush_and_grass();
}
