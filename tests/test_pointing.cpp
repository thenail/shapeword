// Pointing: what a click is on, how it reaches the session, and what the AI is told.

#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <thread>

#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "live_link.hpp"
#include "pointing.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/explode.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

bool near(const json& v, double x, double y, double z) {
    return v.is_array() && v.size() == 3 && std::abs(v[0].get<double>() - x) < 2e-3 && std::abs(v[1].get<double>() - y) < 2e-3 &&
           std::abs(v[2].get<double>() - z) < 2e-3;
}

void build(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Far"}, {"location", {0, 6, 1}}}).ok);
}

void test_what_a_click_is_on() {
    test::context = "what a click is on";
    CommandProcessor p;
    build(p);
    const auto front = point_along(p.scene(), {0.5f, -10, 1.2f}, {0, 3, 0});  // any length
    CHECK(front && front->name == "Block" && front->object == p.scene().find_by_name("Block")->id);
    CHECK(front && glm::length(front->point - glm::vec3(0.5f, -1, 1.2f)) < 1e-4f && glm::length(front->local - glm::vec3(0.5f, -1, 0.2f)) < 1e-4f);
    CHECK(front && front->normal.y < -0.99f);
    // Hidden things are looked through.
    CHECK(p.execute("set_visibility", {{"names", {"Block"}}, {"visible", false}}).ok);
    const auto behind = point_along(p.scene(), {0.5f, -10, 1.2f}, {0, 1, 0});
    CHECK(behind && behind->name == "Far");
    // Beside everything: the ground, or the sky.
    const auto ground = point_along(p.scene(), {20, 0, 5}, {0, 0, -1});
    CHECK(ground && ground->object == 0 && ground->name.empty() && glm::length(ground->point - glm::vec3(20, 0, 0)) < 1e-4f);
    CHECK(!point_along(p.scene(), {20, 0, 5}, {0, 0, 1}));
    CHECK(!point_along(p.scene(), {20, 0, 5}, {0, 0, 0}));
}

void test_what_the_ai_is_told() {
    test::context = "what the AI is told";
    CommandProcessor p;
    build(p);
    app::Pointing pointing;
    int refreshed = 0;
    app::add_pointing_command(p, pointing, [&] { ++refreshed; });
    CommandResult r = p.execute("get_pointed");
    CHECK(r.ok && refreshed == 1 && r.data["pointed"].empty() && r.data.contains("note"));

    const std::vector<PointedAt> clicks = {*point_along(p.scene(), {0.5f, -10, 1.2f}, {0, 1, 0}), *point_along(p.scene(), {3, 3, 5}, {0, 0, -1})};
    pointing.set(clicks, p.scene());
    r = p.execute("get_pointed");
    CHECK(r.ok && r.data["pointed"].size() == 2);
    json block = r.data["pointed"][0];
    CHECK(block["on"] == "Block" && block["side"] == "front (-Y)" && near(block["point"], 0.5, -1, 1.2) && near(block["normal"], 0, -1, 0));
    CHECK(r.data["pointed"][1]["on"] == "ground" && near(r.data["pointed"][1]["point"], 3, 3, 0));

    // It stays on the object when that is moved, turned, stretched, renamed or put under another.
    CHECK(p.execute("set_transform", {{"name", "Block"}, {"location", {5, 0, 1}}, {"rotation", {0, 0, 90}}, {"scale", {1, 2, 1}}}).ok);
    CHECK(p.execute("rename_object", {{"name", "Block"}, {"new_name", "Desk"}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Desk"}}, {"parent", "Far"}}).ok);
    r = p.execute("get_pointed");
    block = r.data["pointed"][0];
    CHECK(block["on"] == "Desk" && near(block["point"], 7, 0.5, 1.2) && near(block["normal"], 1, 0, 0) && block["side"] == "right (+X)");
    CHECK(block["part_of"] == json::array({"Far"}));

    CHECK(p.execute("delete_objects", {{"names", {"Desk"}}}).ok);
    r = p.execute("get_pointed");
    CHECK(r.ok && r.data["pointed"][0]["on"].is_null());
    CHECK(p.execute("undo").ok);
    CHECK(p.execute("get_pointed").data["pointed"][0]["on"] == "Desk");
}

void test_bad_messages() {
    test::context = "bad pointing messages";
    CommandProcessor p;
    build(p);
    app::Pointing pointing;
    const json good = {{"name", "Block"}, {"local", {0, 0, 1}}, {"normal", {0, 0, 1}}, {"eye", {0, 0, 9}}};
    json list = json::array({1, nullptr, json::object(), {{"name", 5}}, good});
    for (const char* key : {"local", "normal", "eye"}) {
        for (const json& bad : {json(nullptr), json("x"), json::array({1, 2}), json::array({1, 2, "3"}), json::array({1, 2, 1e300})}) {
            json entry = good;
            entry[key] = bad;
            list.push_back(entry);
        }
    }
    json unknown = good;
    unknown["name"] = "Nobody";
    list.push_back(unknown);
    pointing.set(list, p.scene());
    const json said = pointing.describe(p.scene());
    CHECK(said["pointed"].size() == 2 && said["pointed"][0]["on"] == "Block" && said["pointed"][1]["on"].is_null());
    pointing.set(json{{"name", "Block"}}, p.scene());
    CHECK(pointing.describe(p.scene())["pointed"].empty());
    pointing.set(json(std::vector<json>(500, good)), p.scene());
    CHECK(pointing.describe(p.scene())["pointed"].size() == kMaxPointed);
}

#ifndef __EMSCRIPTEN__
void test_over_the_pipe() {
    test::context = "pointing over the pipe";
    const std::string prefix = "shapeword-test-" + std::to_string(std::random_device{}()) + "-";
    CommandProcessor p;
    build(p);
    app::LiveShare share(prefix);
    app::LiveWatcher watcher(prefix);
    const auto wait_for = [&](const auto& done) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < until) {
            watcher.poll();
            share.publish(p.scene(), p.revision(), {{"client", "test"}, {"changed", 1}});
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    };
    watcher.point(json::array());  // follows nothing yet: goes nowhere
    CHECK(wait_for([&] { return watcher.sessions().size() == 1; }));
    if (watcher.sessions().empty()) return;
    watcher.watch(watcher.sessions()[0].id);
    std::optional<Scene> shown;
    CHECK(wait_for([&] {
        if (!shown) shown = watcher.take_scene();
        return shown.has_value();
    }));
    if (!shown) return;
    CHECK(!share.take_pointed());
    const auto click = point_along(*shown, {0.5f, -10, 1.2f}, {0, 1, 0});
    CHECK(click && click->name == "Block");
    if (!click) return;
    watcher.point(app::pointed_json({*click}));
    std::optional<json> got;
    CHECK(wait_for([&] {
        if (!got) got = share.take_pointed();
        return got.has_value();
    }));
    CHECK(!share.take_pointed());  // once
    app::Pointing pointing;
    if (got) pointing.set(*got, p.scene());
    const json said = pointing.describe(p.scene());
    CHECK(said["pointed"].size() == 1 && said["pointed"][0]["on"] == "Block" && near(said["pointed"][0]["point"], 0.5, -1, 1.2));
}
#endif

glm::vec3 middle(const Scene& scene, const char* name) { return scene.world_bounds(*scene.find_by_name(name)).center(); }

// A box whose lid turns around its back edge, on a base that is itself turned.
void test_click_motions() {
    test::context = "motions by click";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Lid"}, {"dimensions", {2, 2, 0.2}}, {"location", {0, 0, 2.1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Knob"}, {"radius", 0.1}, {"location", {0, -0.8, 2.3}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Knob"}}, {"parent", "Lid"}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Lid"}}, {"parent", "Box"}}).ok);
    const glm::vec3 closed = middle(p.scene(), "Lid"), knob = middle(p.scene(), "Knob");

    // The knob goes along: naming it too must not move it twice.
    CommandResult r = p.execute("set_on_click", {{"names", {"Knob", "Lid"}}, {"turn", {{"angle", -90}, {"axis", "x"}, {"pivot", {0, 1, 2}}}}, {"seconds", 2}});
    CHECK(r.ok && r.data["moves"] == json::array({"Lid"}) && r.data["clicked"] == json::array({"Lid"}));
    const std::string clip = r.data.value("clip", std::string());
    CHECK(p.scene().find_by_name("Lid")->on_click == clip && p.scene().find_clip(clip) != nullptr);
    CHECK(middle(p.scene(), "Lid") == closed && p.scene().animation_end() == 0.0f);  // nothing moves by itself
    const auto at = [&](float time) {
        Scene s = p.scene();
        pose_clip(s, *s.find_clip(clip), time);
        return s;
    };
    CHECK(glm::length(middle(at(0.0f), "Lid") - closed) < 1e-4f);
    // Straight up at the back; the knob that was in front is on top, on the far side.
    CHECK(glm::length(middle(at(2.0f), "Lid") - glm::vec3(0, 1.1f, 3)) < 1e-3f);
    CHECK(glm::length(middle(at(2.0f), "Knob") - glm::vec3(0, 1.3f, 3.8f)) < 1e-3f);
    // On the way it stays as far from the hinge as it was.
    const glm::vec3 hinge(0, 1, 2);
    for (const float t : {0.3f, 0.9f, 1.4f}) {
        const Scene s = at(t);
        const glm::vec3 origin(s.world_matrix(*s.find_by_name("Lid"))[3]);
        CHECK(std::abs(glm::length(origin - hinge) - glm::length(closed - hinge)) < 3e-3f);
    }
    CHECK(!comes_around(*p.scene().find_clip(clip)));
    CHECK(knob == middle(p.scene(), "Knob"));

    // A full turn comes around; a slide goes back; other things can be what is clicked.
    r = p.execute("set_on_click", {{"names", {"Knob"}}, {"turn", {{"angle", 360}}}});
    CHECK(r.ok && comes_around(*p.scene().find_clip(r.data["clip"].get<std::string>())));
    r = p.execute("set_on_click", {{"names", {"Box"}}, {"slide", {0, -1, 0}}, {"clicked", {"Knob"}}});
    CHECK(r.ok && p.scene().find_by_name("Knob")->on_click == r.data["clip"].get<std::string>() && p.scene().find_by_name("Box")->on_click.empty());

    // It is saved with the scene, goes with its clip, and can be taken away.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_pointing_tests";
    std::filesystem::create_directories(dir);
    const std::string file = (dir / "box.shapeword").string();
    CHECK(p.execute("save_scene", {{"path", file}, {"overwrite", true}}).ok);
    CommandProcessor again;
    CHECK(again.execute("open_scene", {{"path", file}}).ok);
    CHECK(again.scene().find_by_name("Lid") != nullptr && again.scene().find_by_name("Lid")->on_click == clip);
    CHECK(again.execute("create_clip", {{"name", clip}, {"delete", true}}).ok);
    CHECK(again.scene().find_by_name("Lid")->on_click.empty());
    CHECK(p.execute("set_on_click", {{"names", {"Lid"}}, {"clip", nullptr}}).ok && p.scene().find_by_name("Lid")->on_click.empty());
    CHECK(p.execute("set_on_click", {{"names", {"Box"}}, {"clip", clip}}).ok && p.scene().find_by_name("Box")->on_click == clip);
    for (const json& bad : {json{{"names", {"Lid"}}}, json{{"names", {"Lid"}}, {"turn", json::object()}}, json{{"names", {"Lid"}}, {"clip", "none"}},
                            json{{"names", {"Lid"}}, {"turn", {{"angle", 90}, {"axis", {0, 0, 0}}}}}, json{{"names", {"Lid"}}, {"turn", {{"angle", 90}, {"axis", "w"}}}},
                            json{{"names", {"Lid"}}, {"slide", {1, 0, 0}}, {"clip", clip}}, json{{"names", {"Nobody"}}, {"slide", {1, 0, 0}}}}) {
        CHECK(!p.execute("set_on_click", bad).ok);
    }
}

void test_exploding() {
    test::context = "exploded views";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Body"}, {"dimensions", {2, 2, 2}}, {"location", {5, 0, 1}}, {"rotation", {0, 0, 30}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Motor"}, {"dimensions", {1, 1, 1}}, {"location", {5, 0, 1}}}).ok);  // inside the body
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Left"}, {"dimensions", {0.4, 0.4, 0.4}}, {"location", {3, 0, 0.2}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Right"}, {"dimensions", {0.4, 0.4, 0.4}}, {"location", {7, 0, 0.2}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Bystander"}, {"location", {-9, 0, 1}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Motor", "Left"}}, {"parent", "Body"}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Right"}}, {"parent", "Left"}}).ok);  // a part under a part
    const Scene& scene = p.scene();
    const std::vector<ObjectId> parts = ops::model_parts(scene, scene.find_by_name("Right")->id);
    CHECK(parts.size() == 4);
    const auto offsets = ops::explode(scene, parts);
    Scene apart = scene;
    ops::move_parts(apart, offsets, 1.0f);
    for (const ops::PartOffset& o : offsets) {
        const Object &before = *scene.find(o.object), &after = *apart.find(o.object);
        CHECK(glm::length(apart.world_bounds(after).center() - scene.world_bounds(before).center() - o.offset) < 1e-3f);
        CHECK(apart.world_bounds(after).min.z >= -1e-4f);
    }
    CHECK(middle(apart, "Left").x < middle(scene, "Left").x - 1.0f && middle(apart, "Right").x > middle(scene, "Right").x + 1.0f);
    CHECK(apart.world_bounds(*apart.find_by_name("Motor")).min.z > apart.world_bounds(*apart.find_by_name("Body")).max.z);
    CHECK(middle(apart, "Bystander") == middle(scene, "Bystander"));
    ops::move_parts(apart, offsets, -1.0f);
    // Side by side: they part sideways, and nothing leaves the ground.
    Scene pair;
    for (const float x : {-0.5f, 0.5f}) pair.add(x < 0 ? "A" : "B", std::make_shared<const Mesh>(ops::make_cube(1.0f)), {glm::vec3(x, 0, 0.5f)});
    ops::move_parts(pair, ops::explode(pair, {pair.find_by_name("A")->id, pair.find_by_name("B")->id}), 1.0f);
    CHECK(glm::length(middle(pair, "A") - glm::vec3(-1, 0, 0.5f)) < 1e-4f && glm::length(middle(pair, "B") - glm::vec3(1, 0, 0.5f)) < 1e-4f);
    CHECK(glm::length(middle(apart, "Right") - middle(scene, "Right")) < 1e-3f);

    // As an animation, there and back.
    const glm::vec3 home = middle(scene, "Right");
    const CommandResult r = p.execute("explode_objects", {{"names", {"Motor"}}, {"start", 1}, {"seconds", 2}, {"back", true}, {"hold", 0.5}});
    CHECK(r.ok && r.data["parts"] == 4 && std::abs(p.scene().animation_end() - 5.5f) < 1e-4f);
    CHECK(glm::length(middle(posed(p.scene(), 0.0f), "Right") - home) < 1e-3f && glm::length(middle(posed(p.scene(), 5.5f), "Right") - home) < 1e-3f);
    CHECK(middle(posed(p.scene(), 3.2f), "Right").x > home.x + 1.0f);
    CHECK(!p.execute("explode_objects", {{"names", {"Bystander"}}}).ok);
    CHECK(!p.execute("explode_objects", {{"names", {"Motor"}}, {"hold", 1}}).ok);
}

}  // namespace

void run_pointing_tests() {
    test_click_motions();
    test_exploding();
    test_what_a_click_is_on();
    test_what_the_ai_is_told();
    test_bad_messages();
#ifndef __EMSCRIPTEN__
    test_over_the_pipe();
#endif
}
