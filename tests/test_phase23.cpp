// Phase 23 (test drive 6): scatter_objects keeps copies off a road that follows hilly ground,
// check_scene finds objects left hanging above what they belong on, and place_on says what it
// left behind.

#include <cmath>
#include <cstdio>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/scene_check.hpp"
#include "shapeword/ops/scene_query.hpp"

using namespace shapeword;

namespace {

std::string issue_text(const Scene& scene, const std::string& first_object) {
    for (const ops::SceneIssue& issue : ops::check_scene(scene).issues) {
        const Object* object = issue.objects.empty() ? nullptr : scene.find(issue.objects.front());
        if (object && object->name == first_object) return issue.kind + ": " + issue.message;
    }
    return {};
}

void test_scatter_off_conformed_road() {
    test::context = "scatter off a conformed road";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 40}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ground"}, {"type", "subdivision"}, {"levels", 5}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ground"}, {"type", "displace"}, {"strength", 1.2}, {"size", 8}, {"seed", 3}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Road"}, {"dimensions", {3, 36, 0.05}}, {"location", {0, 0, 2}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Road"}, {"type", "subdivision"}, {"levels", 4}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Road"}, {"type", "conform"}, {"object", "Ground"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cone"}, {"name", "Pine"}, {"radius", 1}, {"depth", 4}, {"location", {0, 0, 2}}}).ok);
    const CommandResult r = p.execute("scatter_objects", {{"source", "Pine"}, {"target", "Ground"}, {"count", 120}, {"min_distance", 1.5},
                                                          {"avoid_objects", {"Road"}}, {"hide_source", true}});
    CHECK(r.ok && r.data["placed"].get<int>() > 40);
    // No copy reaches over the road, give or take the 2% the test allows.
    const Bounds road = p.scene().world_bounds(*p.scene().find_by_name("Road"));
    int over = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Pine.", 0) != 0) continue;
        const Bounds b = p.scene().world_bounds(o);
        const float margin = b.size().x * 0.03f;
        // Away from the road's rounded ends (subdivision rounds the box), within its sides.
        const bool beside_road_end = b.min.y > road.max.y - 3.0f || b.max.y < road.min.y + 3.0f;
        if (!beside_road_end && b.min.x + margin < road.max.x && b.max.x - margin > road.min.x) {
            ++over;
            std::fprintf(stderr, "  %s x %.2f..%.2f y %.2f..%.2f\n", o.name.c_str(), b.min.x, b.max.x, b.min.y, b.max.y);
        }
    }
    CHECK(over == 0);
    if (over != 0) std::fprintf(stderr, "  %d copies over the road\n", over);
}

// The test drive's village: round trees on gentle hills beside a road laid over them.
void test_trees_off_village_road() {
    test::context = "trees off the village road";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 60}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ground"}, {"type", "subdivision"}, {"levels", 5}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ground"}, {"type", "displace"}, {"strength", 0.8}, {"size", 10}, {"seed", 5}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Road"}, {"dimensions", {3, 50, 0.05}}, {"location", {0, 0, 1.5}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Road"}, {"type", "subdivision"}, {"levels", 4}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Road"}, {"type", "conform"}, {"object", "Ground"}}).ok);
    CHECK(p.execute("create_tree", {{"style", "round"}, {"name", "Oak"}, {"seed", 2}}).ok);
    CHECK(p.execute("scatter_objects", {{"source", "Oak"}, {"target", "Ground"}, {"count", 30}, {"min_distance", 4},
                                        {"avoid_objects", {"Road"}}, {"hide_source", true}}).ok);
    const ops::SceneGeometry road(p.scene(), [](const Object& o) { return o.name == "Road"; });
    int over = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Oak.", 0) != 0 || o.name.find(' ') != std::string::npos) continue;
        Bounds b;
        for (const ObjectId id : ops::with_descendants(p.scene(), o.id)) b.expand(p.scene().world_bounds(*p.scene().find(id)));
        const glm::vec3 inset = b.size() * 0.05f;
        for (int i = 0; i < 9; ++i) {
            const glm::vec3 from(b.min.x + inset.x + (b.size().x - 2.0f * inset.x) * static_cast<float>(i % 3) / 2.0f,
                                 b.min.y + inset.y + (b.size().y - 2.0f * inset.y) * static_cast<float>(i / 3) / 2.0f, b.max.z);
            if (road.cast(from, glm::vec3(0, 0, -1), b.size().z + 5.0f)) {
                ++over;
                std::fprintf(stderr, "  %s reaches over the road\n", o.name.c_str());
                break;
            }
        }
    }
    CHECK(over == 0);
}

void test_left_hanging() {
    test::context = "left hanging";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 30}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "House"}, {"dimensions", {5, 4, 3}}, {"location", {0, 0, 1.5}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Roof"}, {"dimensions", {5.4, 4.6, 0.3}}, {"location", {0, 0, 4.4}}}).ok);
    const std::string roof = issue_text(p.scene(), "Roof");
    CHECK(roof.find("floating") == 0 && roof.find("hangs") != std::string::npos && roof.find("set_parent it to 'House'") != std::string::npos);

    // A crate put too high over a big floor: just move it down, no parent to suggest.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.6, 0.6, 0.6}}, {"location", {8, 8, 0.8}}}).ok);
    const std::string crate = issue_text(p.scene(), "Crate");
    CHECK(crate.find("hangs") != std::string::npos && crate.find("set_parent") == std::string::npos);

    // What may hang: a glowing pendant, a small thing high over a table, anything animated.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {1.6, 0.9, 0.75}}, {"location", {-8, 8, 0.375}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Pendant"}, {"radius", 0.25}, {"location", {-8, 8, 1.6}},
                                         {"emission", "#ffffff"}, {"emission_strength", 8}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Fly"}, {"radius", 0.02}, {"location", {-7.6, 8, 1.2}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Ball"}, {"dimensions", {0.4, 0.4, 0.4}}, {"location", {8, -8, 1}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Ball"}, {"time", 0}, {"location", {8, -8, 1}}}).ok);
    CHECK(issue_text(p.scene(), "Pendant").empty());
    CHECK(issue_text(p.scene(), "Fly").empty());
    CHECK(issue_text(p.scene(), "Ball").empty());

    // Set down, the roof is fine.
    CHECK(p.execute("place_on", {{"names", {"Roof"}}}).ok);
    CHECK(issue_text(p.scene(), "Roof").empty());
}

void test_place_on_left_behind() {
    test::context = "place_on left behind";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {1.6, 0.9, 0.75}}, {"location", {0, 0, 0.875}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Plate"}, {"dimensions", {0.25, 0.25, 0.02}}, {"location", {0, 0, 1.26}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Chair"}, {"dimensions", {0.45, 0.45, 0.9}}, {"location", {0, -0.68, 0.95}}}).ok);
    const CommandResult r = p.execute("place_on", {{"names", {"Table"}}});
    CHECK(r.ok && r.data.contains("warnings"));
    const std::string text = r.data.contains("warnings") ? r.data["warnings"].dump() : "";
    CHECK(text.find("'Plate' rests on or is fixed to 'Table'") != std::string::npos);
    CHECK(text.find("'Chair'") == std::string::npos);

    // Parented first, it goes along and nothing is said.
    CommandProcessor q;
    CHECK(q.execute("create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {1.6, 0.9, 0.75}}, {"location", {0, 0, 0.875}}}).ok);
    CHECK(q.execute("create_primitive", {{"shape", "box"}, {"name", "Plate"}, {"dimensions", {0.25, 0.25, 0.02}}, {"location", {0, 0, 1.26}}}).ok);
    CHECK(q.execute("set_parent", {{"names", {"Plate"}}, {"parent", "Table"}}).ok);
    const CommandResult s = q.execute("place_on", {{"names", {"Table"}}});
    CHECK(s.ok && !s.data.contains("warnings"));
    CHECK(std::abs(q.scene().world_bounds(*q.scene().find_by_name("Plate")).min.z - 0.75f) < 0.002f);
}

}  // namespace

void run_phase23_tests() {
    test_scatter_off_conformed_road();
    test_trees_off_village_road();
    test_left_hanging();
    test_place_on_left_behind();
}
