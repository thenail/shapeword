// Phase 44: physics and layout improvements found by comparing with Blender. Falling objects
// collide as the hulls of their parts and pieces (a table stands over what is under it), each can
// have its own friction, bounce and weight and be thrown or spun; trees have boughs and rocks
// broken faces; scatter mixes several sources; check_scene finds objects that run into each other
// or would tip over; place_on align fits the surface under the whole footprint.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    std::fflush(stdout);
}

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    const CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    print_failure(r);
    return r;
}

glm::vec3 world_location(const CommandProcessor& p, const char* name) {
    return glm::vec3(p.scene().world_matrix(*p.scene().find_by_name(name))[3]);
}

// A table: a top with four legs attached, over a block that fits between the legs.
void table_over_block(CommandProcessor& p) {
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Top"}, {"dimensions", {2, 1, 0.1}}, {"location", {0, 0, 2}}});
    std::vector<std::string> legs;
    int n = 0;
    for (float x : {-0.9f, 0.9f}) {
        for (float y : {-0.4f, 0.4f}) {
            const std::string name = "Leg" + std::to_string(n++);
            run(p, "create_primitive", {{"shape", "box"}, {"name", name}, {"dimensions", {0.1, 0.1, 0.8}}, {"location", {x, y, 1.55}}});
            legs.push_back(name);
        }
    }
    run(p, "set_parent", {{"names", legs}, {"parent", "Top"}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Block"}, {"dimensions", {0.4, 0.4, 0.4}}, {"location", {0, 0, 0.2}}});
}

void test_compound() {
    test::context = "physics: compound";
    CommandProcessor p;
    table_over_block(p);
    run(p, "drop_objects", {{"names", {"Top"}}});
    const float compound = world_location(p, "Top").z;
    CommandProcessor q;
    table_over_block(q);
    run(q, "drop_objects", {{"names", {"Top"}}, {"compound", false}});
    const float hull = world_location(q, "Top").z;
    std::printf("  table top after the fall: on its legs %.3f m, as one outline %.3f m\n", compound, hull);
    CHECK(std::abs(compound - 0.85f) < 0.02f);
    CHECK(hull > 1.1f);
}

void test_friction_each() {
    test::context = "physics: friction per object";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Ramp"}, {"dimensions", {6, 3, 0.2}}, {"rotation", {0, -30, 0}}, {"location", {0, 0, 2}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Ice"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {0, -0.8, 2.6}}, {"rotation", {0, -30, 0}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Rubber"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {0, 0.8, 2.6}}, {"rotation", {0, -30, 0}}});
    const glm::vec3 ice = world_location(p, "Ice"), rubber = world_location(p, "Rubber");
    run(p, "drop_objects", {{"names", {"Ice", "Rubber"}}, {"time", 3}, {"each", {{"Ice", {{"friction", 0.05}}}, {"Rubber", {{"friction", 1.2}}}}}});
    const float slid_ice = glm::length(world_location(p, "Ice") - ice), slid_rubber = glm::length(world_location(p, "Rubber") - rubber);
    std::printf("  on a 30 degree ramp: ice moved %.2f m, rubber %.2f m\n", slid_ice, slid_rubber);
    CHECK(slid_ice > 1.0f && slid_rubber < 0.5f);  // the rubber only drops onto the ramp
}

void test_throw_and_spin() {
    test::context = "physics: thrown";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Held"}, {"scale", {0.1, 0.1, 0.1}}, {"location", {0, -1, 1}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "Thrown"}, {"scale", {0.1, 0.1, 0.1}}, {"location", {0, 1, 1}}});
    run(p, "drop_objects", {{"names", {"Held", "Thrown"}}, {"each", {{"Thrown", {{"velocity", {3, 0, 2}}, {"spin", {0, 0, 720}}}}}}});
    std::printf("  dropped lands at x %.2f, thrown at x %.2f\n", world_location(p, "Held").x, world_location(p, "Thrown").x);
    CHECK(std::abs(world_location(p, "Held").x) < 0.05f);
    CHECK(world_location(p, "Thrown").x > 1.5f);
    CHECK(!p.execute("drop_objects", {{"names", {"Held"}}, {"each", {{"Nobody", {{"friction", 1}}}}}}).ok);
    CHECK(!p.execute("drop_objects", {{"names", {"Held"}}, {"each", {{"Held", {{"weight", 1}}}}}}).ok);
}

void test_density() {
    test::context = "physics: density";
    // A heavy block lands on one end of a plank lying across a rail; a light one on the other end
    // at the same moment: the plank tips toward the heavy one.
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Rail"}, {"dimensions", {0.1, 1, 0.3}}, {"location", {0, 0, 0.15}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Plank"}, {"dimensions", {3, 0.4, 0.05}}, {"location", {0, 0, 0.33}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Iron"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {-1.3, 0, 0.6}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Cork"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {1.3, 0, 0.6}}});
    run(p, "drop_objects", {{"names", {"Plank", "Iron", "Cork"}}, {"each", {{"Iron", {{"density", 8}}}, {"Cork", {{"density", 0.2}}}}}});
    std::printf("  iron end at %.2f m, cork end at %.2f m\n", world_location(p, "Iron").z, world_location(p, "Cork").z);
    CHECK(world_location(p, "Iron").z < world_location(p, "Cork").z - 0.1f);
}

void test_generators() {
    test::context = "layout: boughs and broken rocks";
    CommandProcessor p;
    run(p, "create_tree", {{"name", "Oak"}, {"height", 4}});
    const Object& trunk = *p.scene().find_by_name("Oak");
    const Bounds b = trunk.shown_mesh()->bounds();
    std::printf("  trunk with boughs %.2f m across\n", b.size().x);
    CHECK(b.size().x > 0.6f);  // a bare trunk is about 0.25 m
    run(p, "create_rock", {{"name", "Rock"}, {"size", 1}});
    const Mesh& rock = *p.scene().find_by_name("Rock")->shown_mesh();
    CHECK(rock.bounds().min.z > -1e-4f);
}

void test_scatter_sources() {
    test::context = "layout: scatter several sources";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 20}});
    run(p, "create_primitive", {{"shape", "cube"}, {"name", "A"}, {"scale", {0.2, 0.2, 0.2}}, {"location", {30, 0, 0.2}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "B"}, {"scale", {0.2, 0.2, 0.2}}, {"location", {-30, 0, 0.2}}});
    const CommandResult r = run(p, "scatter_objects", {{"source", {"A", "B"}}, {"target", "Ground"}, {"count", 20}});
    CHECK(r.data.value("placed", 0) == 20);
    CHECK(r.data.at("by_source").value("A", 0) == 10 && r.data.at("by_source").value("B", 0) == 10);
    CHECK(r.data.value("group", "") == "A scatter");
}

bool has_issue(const CommandResult& r, const std::string& kind) {
    for (const json& issue : r.data.at("issues")) {
        if (issue.value("kind", "") == kind) return true;
    }
    return false;
}

void test_check_scene() {
    test::context = "layout: check intersecting and tipping";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Shelf"}, {"dimensions", {1, 0.3, 1}}, {"location", {0, 0, 0.5}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Book"}, {"dimensions", {0.6, 0.2, 0.3}}, {"location", {0.5, 0, 0.5}}});
    CHECK(has_issue(run(p, "check_scene", json::object()), "intersecting"));
    run(p, "set_transform", {{"name", "Book"}, {"location", {0.81, 0, 0.15}}});
    CHECK(!has_issue(run(p, "check_scene", json::object()), "intersecting"));
    // A plank stood on its edge at a slant tips; upright it does not.
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Plank"}, {"dimensions", {0.1, 0.4, 2}}, {"location", {4, 0, 1}}, {"rotation", {0, 25, 0}}});
    run(p, "place_on", {{"names", {"Plank"}}});
    CHECK(has_issue(run(p, "check_scene", json::object()), "tips_over"));
    run(p, "set_transform", {{"name", "Plank"}, {"rotation", {0, 0, 0}}});
    run(p, "place_on", {{"names", {"Plank"}}});
    CHECK(!has_issue(run(p, "check_scene", json::object()), "tips_over"));
}

void test_place_on_fit() {
    test::context = "layout: place_on fits the footprint";
    CommandProcessor p;
    // A 15 degree ramp with a bump in the middle: the crate follows the ramp, not the bump.
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Ramp"}, {"dimensions", {4, 4, 0.2}}, {"rotation", {15, 0, 0}}, {"location", {0, 0, 1}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Bump"}, {"scale", {0.15, 0.15, 0.15}}, {"location", {0, 0, 1.12}}});
    run(p, "set_parent", {{"names", {"Bump"}}, {"parent", "Ramp"}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {1.5, 1.5, 0.5}}, {"location", {0, 0, 3}}});
    run(p, "place_on", {{"names", {"Crate"}}, {"onto", "Ramp"}, {"align", true}});
    const glm::mat4 w = p.scene().world_matrix(*p.scene().find_by_name("Crate"));
    const glm::vec3 up = glm::normalize(glm::vec3(w[2]));
    const float tilt = glm::degrees(std::acos(std::clamp(up.z, -1.0f, 1.0f)));
    std::printf("  crate tilted %.1f degrees on a 15 degree ramp\n", tilt);
    CHECK(std::abs(tilt - 15.0f) < 3.0f);
}

}  // namespace

void run_phase44_tests() {
    test_compound();
    test_friction_each();
    test_throw_and_spin();
    test_density();
    test_generators();
    test_scatter_sources();
    test_check_scene();
    test_place_on_fit();
}
