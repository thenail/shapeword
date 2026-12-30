// What stays true after a change: cameras that frame objects, piles that settle again, scatters that can be
// scattered again, clips in the document, and tool_help.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/scene_check.hpp"
#include "shapeword/ops/scene_query.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
bool near(float a, float b, float tolerance = 2e-3f) { return std::abs(a - b) <= tolerance; }

const Object& get(const CommandProcessor& p, const std::string& name) {
    static const Object none;
    const Object* o = p.scene().find_by_name(name);
    if (o == nullptr) std::fprintf(stderr, "    there is no '%s'\n", name.c_str());
    CHECK(o != nullptr);
    return o ? *o : none;
}
glm::vec3 at(const CommandProcessor& p, const std::string& name) { return glm::vec3(p.scene().world_matrix(get(p, name))[3]); }
CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    CommandResult r = p.execute(tool, args);
    if (!r.ok) std::fprintf(stderr, "    %s: %s\n", tool, r.data.dump().c_str());
    CHECK(r.ok);
    return r;
}
CommandResult put(CommandProcessor& p, const json& objects, json more = json::object()) {
    if (!objects.is_null()) more["objects"] = objects;
    more["capture"] = false;
    return run(p, "apply_scene", more);
}
json entry(CommandProcessor& p, const std::string& name) {
    return run(p, "get_scene_document", {{"names", {name}}}).data["objects"][name];
}
json whole(CommandProcessor& p) {
    json d = run(p, "get_scene_document", json::object()).data;
    d.erase("not_shown");
    return d;
}

// How much of the picture (16:9) an object takes: its largest distance from the middle, 1 at the edge.
glm::vec2 reach(const CommandProcessor& p, const char* camera, const std::vector<std::string>& names) {
    const Object& c = get(p, camera);
    const glm::mat4 to_camera = glm::inverse(p.scene().world_matrix(c));
    const float ty = std::tan(0.5f * vertical_fov(c.camera, 16.0f / 9.0f)), tx = ty * 16.0f / 9.0f;
    glm::vec2 out(0.0f);
    for (const std::string& name : names) {
        for (const ObjectId id : ops::with_descendants(p.scene(), get(p, name).id)) {
            const Object& o = *p.scene().find(id);
            if (!o.shown_mesh() || !o.visible) continue;
            const glm::mat4 world = to_camera * p.scene().world_matrix(o);
            for (const glm::vec3& v : o.shown_mesh()->positions) {
                const glm::vec3 q(world * glm::vec4(v, 1.0f));
                if (q.z >= 0.0f) return glm::vec2(1e9f);
                out = glm::max(out, glm::vec2(std::abs(q.x) / (-q.z * tx), std::abs(q.y) / (-q.z * ty)));
            }
        }
    }
    return out;
}

void test_frames() {
    test::context = "a camera that frames";
    CommandProcessor p;
    put(p, {{"Table", {{"make", {{"furniture", "table"}}}, {"on", "ground"}}},
              {"Lamp", {{"make", {{"furniture", "table_lamp"}}}, {"on", "Table"}}},
              {"Camera", {{"camera", {{"lens", 50}}}, {"frames", {"Table", "Lamp"}}, {"from", {1, -2}}, {"elevation", 20}, {"margin", 0.1}}}});
    const auto fits = [&](const std::vector<std::string>& names) {
        const glm::vec2 r = reach(p, "Camera", names);
        const bool good = std::max(r.x, r.y) < 0.803f && std::max(r.x, r.y) > 0.77f;
        if (!good) std::fprintf(stderr, "    reach %.3f %.3f\n", r.x, r.y);
        return good;
    };
    CHECK(fits({"Table", "Lamp"}));
    const glm::vec3 before = at(p, "Camera");
    // The table grows, the lamp rises with it, and the camera steps back.
    CommandResult r = put(p, {{"Table", {{"make", {{"dimensions", {3.0, 1.4, 1.1}}}}}}});
    CHECK(fits({"Table", "Lamp"}) && glm::distance(before, at(p, "Camera")) > 0.3f && contains(r.data["followed"].dump(), "Camera"));
    run(p, "set_transform", {{"name", "Table"}, {"location", {5, 3, 0}}, {"rotation", {0, 0, 30}}});
    CHECK(fits({"Table", "Lamp"}));
    run(p, "set_camera", {{"name", "Camera"}, {"lens", 24}});
    CHECK(fits({"Table", "Lamp"}));
    // Its entry says what it frames, not where it stands, and applying it changes nothing.
    json e = entry(p, "Camera");
    CHECK(e["frames"] == json({"Table", "Lamp"}) && near(e["elevation"], 20) && !e.contains("location") && !e.contains("rotation"));
    CHECK(put(p, {{"Camera", e}}).data.contains("message"));
    CHECK(whole(p) == whole(p));
    // From another side, with the rest as it was; one of them deleted; and both.
    put(p, {{"Camera", {{"from", "left"}}}});
    CHECK(fits({"Table", "Lamp"}) && at(p, "Camera").x < 5.0f && near(entry(p, "Camera")["elevation"], 20));
    run(p, "delete_objects", {{"names", {"Table"}}});
    CHECK(get(p, "Camera").relations.size() == 1 && get(p, "Camera").relations[0].others.empty() && fits({"Lamp"}));
    // Moved by hand, it no longer does.
    r = run(p, "set_transform", {{"name", "Camera"}, {"location", {0, -9, 2}}});
    CHECK(get(p, "Camera").relations.empty() && r.data.dump().find("no longer kept framing") != std::string::npos);

    test::context = "framing, refused and checked";
    CHECK(!p.execute("set_relations", {{"names", {"Lamp"}}, {"frames", {"Camera"}}}).ok);
    CHECK(!p.execute("set_relations", {{"names", {"Camera"}}, {"frames", {"Nothing"}}}).ok);
    CHECK(!p.execute("set_relations", {{"names", {"Camera"}}, {"margin", 0.1}}).ok);
    CHECK(!p.execute("set_relations", {{"names", {"Camera"}}, {"frames", {"Lamp"}}, {"from", "above"}}).ok);
    CHECK(!p.execute("set_relations", {{"names", {"Camera"}}, {"frames", {"Lamp"}}, {"facing", "Lamp"}}).ok);
    run(p, "set_relations", {{"names", {"Camera"}}, {"frames", {"Lamp"}}, {"from", "front"}, {"elevation", 0}});
    CHECK(near(reach(p, "Camera", {"Lamp"}).y, 0.84f, 0.01f));
    const glm::vec3 lamp = at(p, "Lamp");
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Wall"}, {"dimensions", {6, 0.1, 6}}, {"location", {lamp.x, lamp.y - 0.4f, lamp.z}}});
    const ops::SceneCheck check = ops::check_scene(p.scene());
    CHECK(std::any_of(check.issues.begin(), check.issues.end(), [](const ops::SceneIssue& i) { return i.kind == "not_framed" && contains(i.message, "'Wall' hides"); }));
}

void test_settle() {
    test::context = "a pile that settles again";
    CommandProcessor p;
    const json bowl = {{"lathe", {{0, 0}, {0.1, 0}, {0.2, 0.08}, {0.19, 0.08}, {0.09, 0.015}, {0, 0.015}}}, {"segments", 48}};
    json scene = {{"Table", {{"make", {{"shape", "box"}, {"dimensions", {1.2, 0.8, 0.7}}}}, {"on", "ground"}}}, {"Bowl", {{"make", bowl}, {"on", "Table"}, {"at", {0.5, 0.5}}}}};
    for (int i = 0; i < 4; ++i) {
        scene["Apple " + std::to_string(i)] = {{"make", {{"shape", "uv_sphere"}, {"radius", 0.04}}}, {"settle", true}, {"location", {i % 2 * 0.07 - 0.03, i / 2 * 0.07 - 0.03, 1.0}}};
    }
    put(p, scene);
    const auto lie_in_bowl = [&] {
        const Bounds b = p.scene().world_bounds(get(p, "Bowl"));
        bool good = true;
        for (int i = 0; i < 4; ++i) {
            const std::string name = "Apple " + std::to_string(i);
            const glm::vec3 c = at(p, name);
            const bool in = c.x > b.min.x && c.x < b.max.x && c.y > b.min.y && c.y < b.max.y && c.z - 0.04f > b.min.z && c.z < b.max.z + 0.05f;
            if (!in) std::fprintf(stderr, "    %s at %.3f %.3f %.3f, bowl %.3f..%.3f\n", name.c_str(), c.x, c.y, c.z, b.min.z, b.max.z);
            good = good && in && get(p, name).relations.size() == 1 && get(p, name).relations[0].fallen;
        }
        return good;
    };
    CHECK(lie_in_bowl() && get(p, "Apple 0").relations[0].target == get(p, "Bowl").id);
    // Carried along exactly when what they lie in only moves.
    glm::vec3 off = at(p, "Apple 1") - at(p, "Bowl");
    run(p, "set_transform", {{"name", "Table"}, {"location", {2, 1, 0.35}}});
    CHECK(lie_in_bowl() && glm::distance(off, at(p, "Apple 1") - at(p, "Bowl")) < 1e-3f);
    // Nothing near them changed: they stay.
    const glm::vec3 lay = at(p, "Apple 2");
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Far"}, {"location", {9, 9, 1}}});
    CHECK(at(p, "Apple 2") == lay);
    // A taller table, and a bowl of another shape.
    CommandResult r = put(p, {{"Table", {{"make", {{"dimensions", {1.2, 0.8, 0.9}}}}}}});
    CHECK(lie_in_bowl() && at(p, "Apple 2").z > lay.z + 0.15f);
    r = put(p, {{"Bowl", {{"make", {{"lathe", {{0, 0}, {0.1, 0}, {0.26, 0.05}, {0.25, 0.05}, {0.09, 0.03}, {0, 0.03}}}}}}}});
    CHECK(lie_in_bowl());

    test::context = "a settled pile in the document and in files";
    const json e = entry(p, "Apple 0");
    CHECK(e["settle"] == true && e["location"][2].get<float>() > 1.1f && !e.contains("on"));
    CHECK(put(p, {{"Apple 0", e}}).data.contains("message"));
    const std::vector<std::uint8_t> bytes = io::save_scene(p.scene(), "test");
    const io::LoadedScene loaded = io::load_scene(bytes);
    CHECK(loaded.scene.find_by_name("Apple 0")->relations[0].start == get(p, "Apple 0").relations[0].start);
    CommandProcessor q;
    CHECK(run(q, "apply_scene", {{"objects", whole(p)["objects"]}, {"mode", "replace"}, {"capture", false}}).ok);
    CHECK(q.scene().find_by_name("Apple 3") != nullptr && std::abs(at(q, "Apple 3").z - at(p, "Apple 3").z) < 0.08f);
    // Dropped from elsewhere, and let go.
    put(p, {{"Apple 0", {{"location", {3.5, 1, 1.0}}}}});
    CHECK(near(at(p, "Apple 0").z, 0.04f, 0.01f) && get(p, "Apple 0").relations[0].target == 0);
    r = run(p, "set_transform", {{"name", "Apple 0"}, {"location", {4, 1, 2}}});
    CHECK(get(p, "Apple 0").relations.empty() && near(at(p, "Apple 0").z, 2.0f));
    r = put(p, {{"Apple 1", {{"settle", false}}}});
    CHECK(get(p, "Apple 1").relations.empty());
    // What they lay in is gone.
    run(p, "delete_objects", {{"names", {"Bowl"}}});
    CHECK(near(at(p, "Apple 2").z, 0.94f, 0.02f) || near(at(p, "Apple 2").z, 0.04f, 0.02f));

    test::context = "drop_objects keep";
    CommandProcessor d;
    run(d, "create_primitive", {{"shape", "box"}, {"name", "Shelf"}, {"dimensions", {2, 2, 0.1}}, {"location", {0, 0, 1}}});
    run(d, "create_primitive", {{"shape", "box"}, {"name", "Die"}, {"dimensions", {0.1, 0.1, 0.1}}, {"location", {0, 0, 2}}});
    run(d, "drop_objects", {{"names", {"Die"}}, {"keep", true}});
    CHECK(near(at(d, "Die").z, 1.1f, 0.005f) && get(d, "Die").relations.size() == 1);
    run(d, "set_recipe", {{"name", "Shelf"}, {"arguments", {{"dimensions", {2, 2, 0.5}}}}});
    CHECK(near(at(d, "Die").z, 1.3f, 0.005f));
    CHECK(!d.execute("drop_objects", {{"names", {"Die"}}, {"keep", true}, {"bounce", 0.5}}).ok);
    CHECK(!d.execute("set_relations", {{"names", {"Die"}}, {"settle", true}, {"on", "Shelf"}}).ok);
    run(d, "set_relations", {{"names", {"Die"}}, {"on", "Shelf"}});  // another relation takes its place
    CHECK(get(d, "Die").relations.size() == 1 && get(d, "Die").relations[0].kind == Relation::Kind::On);
}

std::vector<const Object*> copies(const CommandProcessor& p, const char* group) {
    std::vector<const Object*> out;
    for (const ObjectId id : p.scene().children(get(p, group).id)) out.push_back(p.scene().find(id));
    return out;
}

void test_scatter_entry() {
    test::context = "a scatter as one entry";
    CommandProcessor p;
    const json scene = {{"Ground", {{"make", {{"shape", "plane"}, {"size", 20}}}, {"material", "grass"}}},
                        {"Tree", {{"make", {{"tree", "pine"}, {"height", 2}}}, {"location", {30, 0, 0}}}},
                        {"Rock", {{"make", {{"rock", 0.3}}}, {"location", {30, 5, 0}}}},
                        {"Wood", {{"make", {{"scatter", {"Tree", "Rock"}}, {"over", "Ground"}, {"count", 20}, {"seed", 3}}}}},
                        {"Camera", {{"camera", json::object()}, {"frames", {"Wood"}}}}};
    CommandResult r = put(p, scene);
    CHECK(copies(p, "Wood").size() == 20 && r.data["scattered"]["Wood"]["placed"] == 20);
    CHECK(std::max(reach(p, "Camera", {"Wood"}).x, reach(p, "Camera", {"Wood"}).y) < 0.85f);
    json doc = whole(p);
    CHECK(doc["objects"].size() <= 7 && doc["objects"]["Wood"]["make"] == json({{"scatter", {"Tree", "Rock"}}, {"over", "Ground"}, {"count", 20}, {"seed", 3}}));
    CHECK(run(p, "apply_scene", {{"objects", doc["objects"]}, {"mode", "replace"}, {"capture", false}}).data.contains("message"));
    CHECK(copies(p, "Wood").size() == 20);
    // The same scene from its document alone.
    CommandProcessor q;
    run(q, "apply_scene", {{"objects", doc["objects"]}, {"environment", doc["environment"]}, {"mode", "replace"}, {"capture", false}});
    CHECK(whole(q) == doc && copies(q, "Wood").size() == 20);
    if (whole(q) != doc) std::fprintf(stderr, "    %s\n", json::diff(doc, whole(q)).dump().c_str());

    // Another count: scattered again, one undo step.
    r = put(p, {{"Wood", {{"make", {{"count", 35}}}}}});
    CHECK(copies(p, "Wood").size() == 35 && r.data["changed"] == json({"Wood"}));
    CHECK(p.execute("undo", json::object()).ok && copies(p, "Wood").size() == 20 && p.execute("redo", json::object()).ok && copies(p, "Wood").size() == 35);
    r = run(p, "set_recipe", {{"name", "Wood"}, {"arguments", {{"count", 10}, {"seed", nullptr}}}});
    CHECK(copies(p, "Wood").size() == 10 && !entry(p, "Wood")["make"].contains("seed"));
    CHECK(run(p, "get_scene", {{"names", {"Wood"}}}).data["objects"][0]["recipe"]["tool"] == "scatter_objects");
    CHECK(!p.execute("set_recipe", {{"name", "Wood"}, {"arguments", {{"count", "many"}}}}).ok && copies(p, "Wood").size() == 10);

    // The source changes: so do its copies, except where one was changed itself.
    std::string own;
    for (const Object* c : copies(p, "Wood")) {
        if (c->scattered_from == get(p, "Rock").id && own.empty()) own = c->name;
    }
    run(p, "set_material", {{"names", {own}}, {"color", "#ff0000"}});
    CHECK(contains(run(p, "get_scene_document", json::object()).data["not_shown"].dump(), "changed by themselves"));
    put(p, {{"Rock", {{"material", {{"color", "#0000ff"}}}}}});
    int blue = 0, red = 0;
    for (const Object* c : copies(p, "Wood")) {
        blue += c->scattered_from == get(p, "Rock").id && c->material == get(p, "Rock").material ? 1 : 0;
        red += c->name == own && !(c->material == get(p, "Rock").material) ? 1 : 0;
    }
    CHECK(blue == 4 && red == 1);
    put(p, {{"Rock", {{"make", {{"rock", 0.6}}}}}});
    const std::vector<const Object*> wood = copies(p, "Wood");
    CHECK(std::all_of(wood.begin(), wood.end(), [&](const Object* c) { return c->scattered_from != get(p, "Rock").id || c->mesh == get(p, "Rock").mesh; }));

    // Moved as one and scattered again; what hangs on a copy stays.
    run(p, "create_primitive", {{"shape", "box"}, {"name", "Nest"}, {"dimensions", {0.1, 0.1, 0.1}}, {"location", {1, 1, 3}}});
    run(p, "set_parent", {{"names", {"Nest"}}, {"parent", copies(p, "Wood")[0]->name}});
    const glm::vec3 nest = at(p, "Nest");
    put(p, {{"Wood", {{"make", {{"count", 12}}}}}});
    CHECK(p.scene().find_by_name("Nest") != nullptr && glm::distance(at(p, "Nest"), nest) < 1e-3f);
    run(p, "delete_objects", {{"names", {"Nest"}}});

    test::context = "scatters, refused and deleted";
    const std::size_t count = p.scene().objects().size();
    for (const json& bad : {json{{"scatter", "Tree"}}, json{{"scatter", "Nothing"}, {"over", "Ground"}, {"count", 3}}, json{{"scatter", "Tree"}, {"over", "Ground"}, {"count", 3}, {"size", 2}},
                            json{{"scatter", "Tree"}, {"rock", 1}, {"over", "Ground"}, {"count", 3}}}) {
        CHECK(!p.execute("apply_scene", {{"objects", {{"More", {{"make", bad}}}}}, {"capture", false}}).ok && p.scene().objects().size() == count);
    }
    CHECK(!p.execute("apply_scene", {{"objects", {{"Tree", {{"make", {{"scatter", "Rock"}, {"over", "Ground"}, {"count", 3}}}}}}}, {"capture", false}}).ok);
    put(p, {{"Wood", nullptr}});
    CHECK(p.scene().find_by_name("Wood") == nullptr && std::none_of(p.scene().objects().begin(), p.scene().objects().end(), [](const Object& o) { return o.scattered_from != 0; }));

    test::context = "a hidden source, and a file";
    put(p, {{"Pebbles", {{"make", {{"scatter", "Rock"}, {"over", "Ground"}, {"count", 8}, {"hide_source", true}}}}}});
    CHECK(!get(p, "Rock").visible && copies(p, "Pebbles").size() == 8 && copies(p, "Pebbles")[0]->visible);
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    CHECK(loaded.scene.find_by_name("Pebbles")->scatter && loaded.scene.find_by_name("Pebbles")->scatter->placed == 8);
    put(p, {{"Pebbles", {{"make", {{"count", 5}}}}}});
    CHECK(copies(p, "Pebbles").size() == 5);
    // A copy of the group is just an object.
    run(p, "duplicate_object", {{"name", "Pebbles"}, {"new_name", "Other"}});
    CHECK(!get(p, "Other").scatter);
}

void test_clips() {
    test::context = "clips in the document";
    CommandProcessor p;
    json clips = json::parse(R"({"Wave": {"length": 2, "tracks": {"Arm": [{"time": 0, "rotation": [0, 0, 0]}, {"time": 1, "rotation": [0, 40, 0], "interpolation": "linear"}, {"time": 2, "rotation": [0, 0, 0]}]},
                                 "plays": [{"start": 0, "repeat": 2, "speed": 1, "blend": 0}, {"start": 6, "repeat": 1, "speed": 2, "blend": 0}]}})");
    CommandResult r = put(p, {{"Arm", {{"make", {{"shape", "box"}, {"dimensions", {1, 0.2, 0.2}}}}, {"location", {0, 0, 1}}}}}, {{"clips", clips}});
    CHECK(r.data["clips"] == json({"Wave"}) && p.scene().clips().size() == 1 && get(p, "Arm").animation.plays.size() == 2 && near(p.scene().animation_end(), 7.0f));
    CHECK(near(posed(p.scene(), 3.0f).find_by_name("Arm")->transform.rotation.y, 40.0f, 0.1f));
    json doc = whole(p);
    if (doc["clips"] != clips) std::fprintf(stderr, "    %s\n", json::diff(clips, doc["clips"]).dump().c_str());
    CHECK(doc["clips"] == clips);
    CHECK(run(p, "apply_scene", {{"objects", doc["objects"]}, {"clips", doc["clips"]}, {"mode", "replace"}, {"capture", false}}).data.contains("message"));
    CommandProcessor q;
    run(q, "apply_scene", {{"objects", doc["objects"]}, {"clips", doc["clips"]}, {"capture", false}});
    CHECK(whole(q)["clips"] == doc["clips"]);
    // Only when it plays; then its keys; then away with it, all with undo.
    put(p, nullptr, {{"clips", {{"Wave", {{"plays", {{{"start", 1}, {"repeat", 1}}}}}}}}});
    CHECK(get(p, "Arm").animation.plays.size() == 1 && whole(p)["clips"]["Wave"]["tracks"] == clips["Wave"]["tracks"]);
    put(p, nullptr, {{"clips", {{"Wave", {{"length", 3}, {"tracks", {{"Arm", {{{"time", 0}, {"location", {0, 0, 1}}}, {{"time", 3}, {"location", {0, 0, 2}}}}}}}}}}}});
    CHECK(near(p.scene().clips()[0].length, 3.0f) && get(p, "Arm").animation.plays.size() == 1 && near(get(p, "Arm").animation.plays[0].length, 3.0f));
    put(p, nullptr, {{"clips", {{"Wave", nullptr}}}});
    CHECK(p.scene().clips().empty() && get(p, "Arm").animation.plays.empty());
    CHECK(p.execute("undo", json::object()).ok && p.scene().clips().size() == 1);
    for (const char* bad : {R"({"Wave": 1})", R"({"New": {"length": 1}})", R"({"New": {"tracks": {"Nobody": []}}})", R"({"New": {"tracks": {"Arm": [{"location": [0, 0, 0]}]}}})",
                            R"({"New": {"tracks": {"Arm": [{"time": -1, "location": [0, 0, 0]}]}}})", R"({"New": {"length": 1, "tracks": {"Arm": [{"time": 2, "location": [0, 0, 0]}]}}})",
                            R"({"New": {"tracks": {"Arm": [{"time": 1, "location": [0, 0]}]}}})", R"({"New": {"tracks": {"Arm": [{"time": 1, "color": 2}]}}})", R"({"Gone": null})",
                            R"({"New": {"tracks": {"Arm": [{"time": 0, "scale": [1, 1, 1]}, {"time": 1, "scale": [2, 2, 2]}]}, "plays": [{"start": 0, "speed": 0}]}})"}) {
        const CommandResult refused = p.execute("apply_scene", {{"clips", json::parse(bad)}, {"capture", false}});
        if (refused.ok) std::fprintf(stderr, "    not refused: %s\n", bad);
        CHECK(!refused.ok && p.scene().clips().size() == 1 && get(p, "Arm").animation.plays.size() == 1);
    }
}

void test_check() {
    test::context = "relations that do not hold";
    CommandProcessor p;
    put(p, {{"Table", {{"make", {{"shape", "box"}, {"dimensions", {1, 1, 0.7}}}}, {"on", "ground"}}}, {"Cup", {{"make", {{"shape", "cylinder"}, {"radius", 0.04}, {"depth", 0.1}}}, {"on", "Table"}}}});
    CHECK(ops::check_scene(p.scene()).issues.empty());
    Scene broken = p.scene();
    broken.find(get(p, "Cup").id)->transform.translation.x += 3.0f;
    broken.find(get(p, "Table").id)->transform.translation.z += 0.2f;
    const ops::SceneCheck check = ops::check_scene(broken);
    CHECK(std::count_if(check.issues.begin(), check.issues.end(), [](const ops::SceneIssue& i) { return i.kind == "broken_relation"; }) == 2);
    for (const ops::SceneIssue& i : check.issues) {
        if (i.kind == "broken_relation") CHECK(contains(i.message, "'Cup' is said to be on 'Table'") || contains(i.message, "is said to be on the ground, but is 20.0 cm above"));
    }
}

void test_help() {
    test::context = "tool_help";
    CommandProcessor p;
    CommandResult r = run(p, "tool_help", json::object());
    CHECK(r.data["tools"].size() == p.commands().size() && r.data["topics"].size() >= 15);
    for (const auto& [name, line] : r.data["tools"].items()) {
        const std::string text = line.get<std::string>();
        if (text.size() < 15 || text.size() > 170) std::fprintf(stderr, "    %s: %s\n", name.c_str(), text.c_str());
        CHECK(text.size() >= 15 && text.size() <= 170);
    }
    r = run(p, "tool_help", {{"tools", {"edit_faces", "set_keyframe"}}, {"topics", {"clips"}}});
    CHECK(r.data["tools"]["edit_faces"]["arguments"].contains("extrude") && r.data["tools"]["set_keyframe"]["required"].is_array());
    CHECK(contains(r.data["topics"]["clips"].get<std::string>(), "play_clip"));
    // Short: types in a few characters, and what several tools take alike once.
    const json box = run(p, "tool_help", {{"tools", {"create_primitive"}}}).data["tools"]["create_primitive"];
    CHECK(box["arguments"]["dimensions"].get<std::string>().rfind("([number x3]) ", 0) == 0);
    CHECK(box["arguments"]["shape"].get<std::string>().rfind("(box|cube|plane|", 0) == 0 && !box["arguments"].contains("expected_revision"));
    r = run(p, "tool_help", {{"tools", {"create_primitive", "create_extrusion", "create_primitive"}}});
    CHECK(r.data["tools"].size() == 2 && r.data["shared"].contains("material") && !r.data["tools"]["create_extrusion"]["arguments"].contains("material"));
    for (const char* tool : {"create_primitive", "create_extrusion"}) {
        json all = r.data["tools"][tool]["arguments"];
        for (const json& name : r.data["tools"][tool]["shared"]) all[name.get<std::string>()] = r.data["shared"][name.get<std::string>()];
        json properties = p.find(tool)->input_schema["properties"];
        properties.erase("expected_revision");
        CHECK(all.size() == properties.size());  // nothing is lost
        for (const auto& [name, schema] : properties.items()) CHECK(all.contains(name) && contains(all[name].get<std::string>(), schema.value("description", std::string())));
    }
    CHECK(run(p, "tool_help", {{"tools", {"apply_scene"}}}).data.dump().size() < 700);  // the tool list has it whole
    // Never longer than apps pass on; what did not fit is named, and asking on gets through it all.
    json ask = json::array();
    for (const CommandSpec& spec : p.commands()) ask.push_back(spec.name);
    const std::size_t every = ask.size();
    std::size_t got = 0;
    for (int calls = 0; !ask.empty() && calls < 10; ++calls) {
        r = run(p, "tool_help", {{"tools", ask}, {"topics", {"modeling", "layout"}}});
        CHECK(r.data.dump().size() < 46'000);
        got += r.data["tools"].size();
        ask = r.data.contains("left_out") ? r.data["left_out"]["tools"] : json::array();
    }
    CHECK(got == every && ask.empty());
    CHECK(!p.execute("tool_help", {{"tools", {"nothing"}}}).ok && !p.execute("tool_help", {{"topics", {"nothing"}}}).ok);
}

std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Slips an AI made in the test drives, taken as they were meant.
void test_meant() {
    test::context = "arguments as text";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "cube"}, {"size", "2"}, {"name", "Box"}, {"location", "[0, 0, 1]"}});
    CHECK(near(at(p, "Box").z, 1.0f));
    run(p, "raycast", {{"origin", "[0, 0, 20]"}});
    run(p, "get_scene", {{"names", "[\"Box\"]"}});
    run(p, "set_transform", {{"name", "Box"}, {"rotation", "[0, 0, 45]"}});
    CHECK(!p.execute("raycast", {{"origin", "over the box"}}).ok);
    CHECK(!p.execute("raycast", {{"origin", "[0, 0"}}).ok);
    run(p, "create_text", {{"text", "42"}, {"name", "7"}});  // text stays text
    CHECK(p.scene().find_by_name("7") != nullptr);
    run(p, "run_tools", {{"steps", {{{"tool", "raycast"}, {"arguments", {{"origin", "[0, 0, 20]"}}}}}}});

    test::context = "look_at within camera and light";
    put(p, {{"Eye", {{"camera", {{"lens", 35}, {"look_at", {0, 0, 1}}}}, {"location", {0, -8, 1}}}},
            {"Lamp", {{"light", {{"type", "spot"}, {"look_at", "Box"}}}, {"location", {0, 0, 6}}}}});
    const auto ahead = [&](const char* name) { return -glm::normalize(glm::vec3(p.scene().world_matrix(get(p, name))[2])); };
    CHECK(near(ahead("Eye").y, 1.0f));
    CHECK(near(ahead("Lamp").z, -1.0f));
    put(p, {{"Eye", {{"camera", {{"look_at", {8, -8, 1}}}}}}, {"Lamp", {{"light", {{"look_at", {5, 0, 6}}}}}}});
    CHECK(near(ahead("Eye").x, 1.0f));
    CHECK(near(ahead("Lamp").x, 1.0f));
    CHECK(near(get(p, "Eye").camera.lens, 35.0f));

    test::context = "a camera above the ground";
    put(p, {{"Hill", {{"make", {{"shape", "box"}, {"dimensions", {40, 40, 2}}}}, {"location", {0, 0, 0}}}},
            {"Walker", {{"camera", {{"lens", 28}, {"look_at", {0, 0, 2}}}}, {"on", "Hill"}, {"gap", 1.6}, {"location", {0, -12}}}},
            {"Bulb", {{"light", {{"type", "point"}}}, {"on", "ground"}, {"gap", 3}, {"location", {15, 0}}}}});
    CHECK(near(at(p, "Walker").z, 2.6f));
    CHECK(near(at(p, "Walker").y, -12.0f));
    CHECK(near(at(p, "Bulb").z, 3.0f));
    CHECK(near(entry(p, "Walker").value("gap", 0.0f), 1.6f));
    put(p, {{"Hill", {{"make", {{"dimensions", {40, 40, 6}}}}}}});
    CHECK(near(at(p, "Walker").z, 4.6f));
    const CommandResult none = p.execute("set_relations", {{"names", {"Walker"}}, {"on", "Hill"}});
    CHECK(!none.ok && contains(none.data.dump(), "gap"));

    test::context = "no pattern";
    put(p, {{"Plain", {{"make", {{"shape", "cube"}}}, {"material", {{"color", "#25272b"}, {"pattern", nullptr}}}}}});
    CHECK(get(p, "Plain").material.pattern == Pattern::None);
}

// Copies sink into a slope as far as what stands on it asks for, however wide they are above.
void test_sink() {
    test::context = "trees on a slope";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "plane"}, {"size", 60}, {"name", "Hill"}, {"rotation", {0, 20, 0}}});
    run(p, "create_primitive", {{"shape", "cylinder"}, {"radius", 0.2}, {"depth", 4}, {"name", "Tree"}, {"location", {90, 0, 2}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"radius", 2.5}, {"name", "Crown"}, {"location", {90, 0, 5}}});
    run(p, "set_parent", {{"names", {"Crown"}}, {"parent", "Tree"}});
    run(p, "create_primitive", {{"shape", "box"}, {"dimensions", {2, 2, 2}}, {"name", "Block"}, {"location", {80, 0, 1}}});
    run(p, "scatter_objects", {{"source", "Tree"}, {"target", "Hill"}, {"count", 12}, {"scale_range", {1, 1}}, {"seed", 3}});
    run(p, "scatter_objects", {{"source", "Block"}, {"target", "Hill"}, {"count", 6}, {"scale_range", {1, 1}}, {"seed", 4}, {"rotation_random", 0}});
    // Its foot's middle below the slope, straight down.
    const auto depth = [&](const Object& o, float half, float degrees) {
        const glm::vec3 at(p.scene().world_matrix(o)[3]);
        return -at.x * std::tan(glm::radians(degrees)) - (at.z - half);
    };
    const auto check = [&](float degrees) {
        int trees = 0, blocks = 0;
        const float slope = std::tan(glm::radians(degrees));
        for (const Object& o : p.scene().objects()) {
            if (o.name.rfind("Tree.", 0) == 0) {
                ++trees;
                const float d = depth(o, 2.0f, degrees);
                CHECK(d > 0.02f && d < 0.2f * slope + 0.01f);  // the trunk's radius, not the crown's
            } else if (o.name.rfind("Block.", 0) == 0) {
                ++blocks;
                CHECK(near(depth(o, 1.0f, degrees), 0.7f * slope, 0.02f));  // as before
            }
        }
        CHECK(trees > 5 && blocks > 2);
    };
    check(20.0f);
    run(p, "set_transform", {{"name", "Hill"}, {"rotation", {0, 30, 0}}});
    run(p, "add_modifier", {{"name", "Hill"}, {"type", "subdivision"}, {"levels", 1}, {"simple", true}});  // stands them anew
    check(30.0f);
}

// A problem is written out once, then counted, and told again if it comes back.
void test_told_once() {
    test::context = "problems told once";
    CommandProcessor p;
    const json view = {{"view", "perspective"}, {"width", 64}, {"height", 48}};
    const auto said = [](const CommandResult& r, const char* text) { return contains(r.data.value("warnings", json::array()).dump(), text); };
    p.add([] {  // stands in for the program's own, which draws
        CommandSpec c;
        c.name = "capture_view";
        c.input_schema = json::parse(R"({"type": "object", "properties": {"view": {"type": "string"}, "width": {"type": "integer"}, "height": {"type": "integer"}}})");
        c.read_only = true;
        c.run = [](Scene&, const json& args) { return CommandResult::success({{"view", args.value("view", "current")}, {"width", 64}, {"height", 48}}); };
        return c;
    }());
    run(p, "create_primitive", {{"shape", "box"}, {"dimensions", {2, 2, 2}}, {"name", "Crate"}, {"location", {0, 0, 1}}});
    run(p, "create_primitive", {{"shape", "cube"}, {"size", 0.2}, {"name", "Lost"}, {"location", {0, 0, 1}}});
    CommandResult r = run(p, "capture_view", view);
    CHECK(said(r, "'Lost' is completely inside") && !r.data.contains("known_problems"));
    r = run(p, "capture_view", view);
    CHECK(!r.data.contains("warnings") && contains(r.data.value("known_problems", ""), "1 named before is still there") &&
          contains(r.data.value("known_problems", ""), "'Lost'"));
    CHECK(run(p, "check_scene", json::object()).data["count"] == 1);  // still the whole list
    // A new one beside it is told, also with apply_scene's picture.
    r = run(p, "apply_scene", {{"objects", {{"Hidden", {{"make", {{"shape", "cube"}, {"size", 0.1}}}, {"location", {0.5, 0.5, 1.5}}}}}}});
    CHECK(said(r, "'Hidden' is completely inside") && !said(r, "'Lost'") && r.data.contains("known_problems"));
    // Mended, it is forgotten; back again, it is told again.
    run(p, "set_transform", {{"name", "Lost"}, {"location", {5, 0, 0.1}}});
    r = run(p, "capture_view", view);
    CHECK(!r.data.contains("warnings"));
    run(p, "undo", json::object());
    CHECK(said(run(p, "capture_view", view), "'Lost' is completely inside"));
    // Many known ones do not hide a new one.
    for (int i = 0; i < 12; ++i) run(p, "create_primitive", {{"shape", "cube"}, {"size", 0.05}, {"name", std::string("Bit ") + static_cast<char>('a' + i)}, {"location", {-0.8 + 0.13 * i, -0.5, 0.5}}});
    r = run(p, "capture_view", view);
    CHECK(r.data["warnings"].size() == 9 && said(r, "and 4 more"));
    r = run(p, "capture_view", view);
    CHECK(r.data["warnings"].size() == 4);
    CHECK(!run(p, "capture_view", view).data.contains("warnings"));
}

// The same about many copies of a thing is one warning, which does not crowd out the others.
void test_told_together() {
    test::context = "problems of copies told together";
    CommandProcessor p;
    run(p, "create_primitive", {{"shape", "box"}, {"dimensions", {8, 8, 2}}, {"name", "Block"}, {"location", {0, 0, 1}}});
    for (int i = 0; i < 60; ++i) {  // the second is named Leaf.001, and so on
        run(p, "create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"name", "Leaf"}, {"location", {-3.5 + 0.7 * (i % 10), -3.0 + 0.7 * (i / 10), 1.0}}});
    }
    run(p, "create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"name", "Pebble"}, {"location", {3.5, 3.5, 1.0}}});
    const json found = run(p, "check_scene", json::object()).data;
    CHECK(found["count"] == 61 && found["issues"].size() == 2);
    for (const json& issue : found["issues"]) {
        const bool leaves = issue["objects"][0].get<std::string>().rfind("Leaf", 0) == 0;
        const std::string message = issue["message"].get<std::string>();
        CHECK(leaves == issue.contains("times") && contains(message, "The same goes for 59 more like it: 'Leaf") == leaves);
        CHECK(!leaves || (issue["times"] == 60 && contains(message, " and 56 others")));
    }
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_told";
    std::filesystem::create_directories(dir);
    p.set_export_directory(dir);
    CommandResult r = run(p, "export_gltf", {{"path", "told_together.glb"}, {"overwrite", true}});
    CHECK(r.data["warnings"].size() == 2 && r.data["warnings"].dump().size() < 1200);
    // All of them count as told; a copy that is new is told by itself.
    r = run(p, "export_gltf", {{"path", "told_together.glb"}, {"overwrite", true}});
    CHECK(!r.data.contains("warnings") && contains(r.data.value("known_problems", ""), "61 named before"));
    run(p, "create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"name", "Leaf"}, {"location", {3.5, -3.5, 1.0}}});
    r = run(p, "export_gltf", {{"path", "told_together.glb"}, {"overwrite", true}});
    CHECK(r.data["warnings"].size() == 1 && contains(r.data["warnings"].dump(), "'Leaf.060'") && !contains(r.data["warnings"].dump(), "The same goes"));
    std::filesystem::remove_all(dir);
    // Numbers their maker gave them count too: "Stem 3" is one of "Stem".
    CommandProcessor n;
    run(n, "create_primitive", {{"shape", "box"}, {"dimensions", {2, 2, 2}}, {"name", "Block"}, {"location", {0, 0, 1}}});
    for (int i = 1; i <= 3; ++i) run(n, "create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"name", "Stem " + std::to_string(i)}, {"location", {0.3 * i, 0, 1}}});
    const json stems = run(n, "check_scene", json::object()).data;
    CHECK(stems["count"] == 3 && stems["issues"].size() == 1 && stems["issues"][0]["times"] == 3);
    // Names that end in other numbers are different things.
    CommandProcessor q;
    run(q, "create_primitive", {{"shape", "box"}, {"dimensions", {2, 2, 2}}, {"name", "Block"}, {"location", {0, 0, 1}}});
    run(q, "create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"name", "Part 1.5"}, {"location", {0.5, 0, 1}}});
    run(q, "create_primitive", {{"shape", "cube"}, {"size", 0.1}, {"name", "Part 1.6"}, {"location", {-0.5, 0, 1}}});
    CHECK(run(q, "check_scene", json::object()).data["issues"].size() == 2);
}

// Node materials and sculpted surfaces in the document and in folder saves.
void test_graphs_and_sculpting() {
    test::context = "node materials in the document";
    CommandProcessor p;
    const json brick = run(p, "get_material", {{"material", "brick"}}).data["graph"];
    put(p, {{"Wall", {{"make", {{"shape", "box"}, {"dimensions", {2, 0.2, 2}}}}, {"material", {{"graph", brick}}}, {"on", "ground"}}}});
    CHECK(get(p, "Wall").material.graph != nullptr);
    const json before = whole(p);
    CHECK(before["objects"]["Wall"]["material"].contains("graph"));
    // Given back, also as the whole scene, it is what is there; in an empty scene it makes the same.
    CHECK(put(p, before["objects"]).data.contains("message"));
    put(p, before["objects"], {{"mode", "replace"}});
    CHECK(get(p, "Wall").material.graph != nullptr && whole(p) == before);
    CommandProcessor q;
    put(q, before["objects"]);
    CHECK(whole(q) == before);
    // Something else about it changed: the graph stays. A preset takes its place.
    put(p, {{"Wall", {{"make", {{"dimensions", {3, 0.2, 2}}}}}}});
    CHECK(get(p, "Wall").material.graph != nullptr);
    put(p, {{"Copy", {{"make", {{"copy", "Wall"}}}, {"location", {0, 3}}}}});
    CHECK(get(p, "Copy").material.graph != nullptr);

    test::context = "sculpted in the document";
    put(p, {{"Head", {{"make", {{"shape", "uv_sphere"}, {"radius", 1}}}, {"location", {5, 0, 1}}}}});
    run(p, "sculpt", {{"name", "Head"}, {"strokes", {{{"tool", "raise"}, {"at", {5, -1, 1}}, {"radius", 0.4}, {"strength", 0.2}}}}});
    const auto mesh = get(p, "Head").mesh;
    const json shown = entry(p, "Head");
    CHECK(shown.contains("mesh") && !shown.contains("make"));
    put(p, {{"Head", {{"location", {6, 0, 1}}}}});
    CHECK(get(p, "Head").mesh == mesh);  // moved, not made again

    test::context = "both in a folder";
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "shapeword_kept_graph.shapeword";
    std::filesystem::remove_all(folder);
    run(p, "save_scene", {{"path", folder.string()}, {"folder", true}});
    CommandProcessor r;
    run(r, "open_scene", {{"path", folder.string()}});
    CHECK(get(r, "Wall").material.graph != nullptr && entry(r, "Wall")["material"] == entry(p, "Wall")["material"]);
    CHECK(get(r, "Head").mesh != nullptr && get(r, "Head").mesh->positions == mesh->positions);
    std::filesystem::remove_all(folder);
}

// Crowns of a dense forest grow into each other: only what runs into something else is a problem.
void test_forest_check() {
    test::context = "crowns in a forest";
    const auto said = [](const CommandProcessor& p, const char* name) {
        int count = 0;
        for (const ops::SceneIssue& issue : ops::check_scene(p.scene(), 100).issues) {
            if (issue.kind != "buried" && issue.kind != "intersecting") continue;
            count += name == nullptr || contains(issue.message, name) ? 1 : 0;
        }
        return count;
    };
    // Leafy crowns, and the solid ones of low-poly trees, which would be reported if they were not a forest's.
    for (const bool solid : {false, true}) {
        CommandProcessor p;
        put(p, {{"Ground", {{"make", {{"shape", "plane"}, {"size", 12}}}}},
                {"Oak", {{"make", {{"tree", solid ? "low_poly" : "round"}, {"height", 6}}}, {"location", {60, 0, 0}}}},
                {"Bush", {{"make", {{"tree", solid ? "low_poly" : "bush"}, {"height", solid ? 3 : 1}, {"seed", 7}}}, {"location", {70, 0, 0}}}},
                {"Trees", {{"make", {{"scatter", "Oak"}, {"over", "Ground"}, {"count", 40}, {"min_distance", 1.0}, {"keep_apart", false}, {"seed", 2}}}}},
                {"Bushes", {{"make", {{"scatter", "Bush"}, {"over", "Ground"}, {"count", 60}, {"min_distance", 0.4}, {"keep_apart", false}, {"seed", 5}}}}}});
        CHECK(said(p, nullptr) == 0);
        if (!solid) continue;
        // Not because nothing touches: the same shapes, no longer known for a forest, are full of it.
        Scene plain = p.scene();
        for (Object& o : plain.objects_for_update()) {
            o.scattered_from = 0;
            o.recipe = nullptr;
        }
        const std::size_t told = ops::check_scene(plain, 100).issues.size();
        std::printf("    a dense forest: 0 problems, %zu if it were not one\n", told);
        CHECK(told > 10);
    }
    // The same leafy plant twice in one place is told, though leaves are not searched for faces in one plane.
    {
        CommandProcessor p;
        put(p, {{"First", {{"make", {{"tree", "bush"}, {"height", 1}}}, {"location", {0, 0, 0}}}}});
        put(p, {{"Second", {{"make", {{"copy", "First"}}}, {"location", {0, 0, 0}}}}});
        const std::vector<ops::SceneIssue> issues = ops::check_scene(p.scene(), 100).issues;
        CHECK(std::count_if(issues.begin(), issues.end(), [](const ops::SceneIssue& issue) { return contains(issue.message, "same shape in the same place"); }) >= 1);
        put(p, {{"Second", {{"location", {0.7, 0, 0}}}}});
        CHECK(said(p, nullptr) == 0);
    }
    // Trees set down one by one may touch too; a thing among them that runs into one is told.
    CommandProcessor q;
    put(q, {{"A", {{"make", {{"tree", "round"}, {"height", 6}}}, {"location", {0, 0, 0}}}},
            {"B", {{"make", {{"tree", "round"}, {"height", 6}, {"seed", 4}}}, {"location", {0.8, 0, 0}}}}});
    CHECK(said(q, nullptr) == 0);
    put(q, {{"Hut", {{"make", {{"shape", "box"}, {"dimensions", {2.5, 2.5, 2.5}}}}, {"location", {0.3, 0, 4}}}}});
    CHECK(said(q, "'Hut'") > 0);
}

// Leaves lie against the crown they were scattered on; one that no longer belongs there is told.
void test_leaves_check() {
    test::context = "leaves on a crown";
    CommandProcessor p;
    const auto said = [&](const std::string& name) {
        int count = 0;
        for (const ops::SceneIssue& issue : ops::check_scene(p.scene(), 100).issues) {
            if (issue.kind == "buried" || issue.kind == "intersecting") count += contains(issue.message, name) ? 1 : 0;
        }
        return count;
    };
    // A crown the AI made itself: no tree by its recipe, with a dented surface.
    put(p, {{"Plant", {{"make", {{"shape", "cylinder"}, {"radius", 0.03}, {"depth", 0.8}}}, {"location", {0, 0, 0.4}}}},
            {"Crown", {{"make", {{"shape", "uv_sphere"}, {"radius", 0.3}}}, {"location", {0, 0, 0.9}}, {"parent", "Plant"},
                       {"modifiers", {{{"type", "displace"}, {"strength", 0.12}, {"size", 0.12}}}}}},
            {"Leaf", {{"make", {{"shape", "box"}, {"dimensions", {0.1, 0.16, 0.004}}}}, {"location", {4, 0, 0.5}}}}});
    run(p, "scatter_objects", {{"source", "Leaf"}, {"target", "Crown"}, {"count", 150}, {"max_slope", 180}, {"align_to_normal", true}, {"keep_apart", false}, {"seed", 3}});
    CHECK(said("'Leaf") == 0);
    // Without the link to their surface the same leaves are reported: it is not that none touch.
    Scene loose = p.scene();
    for (Object& o : loose.objects_for_update()) o.relations.clear();
    int found = 0;
    for (const ops::SceneIssue& issue : ops::check_scene(loose, 100).issues) {
        if (issue.kind != "buried" && issue.kind != "intersecting") continue;
        ++found;
    }
    std::printf("    leaves on a crown: 0 problems, %d if they were not rooted there\n", found);
    CHECK(found > 3);
    // Something else that runs into the crown still is.
    put(p, {{"Box", {{"make", {{"shape", "box"}, {"dimensions", {0.3, 0.3, 0.3}}}}, {"location", {0.2, 0, 0.9}}}}});
    CHECK(said("'Box'") > 0);
}

void test_folder_names() {
    test::context = "a folder scene refers by name";
    const std::filesystem::path work = std::filesystem::temp_directory_path() / "shapeword_kept_test";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    CommandProcessor p;
    p.set_export_directory(work);
    json scene = {{"Floor", {{"make", {{"shape", "box"}, {"dimensions", {6, 6, 0.1}}}}, {"location", {0, 0, -0.05}}}},
                  {"Rock", {{"make", {{"rock", 0.2}}}, {"location", {9, 9, 0}}}},
                  {"Rocks", {{"make", {{"scatter", "Rock"}, {"over", "Floor"}, {"count", 6}}}}},
                  {"Camera", {{"camera", {{"focus_on", "Lamp"}, {"fstop", 2}}}, {"frames", {"Lamp", "Table"}}}},
                  {"Table", {{"make", {{"furniture", "table"}}}, {"on", "Floor"}}},
                  {"Lamp", {{"make", {{"furniture", "table_lamp"}}}, {"on", "Table"}}},
                  {"Ball", {{"make", {{"shape", "sphere"}, {"radius", 0.05}}}, {"settle", true}, {"location", {0.3, 0, 1.5}}}}};
    put(p, scene, {{"clips", {{"Nod", {{"tracks", {{"Lamp", {{{"time", 0}, {"rotation", {0, 0, 0}}}, {{"time", 1}, {"rotation", {0, 10, 0}}}}}}}}}}}});
    run(p, "save_scene", {{"path", "room.shapeword"}, {"folder", true}});
    const std::filesystem::path file = work / "room.shapeword" / "scene.json";
    const std::string text = read(file);
    CHECK(contains(text, "\"target\": \"Table\"") && contains(text, "\"focus_object\": \"Lamp\""));
    CommandProcessor q;
    q.set_export_directory(work);
    run(q, "open_scene", {{"path", "room.shapeword"}});
    CHECK(whole(q) == whole(p) && copies(q, "Rocks").size() == 6);
    run(q, "save_scene", {{"path", "again.shapeword"}, {"folder", true}});
    CHECK(read(work / "again.shapeword" / "scene.json") == text);
    // One more object is lines of its own only: every line there was is still there.
    run(p, "create_primitive", {{"shape", "cone"}, {"name", "Another"}, {"location", {5, 5, 5}}});
    run(p, "save_scene", json::object());
    const std::string later = read(file);
    std::size_t kept = 0, lines = 0, from = 0;
    for (std::size_t start = 0; start < text.size();) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        const std::string line = text.substr(start, end - start) + "\n";
        const std::size_t found = later.find(line, from);
        ++lines;
        if (found != std::string::npos) {
            ++kept;
            from = found + line.size();
        }
        start = end + 1;
    }
    if (kept != lines) std::fprintf(stderr, "    %zu of %zu lines kept\n", kept, lines);
    CHECK(kept == lines);
    // A name that is not there is said, as after a merge that lost one side's object.
    std::string lost = text;
    lost.replace(lost.find("\"target\": \"Table\""), 17, "\"target\": \"Tabel\"");
    std::ofstream(file, std::ios::binary | std::ios::trunc) << lost;
    CommandProcessor broken;
    broken.set_export_directory(work);
    const CommandResult r = broken.execute("open_scene", {{"path", "room.shapeword"}});
    CHECK(!r.ok && contains(r.data.dump(), "Tabel"));
    std::filesystem::remove_all(work);
}

// A description that was not applied is kept, and only what was wrong in it is sent again.
void test_again() {
    test::context = "correcting a rejected description";
    CommandProcessor p;
    const auto apply = [&](json args) {
        args["capture"] = false;
        return p.execute("apply_scene", args);
    };
    const auto kept_as = [](const CommandResult& r) {
        const std::string text = r.data.value("kept", std::string());
        const std::size_t at = text.find("number ");
        CHECK(at != std::string::npos);
        return at == std::string::npos ? 0 : std::stoi(text.substr(at + 7));
    };
    const json room = {{"Floor", {{"make", {{"shape", "box"}, {"dimensions", {4, 4, 0.1}}}}, {"location", {0, 0, -0.05}}}},
                       {"Roof", {{"make", {{"shape", "box"}, {"dimensions", {1, 1, 0.2}}, {"color", "#aa3322"}}}, {"material", {{"bump", 0.5}, {"roughness", 0.8}}}, {"on", "Floor"}}}};
    CommandResult r = apply({{"objects", room}, {"environment", {{"sky", "sky"}}}});
    CHECK(!r.ok && contains(r.data["error"], "'bump'") && p.scene().objects().empty());
    const int first = kept_as(r);
    // Another agent's description is kept beside it.
    r = apply({{"objects", {{"Ball", {{"make", {{"shape", "uv_sphere"}, {"radius", 0.2}}}, {"on", "Flor"}}}}}});
    const int other = kept_as(r);
    CHECK(!r.ok && other != first);
    // A correction that is wrong too keeps its number, and a slip in its arguments does not get into what is kept.
    r = apply({{"again", first}, {"objects", {{"Roof", {{"material", {{"bump", 0.3}}}}}}}});
    CHECK(!r.ok && kept_as(r) == first);
    r = apply({{"again", first}, {"objekts", json::object()}});
    CHECK(!r.ok && kept_as(r) == first);
    // Written beside 'material' instead of in it, it means the same.
    r = apply({{"again", first}, {"objects", {{"Roof", {{"bump", 0.02}}}}}});
    CHECK(r.ok && !r.data.contains("kept") && p.undo_depth() == 1);
    const Object& roof = get(p, "Roof");
    CHECK(near(roof.material.bump, 0.02f) && near(roof.material.roughness, 0.8f) && near(roof.material.base_color.r, get(p, "Roof").material.base_color.r) && near(at(p, "Roof").z, 0.1f));
    CHECK(roof.material.base_color.r > roof.material.base_color.g && get(p, "Floor").mesh != nullptr && whole(p)["environment"]["sky"] == "sky");
    // Applied: it cannot be applied twice.
    r = apply({{"again", first}});
    CHECK(!r.ok && contains(r.data["error"], "no description is kept") && p.undo_depth() == 1);
    CHECK(apply({{"again", other}, {"objects", {{"Ball", {{"on", "Floor"}}}}}}).ok && near(at(p, "Ball").z, 0.2f));
    for (const json& bad : {json("x"), json(0), json(-3), json(1.5), json(999)}) CHECK(!apply({{"again", bad}}).ok);

    test::context = "taking things out, and other ways to make it";
    r = apply({{"objects", {{"Box", {{"make", {{"shape", "box"}, {"text", "x"}}}, {"colour", "red"}}}, {"Gone", nullptr}, {"Lamp", {{"light", {{"type", "area"}, {"powr", 5}, {"look_at", "Roof"}}}, {"location", {0, 0, 3}}}},
                            {"Stone", {{"make", {{"rock", 0.3}, {"faceted", "no"}}}, {"material", "granit"}, {"location", {1, 1}}}}}}, {"lights", 3}});
    CHECK(!r.ok);
    const int many = kept_as(r);
    r = apply({{"again", many}, {"lights", nullptr}, {"objects", {{"Box", {{"make", {{"text", nullptr}}}, {"colour", nullptr}}}, {"Gone", nullptr}, {"Lamp", {{"light", {{"powr", nullptr}, {"power", 40}}}, {"look_at", "Ball"}}},
                                               {"Stone", {{"make", {{"shape", "cone"}, {"radius", 0.1}, {"depth", 0.3}}}, {"material", "stone"}}}}}});
    if (!r.ok) std::fprintf(stderr, "    %s\n", r.data.dump().c_str());
    CHECK(r.ok && near(get(p, "Lamp").light.power, 40.0f) && p.scene().find_by_name("Gone") == nullptr && p.scene().find_by_name("Box") != nullptr);
    CHECK(entry(p, "Stone")["make"].value("shape", "") == "cone");

    test::context = "after a dry run, and inside run_tools";
    r = apply({{"objects", {{"Ball", {{"location", {1, 0}}}}}}, {"dry_run", true}});
    CHECK(r.ok && near(at(p, "Ball").x, 0.0f));
    CHECK(apply({{"again", kept_as(r)}, {"dry_run", false}}).ok && near(at(p, "Ball").x, 1.0f));
    CHECK(!apply({{"objects", {{"Ball", {{"location", {1, 0}}}}}}}).data.contains("kept"));  // nothing to change is no mistake
    const auto step = [](const json& args) { return json{{"steps", json::array({json{{"tool", "apply_scene"}, {"arguments", args}}})}}; };
    r = p.execute("run_tools", step({{"objects", {{"Ball", {{"material", {{"bump", 7}}}}}}}, {"capture", false}}));
    CHECK(!r.ok);
    CHECK(run(p, "run_tools", step({{"again", kept_as(r)}, {"objects", {{"Ball", {{"material", {{"bump", 0.01}}}}}}}})).ok && near(get(p, "Ball").material.bump, 0.01f));
    r = p.execute("run_tools", step({{"objects", {{"Ball", {{"location", {0, 1}}}}}}, {"light", 1}, {"capture", false}}));
    CHECK(!r.ok && contains(r.data["error"], "nothing was run"));
    CHECK(apply({{"again", kept_as(r)}, {"light", nullptr}}).ok && near(at(p, "Ball").y, 1.0f));

    test::context = "every wrong material and field is named at once";
    json many_wrong = json::object();
    for (int i = 0; i < 8; ++i) many_wrong["B" + std::to_string(i)] = {{"make", {{"shape", "cube"}}}, {"location", {i, 9, 1}}, {"material", {{"bump", 3}}}};
    std::string error = apply({{"objects", many_wrong}}).data["error"];
    CHECK(contains(error, "'B0': 'bump'") && contains(error, "'B5': 'bump'") && !contains(error, "'B6'") && contains(error, "and 2 more") && p.scene().find_by_name("B0") == nullptr);
    error = apply({{"objects", {{"Ball", {{"colour", 1}}}, {"Box", {{"material", "oak"}}}, {"Roof", {{"sise", 1}}}}}}).data["error"];
    CHECK(contains(error, "'colour'") && contains(error, "'sise'") && !contains(error, "'Box'") && error.find("nothing was changed") == error.rfind("nothing was changed"));

    test::context = "only the last few are kept";
    const int old = kept_as(apply({{"objects", {{"Ball", 5}}}}));
    for (int i = 0; i < 8; ++i) CHECK(!apply({{"objects", {{"Ball", 5}}}}).ok);
    CHECK(contains(apply({{"again", old}}).data["error"], "no description is kept"));
    CHECK(kept_as(apply({{"again", old + 8}})) == old + 8);
}

}  // namespace

void run_kept_tests() {
    test_again();
    test_frames();
    test_settle();
    test_scatter_entry();
    test_clips();
    test_check();
    test_help();
    test_meant();
    test_sink();
    test_told_once();
    test_told_together();
    test_graphs_and_sculpting();
    test_forest_check();
    test_leaves_check();
    test_folder_names();
}
