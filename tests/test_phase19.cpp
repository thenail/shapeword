// Phase 19: generators for trees, rocks, furniture and a seamless studio backdrop.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/generators.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/scene_check.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

// World bounds of an object and everything under it.
Bounds family_bounds(const Scene& scene, const Object& root) {
    Bounds all;
    for (const Object& o : scene.objects()) {
        if (o.id != root.id && o.parent != root.id) continue;
        const Bounds b = scene.world_bounds(o);
        if (b.empty) continue;
        if (all.empty) {
            all = b;
        } else {
            all.min = glm::min(all.min, b.min);
            all.max = glm::max(all.max, b.max);
        }
    }
    return all;
}

bool sound(const ops::Generated& g) {
    for (const ops::GeneratedPart& part : g.parts) {
        if (!part.mesh.validate().empty() || !ops::is_closed(part.mesh)) {
            std::fprintf(stderr, "  part '%s' (%s): %s, closed %d\n", part.suffix.c_str(), part.kind.c_str(),
                         part.mesh.validate().c_str(), ops::is_closed(part.mesh) ? 1 : 0);
            return false;
        }
    }
    return true;
}

void test_trees() {
    test::context = "create_tree";
    for (const ops::TreeStyle style : {ops::TreeStyle::Round, ops::TreeStyle::Pine, ops::TreeStyle::LowPoly, ops::TreeStyle::Bush,
                                      ops::TreeStyle::Houseplant}) {
        ops::TreeOptions options;
        options.style = style;
        options.height = 3.0f;
        const ops::Generated tree = ops::make_tree(options);
        CHECK(sound(tree));
        CHECK(tree.parts.size() == (style == ops::TreeStyle::Bush ? 1u : style == ops::TreeStyle::Houseplant ? 4u : 2u));
        // Leaves and needles, but few enough that a forest of copies still opens and renders quickly.
        std::size_t triangles = 0;
        for (const ops::GeneratedPart& p : tree.parts) triangles += p.mesh.triangle_count();
        CHECK(style == ops::TreeStyle::LowPoly || triangles > 2000);
        CHECK(triangles < (style == ops::TreeStyle::Houseplant ? 60000u : 100000u));
        Bounds all = tree.parts[0].mesh.bounds();
        for (const ops::GeneratedPart& p : tree.parts) all.max = glm::max(all.max, p.mesh.bounds().max);
        CHECK(test::approx(all.min.z, 0.0f, 1e-3f) && test::approx(all.max.z, 3.0f, 1e-3f));
        CHECK(tree.parts.back().material.flat_shading == (style == ops::TreeStyle::LowPoly));
    }
    // A tall pine stands on a bare trunk, a young one is green to the ground; and its needles stay small.
    for (const auto& [height, bare, asked] : {std::tuple{3.0f, 0.12f, false}, std::tuple{12.0f, 0.36f, false}, std::tuple{10.0f, 0.5f, true}}) {
        ops::TreeOptions options;
        options.style = ops::TreeStyle::Pine;
        options.height = height;
        if (asked) options.bare_trunk = bare;
        const ops::Generated tree = ops::make_tree(options);
        CHECK(sound(tree));
        const Mesh& green = tree.parts[1].mesh;
        std::printf("  pine of %.0f m: green from %.2f m, %zu triangles\n", height, green.bounds().min.z, green.triangle_count());
        CHECK(green.bounds().min.z > (bare - 0.1f) * height && green.bounds().min.z < (bare + 0.03f) * height);
        CHECK(green.triangle_count() < 260000);
    }
    // The seed decides the shape.
    ops::TreeOptions a, b;
    b.seed = 2;
    CHECK(ops::make_tree(a).parts[1].mesh.positions == ops::make_tree(a).parts[1].mesh.positions);
    CHECK(ops::make_tree(a).parts[1].mesh.positions != ops::make_tree(b).parts[1].mesh.positions);

    // Through the command: the crown hangs from the trunk, and both stand where asked.
    CommandProcessor p;
    const CommandResult r = p.execute("create_tree", {{"name", "Oak"}, {"location", {2, 1, 0}}, {"height", 5}, {"leaf_color", "#88aa44"}});
    CHECK(r.ok && r.data["parts"] == json::array({"Oak crown"}));
    const Object* oak = p.scene().find_by_name("Oak");
    const Object* crown = p.scene().find_by_name("Oak crown");
    CHECK(oak && crown && crown->parent == oak->id);
    const Bounds b5 = family_bounds(p.scene(), *oak);
    CHECK(test::approx(b5.min.z, 0.0f, 1e-3f) && test::approx(b5.max.z, 5.0f, 1e-3f));
    CHECK(std::abs((b5.min.x + b5.max.x) * 0.5f - 2.0f) < 0.5f);
    CHECK(!p.execute("create_tree", {{"style", "palm"}}).ok);
    CHECK(!p.execute("create_tree", {{"style", "round"}, {"pot_color", "#ffffff"}}).ok);
    // A houseplant is its pot; what grows in it hangs from the pot.
    const CommandResult plant = p.execute("create_tree", {{"style", "houseplant"}, {"height", 0.8}, {"pot_color", "#ffffff"}, {"location", {-3, 0, 0}}});
    CHECK(plant.ok && plant.data["parts"] == json::array({"Houseplant soil", "Houseplant stems", "Houseplant crown"}));
    const Object* pot = p.scene().find_by_name("Houseplant");
    CHECK(pot && test::approx(pot->material.base_color, glm::vec3(1.0f)));
    // Leaves have gaps between them: seen from the side, light comes through a round tree's crown.
    const ops::Generated open = ops::make_tree(a);
    const Mesh& leaves = open.parts[1].mesh;
    std::vector<glm::vec3> corners;
    for (const std::uint32_t i : leaves.indices) corners.push_back(leaves.positions[i]);
    const ops::Bvh bvh(std::move(corners));
    const Bounds crown_box = leaves.bounds();
    int through = 0, met = 0;
    for (int i = 0; i < 40; ++i) {
        for (int k = 0; k < 40; ++k) {
            // Over the middle half of the crown, where a solid ball would let nothing through.
            const glm::vec3 share(0.0f, 0.25f + 0.5f * (static_cast<float>(i) + 0.5f) / 40.0f, 0.25f + 0.5f * (static_cast<float>(k) + 0.5f) / 40.0f);
            glm::vec3 from = crown_box.min + share * crown_box.size();
            from.x = crown_box.min.x - 1.0f;
            ops::Ray ray;
            ray.origin = from;
            ray.direction = glm::vec3(1.0f, 0.0f, 0.0f);
            ray.t_max = 100.0f;
            ++(bvh.occluded(ray) ? met : through);
        }
    }
    std::printf("    a round tree: light comes through %.0f%% of the middle of its crown\n", 100.0 * through / (through + met));
    CHECK(through > 16 && met > 1100);  // over 1%, and still mostly leaves
    CHECK(!p.execute("create_tree", {{"height", -1}}).ok);

    // Scattered whole: every copy brings its crown.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"size", 20}}).ok);
    CHECK(p.execute("create_tree", {{"name", "Pine"}, {"style", "pine"}, {"location", {0, 0, 30}}}).ok);
    const CommandResult s = p.execute("scatter_objects", {{"source", "Pine"}, {"target", "Lawn"}, {"count", 10}, {"hide_source", true}});
    CHECK(s.ok && s.data["placed"] == 10);
    int crowns = 0;
    for (const Object& o : p.scene().objects()) crowns += o.kind == "tree crown" ? 1 : 0;
    CHECK(crowns == 12);  // Oak's, the source Pine's and ten copies
}

void test_rocks() {
    test::context = "create_rock";
    for (const bool faceted : {false, true}) {
        ops::RockOptions options;
        options.size = 0.8f;
        options.faceted = faceted;
        options.seed = 4;
        const ops::Generated rock = ops::make_rock(options);
        CHECK(sound(rock));
        const Bounds b = rock.parts[0].mesh.bounds();
        CHECK(test::approx(std::max(b.max.x - b.min.x, b.max.y - b.min.y), 0.8f, 1e-3f));
        CHECK(test::approx(b.min.z, 0.0f, 1e-4f) && b.max.z > 0.15f && b.max.z < 0.8f);
        // It goes on into the ground: about as wide there as anywhere, not a ball that touches it.
        if (!faceted) {
            Bounds foot;
            for (const glm::vec3& p : rock.parts[0].mesh.positions) {
                if (p.z < 0.02f) foot.expand(p);
            }
            CHECK(foot.size().x > 0.85f * b.size().x && foot.size().y > 0.85f * b.size().y);
            CHECK(rock.parts[0].mesh.triangle_count() < 15000);
        }
        CHECK(rock.parts[0].material.flat_shading == faceted);
    }
    CommandProcessor p;
    CHECK(p.execute("create_rock", {{"size", 2}, {"location", {0, 0, 0}}}).ok);
    CHECK(!p.execute("create_rock", {{"size", 0}}).ok);
    CHECK(!p.execute("create_rock", {{"faceted", "yes"}}).ok);
}

void test_furniture() {
    test::context = "create_furniture";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 30}}).ok);
    const char* kinds[] = {"table", "chair", "stool", "bench", "bookcase", "sofa", "table_lamp", "floor_lamp"};
    float x = -12.0f;
    for (std::size_t k = 0; k < std::size(kinds); ++k) {
        const char* kind = kinds[k];
        const CommandResult r = p.execute("create_furniture", {{"kind", kind}, {"location", {x, 0, 0}}});
        CHECK(r.ok);
        if (!r.ok) continue;
        const Object& root = *p.scene().find_by_name(r.data["created"]["name"].get<std::string>());
        const Bounds b = family_bounds(p.scene(), root);
        ops::FurnitureOptions options;
        static const ops::FurnitureKind kKinds[] = {ops::FurnitureKind::Table, ops::FurnitureKind::Chair, ops::FurnitureKind::Stool,
                                                    ops::FurnitureKind::Bench, ops::FurnitureKind::Bookcase, ops::FurnitureKind::Sofa,
                                                    ops::FurnitureKind::TableLamp, ops::FurnitureKind::FloorLamp};
        options.kind = kKinds[k];
        const glm::vec3 size = ops::default_dimensions(options.kind);
        CHECK(sound(ops::make_furniture(options)));
        // Stands on the floor, as tall as asked, and no wider or deeper.
        const bool fits = test::approx(b.min.z, 0.0f, 1e-3f) && test::approx(b.max.z, size.z, 0.01f) &&
                          b.max.x - b.min.x <= size.x + 0.01f && b.max.y - b.min.y <= size.y + 0.01f &&
                          b.max.x - b.min.x > 0.6f * size.x;
        CHECK(fits);
        if (!fits) std::fprintf(stderr, "  %s: %.3f..%.3f x %.3f..%.3f y %.3f..%.3f z\n", kind, b.min.x, b.max.x, b.min.y, b.max.y, b.min.z, b.max.z);
        x += 3.0f;
    }
    // Lamps come with a light under a glowing shade, and none of it alarms the scene check.
    const Object* light = p.scene().find_by_name("Floor lamp light");
    const Object* shade = p.scene().find_by_name("Floor lamp shade");
    CHECK(light && light->type == ObjectType::Light && shade && shade->material.emits());
    const ops::SceneCheck check = ops::check_scene(p.scene());
    for (const ops::SceneIssue& issue : check.issues) std::fprintf(stderr, "  unexpected: %s\n", issue.message.c_str());
    CHECK(check.issues.empty());

    // Sizes, colors and no light.
    const CommandResult t = p.execute("create_furniture", {{"kind", "table_lamp"}, {"name", "Dark"}, {"light", false}, {"accent_color", "#203040"}});
    CHECK(t.ok && !p.scene().find_by_name("Dark light") && !p.scene().find_by_name("Dark shade")->material.emits());
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Long"}, {"dimensions", {3, 1, 0.74}}, {"location", {0, 5, 0}}}).ok);
    const Bounds long_table = family_bounds(p.scene(), *p.scene().find_by_name("Long"));
    CHECK(test::approx(long_table.max.x - long_table.min.x, 3.0f, 0.01f));
    CHECK(!p.execute("create_furniture", {{"kind", "piano"}}).ok);
    CHECK(!p.execute("create_furniture", {{"kind", "table"}, {"dimensions", {0, 1, 1}}}).ok);
}

void test_backdrop() {
    test::context = "create_backdrop";
    ops::BackdropOptions options;
    const ops::Generated g = ops::make_backdrop(options);
    CHECK(sound(g));
    const Bounds b = g.parts[0].mesh.bounds();
    CHECK(test::approx(b.max.z, 2.5f, 1e-3f) && test::approx(b.max.x - b.min.x, 4.0f, 1e-3f));
    // The 2 cm thickness lies below the floor and behind the wall.
    CHECK(test::approx(b.min.y, -1.5f, 1e-3f) && test::approx(b.max.y, 1.52f, 1e-3f) && test::approx(b.min.z, -0.02f, 1e-3f));

    CommandProcessor p;
    CHECK(p.execute("create_backdrop", {{"width", 3}, {"location", {0, 0, 0}}}).ok);
    // The floor's top is at z = 0, and the wall stands at the back.
    CommandResult down = p.execute("raycast", {{"origin", {0, -0.5, 1}}, {"ground", false}});
    CHECK(down.ok && down.data["hit"] == true && down.data["object"] == "Backdrop" && test::approx(down.data["point"][2].get<float>(), 0.0f, 1e-3f));
    CommandResult back = p.execute("raycast", {{"origin", {0, 0, 2}}, {"direction", {0, 1, 0}}});
    CHECK(back.ok && back.data["hit"] == true && test::approx(back.data["point"][1].get<float>(), 1.5f, 1e-3f));
    // Objects put on it rest on it.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.2}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("place_on", {{"names", {"Box"}}}).ok);
    CHECK(test::approx(p.scene().world_bounds(*p.scene().find_by_name("Box")).min.z, 0.0f, 1e-3f));
    CHECK(!p.execute("create_backdrop", {{"radius", 5}}).ok);
}

}  // namespace

void run_phase19_tests() {
    test_trees();
    test_rocks();
    test_furniture();
    test_backdrop();
}
