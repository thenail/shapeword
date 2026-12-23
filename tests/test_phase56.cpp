// Phase 56: cloth and falling things with things that move. Animated objects (keys, paths, clips,
// bones) move through the cloth and carry it, and 'pin_to' holds the pinned side on a moving
// object: each pinned vertex keeps where it was beside its nearest triangle, so it rides along
// without jumping. drop_objects is pushed and carried the same way: a paddle sweeps crates along,
// a lift raises one, a turntable turns one with it.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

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

// The vertices `name` shows at `time`, in the world.
std::vector<glm::vec3> world_shown(const Scene& scene, const char* name, float time) {
    const Scene pose = posed(scene, time);
    const Object& o = *pose.find_by_name(name);
    const glm::mat4 world = pose.world_matrix(o);
    std::vector<glm::vec3> out;
    for (const glm::vec3& v : o.shown_mesh()->positions) out.emplace_back(world * glm::vec4(v, 1.0f));
    return out;
}

bool warned(const CommandResult& r, const std::string& part) {
    if (!r.data.contains("warnings")) return false;
    for (const json& w : r.data.at("warnings")) {
        if (w.get<std::string>().find(part) != std::string::npos) return true;
    }
    return false;
}

bool names_moving(const CommandResult& r, const std::string& name) {
    if (!r.data.contains("moving")) return false;
    for (const json& m : r.data.at("moving")) {
        if (m.get<std::string>() == name) return true;
    }
    return false;
}

// A pillar that slides 2 m under a cloth lying on it carries the cloth along on its top.
void test_carried() {
    test::context = "cloth: carried by a moving pillar";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Pillar"}, {"dimensions", {0.5, 0.5, 1.0}}, {"location", {0, 0, 0.5}}});
    run(p, "set_keyframe", {{"name", "Pillar"}, {"time", 0}, {"location", {0, 0, 0.5}}});
    run(p, "set_keyframe", {{"name", "Pillar"}, {"time", 1}, {"location", {2, 0, 0.5}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Cloth"}, {"size", 1.0}, {"location", {0, 0, 1.05}}});
    const CommandResult r = run(p, "simulate_cloth", {{"names", {"Cloth"}}, {"resolution", 0.05}, {"time", 3}, {"friction", 1}});
    CHECK(names_moving(r, "Pillar"));
    CHECK(!warned(r, "still moving"));
    const std::vector<glm::vec3> cloth = world_shown(p.scene(), "Cloth", 0.0f);
    glm::vec3 low(1e9f), high(-1e9f), mean(0.0f);
    for (const glm::vec3& v : cloth) {
        low = glm::min(low, v);
        high = glm::max(high, v);
        mean += v / static_cast<float>(cloth.size());
    }
    std::printf("    cloth x %.2f..%.2f, z %.2f..%.2f, mean x %.2f\n", low.x, high.x, low.z, high.z, mean.x);
    CHECK(mean.x > 1.5f && mean.x < 2.5f);    // went with the pillar, which ends at x = 2
    CHECK(high.z > 0.99f && high.z < 1.05f);  // still on its top
}

// The pinned top of a curtain beside a box that slides 1 m stays where it was put at the start
// (no jump onto the box) and is 1 m along once the box has moved.
void test_pin_rides() {
    test::context = "cloth: pin_to a sliding box";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Rail"}, {"dimensions", {0.8, 0.2, 0.2}}, {"location", {0, 0, 2}}});
    run(p, "set_keyframe", {{"name", "Rail"}, {"time", 0}, {"location", {0, 0, 2}}});
    run(p, "set_keyframe", {{"name", "Rail"}, {"time", 1}, {"location", {1, 0, 2}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Curtain"}, {"size", 0.6}, {"location", {0, 0.25, 1.6}}, {"rotation", {90, 0, 0}}});
    const CommandResult r = run(p, "simulate_cloth", {{"names", {"Curtain"}}, {"resolution", 0.05}, {"time", 2}, {"pin", "top"},
                                                      {"pin_to", "Rail"}, {"animate", true}});
    CHECK(names_moving(r, "Rail"));
    CHECK(r.data.value("carried_vertices", 0) >= 10);
    CHECK(!warned(r, "stretched"));
    const std::vector<glm::vec3> before = world_shown(p.scene(), "Curtain", 0.0f);
    const std::vector<glm::vec3> soon = world_shown(p.scene(), "Curtain", 0.05f);
    const std::vector<glm::vec3> after = world_shown(p.scene(), "Curtain", 2.0f);
    CHECK(before.size() == after.size() && before.size() == soon.size());
    float top = -1e9f;
    for (const glm::vec3& v : before) top = std::max(top, v.z);
    CHECK(std::abs(top - 1.9f) < 1e-3f);
    float jump = 0.0f, off = 0.0f;
    int pinned = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].z < top - 1e-3f) continue;
        ++pinned;
        jump = std::max(jump, glm::length(soon[i] - before[i]));
        off = std::max(off, glm::length(after[i] - (before[i] + glm::vec3(1, 0, 0))));
    }
    std::printf("    %d pinned, moved %.4f m in the first 0.05 s, %.4f m from where they belong at the end\n", pinned, jump, off);
    CHECK(pinned >= 10);
    CHECK(jump < 0.03f);
    CHECK(off < 0.005f);
}

// Pins on a box that turns a quarter round about z keep their distance from its axis and turn
// with it, like a flag on a turning pole.
void test_pin_turns() {
    test::context = "cloth: pin_to a turning box";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Pole"}, {"dimensions", {0.1, 0.1, 2.0}}, {"location", {0, 0, 1}}});
    run(p, "set_keyframe", {{"name", "Pole"}, {"time", 0}, {"rotation", {0, 0, 0}}});
    run(p, "set_keyframe", {{"name", "Pole"}, {"time", 1}, {"rotation", {0, 0, 90}}});
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Flag"}, {"size", 0.6}, {"location", {0.36, 0, 1.6}}, {"rotation", {90, 0, 0}}});
    const CommandResult r = run(p, "simulate_cloth", {{"names", {"Flag"}}, {"resolution", 0.05}, {"time", 1.5}, {"pin", "-x"},
                                                      {"pin_to", "Pole"}, {"animate", true}, {"ground", false}});
    CHECK(names_moving(r, "Pole"));
    const std::vector<glm::vec3> before = world_shown(p.scene(), "Flag", 0.0f);
    const std::vector<glm::vec3> after = world_shown(p.scene(), "Flag", 1.5f);
    float side = 1e9f;
    for (const glm::vec3& v : before) side = std::min(side, v.x);
    float off = 0.0f;
    int pinned = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i].x > side + 1e-3f) continue;
        ++pinned;
        const glm::vec3 turned(-before[i].y, before[i].x, before[i].z);
        off = std::max(off, glm::length(after[i] - turned));
    }
    std::printf("    %d pinned at x = %.2f, %.4f m from where they belong after the turn\n", pinned, side, off);
    CHECK(pinned >= 10);
    CHECK(off < 0.005f);
}

void test_errors() {
    test::context = "cloth: pin_to errors";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"name", "Cloth"}, {"size", 1.0}, {"location", {0, 0, 1}}});
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Far"}, {"dimensions", {0.2, 0.2, 0.2}}, {"location", {5, 5, 1}}});
    run(p, "create_light", {{"name", "Lamp"}, {"type", "point"}, {"location", {0, 0, 3}}});
    const json bad[] = {
        {{"names", {"Cloth"}}, {"pin_to", "Far"}},      // nothing touches it
        {{"names", {"Cloth"}}, {"pin_to", "Cloth"}},    // itself
        {{"names", {"Cloth"}}, {"pin_to", "Nothing"}},  // no such object
        {{"names", {"Cloth"}}, {"pin_to", "Lamp"}},     // no surface
    };
    for (const json& args : bad) {
        const CommandResult r = p.execute("simulate_cloth", args);
        CHECK(!r.ok);
        if (r.ok) std::printf("    accepted %s\n", args.dump().c_str());
    }
    CHECK(p.scene().find_by_name("Cloth")->mesh->positions.size() == 4);
}

// The location drop_objects left `name` at.
glm::vec3 dropped_at(const CommandResult& r, const std::string& name) {
    for (const json& d : r.data.at("dropped")) {
        if (d.at("name") == name) {
            const json& l = d.at("location");
            return {l[0].get<float>(), l[1].get<float>(), l[2].get<float>()};
        }
    }
    CHECK(false);
    return glm::vec3(0.0f);
}

// A paddle that waits a second (the crates fall asleep) and then sweeps through wakes them and
// pushes them ahead of it; they slide on a little once it stops.
void test_paddle() {
    test::context = "drop: a paddle sweeps crates";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Paddle"}, {"dimensions", {0.1, 2.0, 0.5}}, {"location", {-2, 0, 0.25}}});
    run(p, "set_keyframe", {{"name", "Paddle"}, {"time", 0}, {"location", {-2, 0, 0.25}}, {"interpolation", "linear"}});
    run(p, "set_keyframe", {{"name", "Paddle"}, {"time", 1}, {"location", {-2, 0, 0.25}}, {"interpolation", "linear"}});
    run(p, "set_keyframe", {{"name", "Paddle"}, {"time", 3}, {"location", {2, 0, 0.25}}, {"interpolation", "linear"}});
    const char* names[] = {"Crate0", "Crate1", "Crate2"};
    for (int i = 0; i < 3; ++i) {
        run(p, "create_primitive", {{"shape", "box"}, {"name", names[i]}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {0, -0.6 + 0.6 * i, 0.16}}});
    }
    const CommandResult r = run(p, "drop_objects", {{"names", {"Crate0", "Crate1", "Crate2"}}, {"time", 4}});
    CHECK(names_moving(r, "Paddle"));
    for (int i = 0; i < 3; ++i) {
        const glm::vec3 at = dropped_at(r, names[i]);
        std::printf("    %s at %.3f %.3f %.3f\n", names[i], at.x, at.y, at.z);
        CHECK(at.x > 2.19f && at.x < 2.8f);  // ahead of the paddle, which ends at 2.05
        CHECK(std::abs(at.y - (-0.6f + 0.6f * static_cast<float>(i))) < 0.05f);
        CHECK(std::abs(at.z - 0.15f) < 0.003f);          // still upright on the ground
    }
    // Without the paddle moving, they stay put.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "box"}, {"name", "Paddle"}, {"dimensions", {0.1, 2.0, 0.5}}, {"location", {-2, 0, 0.25}}});
    run(q, "create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {0, 0, 0.16}}});
    const CommandResult still = run(q, "drop_objects", {{"names", {"Crate"}}});
    CHECK(!still.data.contains("moving"));
    CHECK(std::abs(dropped_at(still, "Crate").x) < 1e-3f);
}

// A lift raises a crate a meter, and a turntable turns one a quarter round with it.
void test_carried_bodies() {
    test::context = "drop: carried on a lift and a turntable";
    {
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Lift"}, {"dimensions", {1, 1, 0.1}}, {"location", {0, 0, 0.05}}});
        run(p, "set_keyframe", {{"name", "Lift"}, {"time", 0}, {"location", {0, 0, 0.05}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "Lift"}, {"time", 1}, {"location", {0, 0, 1.05}}, {"interpolation", "linear"}});
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {0, 0, 0.26}}});
        const CommandResult r = run(p, "drop_objects", {{"names", {"Crate"}}, {"time", 2}});
        const glm::vec3 at = dropped_at(r, "Crate");
        std::printf("    on the lift: %.4f %.4f %.4f\n", at.x, at.y, at.z);
        CHECK(std::abs(at.z - 1.25f) < 0.003f && glm::length(glm::vec2(at)) < 0.01f);
        // Given longer, it ends once the lift is up and the crate at rest, in the same place.
        CHECK(p.execute("undo", json::object()).ok);
        const CommandResult longer = run(p, "drop_objects", {{"names", {"Crate"}}, {"time", 30}});
        const float seconds = longer.data.at("seconds").get<float>();
        std::printf("    of 30 s, %.2f s were needed\n", seconds);
        CHECK(seconds >= 1.0f && seconds < 3.0f && glm::length(dropped_at(longer, "Crate") - at) < 0.003f);
    }
    {
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "cylinder"}, {"name", "Table"}, {"radius", 1}, {"depth", 0.1}, {"location", {0, 0, 0.05}}, {"segments", 32}});
        run(p, "set_keyframe", {{"name", "Table"}, {"time", 0}, {"rotation", {0, 0, 0}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "Table"}, {"time", 2}, {"rotation", {0, 0, 90}}, {"interpolation", "linear"}});
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.2, 0.2, 0.2}}, {"location", {0.6, 0, 0.2}}});
        const CommandResult r = run(p, "drop_objects", {{"names", {"Crate"}}, {"time", 3}, {"friction", 1}});
        const glm::vec3 at = dropped_at(r, "Crate");
        const float turned = r.data.at("dropped").at(0).at("rotation")[2].get<float>();
        std::printf("    on the turntable: %.4f %.4f %.4f, turned %.2f degrees\n", at.x, at.y, at.z, turned);
        CHECK(std::abs(at.x) < 0.02f && std::abs(at.y - 0.6f) < 0.02f && std::abs(turned - 90.0f) < 2.0f);
    }
    {
        // 'start' alone: the lift is already up at 1 s, so the crate falls onto it there.
        CommandProcessor p;
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Lift"}, {"dimensions", {1, 1, 0.1}}, {"location", {0, 0, 0.05}}});
        run(p, "set_keyframe", {{"name", "Lift"}, {"time", 0}, {"location", {0, 0, 0.05}}, {"interpolation", "linear"}});
        run(p, "set_keyframe", {{"name", "Lift"}, {"time", 1}, {"location", {0, 0, 1.05}}, {"interpolation", "linear"}});
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"dimensions", {0.3, 0.3, 0.3}}, {"location", {0, 0, 1.5}}});
        const CommandResult r = run(p, "drop_objects", {{"names", {"Crate"}}, {"start", 1}});
        CHECK(std::abs(dropped_at(r, "Crate").z - 1.25f) < 0.003f);
        CHECK(!p.execute("drop_objects", {{"names", {"Crate"}}, {"fps", 30}}).ok);  // fps goes with animate
    }
}

}  // namespace

void run_phase56_tests() {
    test_carried();
    test_pin_rides();
    test_pin_turns();
    test_errors();
    test_paddle();
    test_carried_bodies();
}
