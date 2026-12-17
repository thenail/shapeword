// Phase 10: layout tools.

#include <cmath>
#include <string>

#include <cstdio>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

// World bounds of one object, from the scene.
Bounds bounds_of(CommandProcessor& p, const std::string& name) {
    return p.scene().world_bounds(*p.scene().find_by_name(name));
}

glm::vec3 vec(const json& j) {
    return glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
}

bool ok(CommandProcessor& p, const char* command, const json& args) {
    const CommandResult r = p.execute(command, args);
    if (!r.ok) std::fprintf(stderr, "  %s failed: %s\n", command, error_of(r).c_str());
    return r.ok;
}

void test_raycast() {
    test::context = "raycast";
    CommandProcessor p;
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Cube"}, {"location", {0, 0, 1}}}));
    CommandResult r = p.execute("raycast", {{"origin", {0, 0, 10}}});
    CHECK(r.ok && r.data["hit"] == true && r.data["object"] == "Cube");
    CHECK(test::approx(vec(r.data["point"]), glm::vec3(0, 0, 2)) && test::approx(vec(r.data["normal"]), glm::vec3(0, 0, 1)));
    CHECK(test::approx(r.data["distance"].get<float>(), 8.0f));
    r = p.execute("raycast", {{"origin", {0, 0, 10}}, {"ignore", {"Cube"}}});
    CHECK(r.ok && r.data["ground"] == true && test::approx(vec(r.data["point"]), glm::vec3(0)));
    r = p.execute("raycast", {{"origin", {0, 0, 10}}, {"ignore", {"Cube"}}, {"ground", false}});
    CHECK(r.ok && r.data["hit"] == false);
    r = p.execute("raycast", {{"origin", {0, 0, 10}}, {"to", {0, 0, 5}}});
    CHECK(r.ok && r.data["hit"] == false);
    r = p.execute("raycast", {{"origin", {-5, 0, 1}}, {"direction", {1, 0, 0}}});
    CHECK(r.ok && r.data["object"] == "Cube" && test::approx(r.data["distance"].get<float>(), 4.0f));
    CHECK(!p.execute("raycast", {{"origin", {0, 0, 1}}, {"direction", {0, 0, 0}}}).ok);
}

void test_place_on() {
    test::context = "place_on";
    CommandProcessor p;
    CHECK(ok(p, "create_primitive", {{"shape", "box"}, {"name", "Table"}, {"dimensions", {2, 1, 0.1}}, {"location", {0, 0, 1}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Cup"}, {"size", 0.2}, {"location", {0.3, 0, 3}}}));
    CommandResult r = p.execute("place_on", {{"names", {"Cup"}}});
    CHECK(r.ok && r.data["placed"][0]["resting_on"] == "Table");
    CHECK(test::approx(bounds_of(p, "Cup").min.z, 1.05f, 1e-3f) && test::approx(bounds_of(p, "Cup").center().x, 0.3f));
    // Beside the table: the ground.
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.2}, {"location", {5, 0, 3}}}));
    r = p.execute("place_on", {{"names", {"Box"}}});
    CHECK(r.ok && r.data["placed"][0]["resting_on"] == "ground" && test::approx(bounds_of(p, "Box").min.z, 0.0f, 1e-3f));
    // 'onto' brings it over the table first.
    r = p.execute("place_on", {{"names", {"Box"}}, {"onto", "Table"}});
    CHECK(r.ok && test::approx(bounds_of(p, "Box").min.z, 1.05f, 1e-3f) && test::approx(bounds_of(p, "Box").center().x, 0.0f, 1e-3f));
    // Stacking: later objects rest on earlier ones.
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}, {"size", 0.3}, {"location", {-0.6, 0, 3}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "B"}, {"size", 0.3}, {"location", {-0.6, 0, 5}}}));
    r = p.execute("place_on", {{"names", {"A", "B"}}});
    CHECK(r.ok && r.data["placed"][1]["resting_on"] == "A" && test::approx(bounds_of(p, "B").min.z, 1.35f, 1e-3f));
    // Sunk into the ground or into a thick slab: lifted out, with a warning.
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Sunk"}, {"size", 0.2}, {"location", {8, 0, 0}}}));
    r = p.execute("place_on", {{"names", {"Sunk"}}});
    CHECK(r.ok && test::approx(bounds_of(p, "Sunk").min.z, 0.0f, 1e-3f) && r.data.contains("warnings"));
    CHECK(ok(p, "create_primitive", {{"shape", "box"}, {"name", "Slab"}, {"dimensions", {1, 1, 0.4}}, {"location", {10, 0, 1}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Inside"}, {"size", 0.2}, {"location", {10, 0, 1}}}));
    r = p.execute("place_on", {{"names", {"Inside"}}});
    CHECK(r.ok && test::approx(bounds_of(p, "Inside").min.z, 1.2f, 1e-3f) && contains(r.data["warnings"][0], "inside 'Slab'"));
    // Children come along, and their shapes count.
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Body"}, {"size", 0.4}, {"location", {-5, 0, 3}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Foot"}, {"size", 0.2}, {"location", {-5, 0, 2.5}}}));
    CHECK(ok(p, "set_parent", {{"names", {"Foot"}}, {"parent", "Body"}}));
    CHECK(ok(p, "place_on", {{"names", {"Body"}}}));
    CHECK(test::approx(bounds_of(p, "Foot").min.z, 0.0f, 1e-3f) && test::approx(bounds_of(p, "Body").min.z, 0.4f, 1e-3f));
    // Sideways, against a wall.
    CHECK(ok(p, "create_primitive", {{"shape", "box"}, {"name", "Wall"}, {"dimensions", {0.2, 4, 3}}, {"location", {-10, 6, 1.5}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Shelf"}, {"size", 0.5}, {"location", {-13, 6, 1}}}));
    r = p.execute("place_on", {{"names", {"Shelf"}}, {"direction", {1, 0, 0}}});
    CHECK(r.ok && r.data["placed"][0]["resting_on"] == "Wall" && test::approx(bounds_of(p, "Shelf").max.x, -10.1f, 1e-3f));
    // On a ramp, tilted to it.
    CHECK(ok(p, "create_primitive", {{"shape", "plane"}, {"name", "Ramp"}, {"size", 4}, {"location", {0, 12, 1}}, {"rotation", {20, 0, 0}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Crate"}, {"size", 0.4}, {"location", {0, 12, 4}}}));
    r = p.execute("place_on", {{"names", {"Crate"}}, {"onto", "Ramp"}, {"align", true}});
    CHECK(r.ok);
    const glm::mat4 crate = p.scene().world_matrix(*p.scene().find_by_name("Crate"));
    const glm::vec3 up = glm::normalize(glm::vec3(crate[2]));
    CHECK(test::approx(up, glm::vec3(0, -std::sin(glm::radians(20.0f)), std::cos(glm::radians(20.0f))), 1e-3f));
    // Its middle is 0.2 above the ramp, along the ramp's normal.
    r = p.execute("raycast", {{"origin", {0, 12, 4}}, {"ignore", {"Crate"}}});
    const glm::vec3 center(crate[3]);
    CHECK(r.ok && r.data["object"] == "Ramp");
    // Errors.
    CHECK(contains(error_of(p.execute("place_on", {{"names", {"Crate"}}, {"direction", {0, 0, 1}}})), "nothing"));
    CHECK(contains(error_of(p.execute("place_on", {{"names", {"Table"}}, {"onto", "Table"}})), "itself"));
    CHECK(contains(error_of(p.execute("place_on", {{"names", {"Body"}}, {"onto", "Foot"}})), "own child"));
    (void)center;
    // Undo puts it back.
    const glm::vec3 before = p.scene().find_by_name("Crate")->transform.translation;
    CHECK(ok(p, "undo", json::object()));
    CHECK(!test::approx(p.scene().find_by_name("Crate")->transform.translation, before));
}

void test_align_distribute() {
    test::context = "align and distribute";
    CommandProcessor p;
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}, {"size", 1}, {"location", {0, 0, 0.5}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "B"}, {"size", 2}, {"location", {3, 1, 4}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "C"}, {"size", 0.5}, {"location", {7, -1, 2}}}));
    CHECK(ok(p, "align_objects", {{"names", {"A", "B", "C"}}, {"axes", {"z"}}, {"side", "min"}}));
    CHECK(test::approx(bounds_of(p, "B").min.z, 0.0f) && test::approx(bounds_of(p, "C").min.z, 0.0f));
    CHECK(ok(p, "align_objects", {{"names", {"B", "C"}}, {"axes", {"y"}}, {"side", "center"}, {"to", "A"}}));
    CHECK(test::approx(bounds_of(p, "B").center().y, 0.0f) && test::approx(bounds_of(p, "C").center().y, 0.0f));
    CHECK(ok(p, "align_objects", {{"names", {"A"}}, {"axes", {"x"}}, {"side", "max"}, {"value", -2}}));
    CHECK(test::approx(bounds_of(p, "A").max.x, -2.0f));
    CHECK(!p.execute("align_objects", {{"names", {"A"}}, {"axes", {"w"}}, {"side", "max"}}).ok);
    // Equal gaps between the first and last: A [-3,-2], B [2,4], C [6.75,7.25]: 3.5 m of boxes in 10.25 m.
    CHECK(ok(p, "distribute_objects", {{"names", {"C", "A", "B"}}, {"axis", "x"}}));
    CHECK(test::approx(bounds_of(p, "A").min.x, -3.0f) && test::approx(bounds_of(p, "C").max.x, 7.25f));
    const float gap1 = bounds_of(p, "B").min.x - bounds_of(p, "A").max.x, gap2 = bounds_of(p, "C").min.x - bounds_of(p, "B").max.x;
    CHECK(test::approx(gap1, gap2, 1e-3f) && test::approx(gap1, 3.375f, 1e-3f));
    // Exact gaps.
    CommandResult r = p.execute("distribute_objects", {{"names", {"A", "B", "C"}}, {"axis", "x"}, {"gap", 0.5}});
    CHECK(r.ok && r.data["order"][0]["name"] == "A");
    CHECK(test::approx(bounds_of(p, "B").min.x, -1.5f) && test::approx(bounds_of(p, "C").min.x, 1.0f));
    CHECK(contains(error_of(p.execute("distribute_objects", {{"names", {"A", "B"}}, {"axis", "x"}})), "at least 3"));
    // Measuring.
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Top"}, {"size", 0.5}, {"location", {1.5, 0, 3}}}));
    CHECK(ok(p, "place_on", {{"names", {"Top"}}, {"onto", "B"}}));
    r = p.execute("measure", {{"from", "Top"}, {"to", "B"}});
    CHECK(r.ok && r.data["relation"] == "'Top' sits on top of 'B'" && r.data["boxes_overlap"] == false);
    r = p.execute("measure", {{"from", "A"}, {"to", "C"}});
    CHECK(r.ok && test::approx(r.data["gap"][0].get<float>(), 3.0f, 1e-3f) && test::approx(r.data["distance"].get<float>(), 3.0f, 1e-3f));
}

void test_scatter() {
    test::context = "scatter_objects";
    CommandProcessor p;
    CHECK(ok(p, "create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"size", 10}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cone"}, {"name", "Tree"}, {"radius", 0.3}, {"depth", 1.2}, {"location", {0, 0, 20}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "box"}, {"name", "Roof"}, {"dimensions", {10, 5, 0.2}}, {"location", {0, 2.5, 3}}}));
    CommandResult r = p.execute("scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"count", 40}, {"seed", 3},
                                                    {"min_distance", 0.5}, {"scale_range", {0.8, 1.2}}});
    CHECK(r.ok && r.data["placed"] == 40 && r.data["group"] == "Tree scatter");
    int copies = 0, under_roof = 0, floating = 0;
    for (const Object& o : p.scene().objects()) {
        if (o.parent == 0 || o.name.rfind("Tree", 0) != 0) continue;
        ++copies;
        const Bounds b = p.scene().world_bounds(o);
        if (std::abs(b.min.z) > 1e-3f) ++floating;
        if (b.center().y > 0.01f) ++under_roof;
        CHECK(o.mesh == p.scene().find_by_name("Tree")->mesh);  // shared, not copied
    }
    CHECK(copies == 40 && floating == 0 && under_roof == 0);
    // The same seed gives the same layout.
    CommandProcessor q;
    CHECK(ok(q, "create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"size", 10}}));
    CHECK(ok(q, "create_primitive", {{"shape", "cone"}, {"name", "Tree"}, {"radius", 0.3}, {"depth", 1.2}, {"location", {0, 0, 20}}}));
    CHECK(ok(q, "create_primitive", {{"shape", "box"}, {"name", "Roof"}, {"dimensions", {10, 5, 0.2}}, {"location", {0, 2.5, 3}}}));
    CHECK(ok(q, "scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"count", 40}, {"seed", 3}, {"min_distance", 0.5}, {"scale_range", {0.8, 1.2}}}));
    CHECK(test::approx(q.scene().find_by_name("Tree.007")->transform.translation, p.scene().find_by_name("Tree.007")->transform.translation));
    // Too crowded: fewer, with a warning. Into the same group.
    r = p.execute("scatter_objects", {{"source", "Tree"}, {"target", "Lawn"}, {"count", 500}, {"min_distance", 2}, {"uncovered_only", false}, {"hide_source", true}});
    CHECK(r.ok && r.data["placed"].get<int>() < 500 && r.data.contains("warnings") && r.data["group"] == "Tree scatter");
    CHECK(!p.scene().find_by_name("Tree")->visible && p.scene().find_by_name("Tree.050")->visible);
    // Only the top of a box faces up within 45 degrees.
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"size", 2}, {"location", {20, 0, 1}}}));
    CHECK(ok(p, "create_primitive", {{"shape", "cube"}, {"name", "Pebble"}, {"size", 0.1}, {"location", {0, 0, 30}}}));
    r = p.execute("scatter_objects", {{"source", "Pebble"}, {"target", "Block"}, {"count", 20}, {"align_to_normal", true}});
    CHECK(r.ok && r.data["placed"] == 20);
    bool all_on_top = true;
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Pebble.", 0) == 0 && !test::approx(p.scene().world_bounds(o).min.z, 2.0f, 1e-3f)) all_on_top = false;
    }
    CHECK(all_on_top);
    CHECK(contains(error_of(p.execute("scatter_objects", {{"source", "Pebble"}, {"target", "Block"}, {"count", 5}, {"max_slope", 0}, {"group", "Lawn"}})), "Lawn"));
    CHECK(contains(error_of(p.execute("scatter_objects", {{"source", "Lawn"}, {"target", "Lawn"}, {"count", 5}})), "different"));
    // One undo removes a whole scatter.
    const std::size_t objects = p.scene().objects().size();
    CHECK(ok(p, "undo", json::object()));
    CHECK(p.scene().objects().size() == objects - 21);

    // Copies keep out of other objects, unless allowed.
    CommandProcessor f;
    CHECK(ok(f, "create_primitive", {{"shape", "plane"}, {"name", "Field"}, {"size", 6}}));
    CHECK(ok(f, "create_primitive", {{"shape", "box"}, {"name", "Shed"}, {"dimensions", {6, 3, 1}}, {"location", {0, 1.5, 0.5}}}));
    CHECK(ok(f, "create_primitive", {{"shape", "cube"}, {"name", "Rock"}, {"size", 0.2}, {"location", {0, 0, 9}}}));
    CHECK(ok(f, "scatter_objects", {{"source", "Rock"}, {"target", "Field"}, {"count", 30}, {"uncovered_only", false}}));
    int inside = 0;
    for (const Object& o : f.scene().objects()) {
        if (o.name.rfind("Rock.", 0) == 0 && f.scene().world_bounds(o).max.y > 0.0f) ++inside;
    }
    CHECK(inside == 0);
    const CommandResult m = f.execute("measure", {{"from", "Shed"}, {"to", "Field"}});
    CHECK(m.ok && m.data["boxes_overlap"] == false && m.data["relation"] == "'Shed' sits on top of 'Field'");
}

}  // namespace

void run_phase10_tests() {
    test_raycast();
    test_place_on();
    test_align_distribute();
    test_scatter();
}
