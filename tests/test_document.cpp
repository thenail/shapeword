// The scene document: apply_scene, get_scene_document, changes made on an older revision, and folder scenes.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) { return r.data.value("error", ""); }
bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }
bool near(float a, float b, float tolerance = 2e-3f) { return std::abs(a - b) <= tolerance; }

const Object& get(const CommandProcessor& p, const char* name) {
    static const Object none;
    const Object* o = p.scene().find_by_name(name);
    CHECK(o != nullptr);
    return o ? *o : none;
}
bool there(const CommandProcessor& p, const char* name) { return p.scene().find_by_name(name) != nullptr; }
Bounds bounds(const CommandProcessor& p, const char* name) { return p.scene().world_bounds(get(p, name)); }
CommandResult apply(CommandProcessor& p, const char* objects, json more = json::object()) {
    more["objects"] = json::parse(objects);
    CommandResult r = p.execute("apply_scene", more);
    if (!r.ok) std::fprintf(stderr, "    apply_scene: %s\n", error_of(r).c_str());
    return r;
}
std::string refused(CommandProcessor& p, const char* objects, json more = json::object()) {
    more["objects"] = json::parse(objects);
    const auto revision = p.revision();
    const std::size_t count = p.scene().objects().size();
    const CommandResult r = p.execute("apply_scene", more);
    CHECK(!r.ok && p.revision() == revision && p.scene().objects().size() == count);
    return error_of(r);
}
json document(CommandProcessor& p, json args = json::object()) {
    const CommandResult r = p.execute("get_scene_document", args);
    CHECK(r.ok);
    return r.data;
}
// Applying what a scene says of itself changes nothing, and in an empty scene makes the same one.
void check_round_trip(CommandProcessor& p) {
    json doc = document(p);
    const json args = {{"objects", doc["objects"]}, {"environment", doc["environment"]}, {"mode", "replace"}};
    const auto revision = p.revision();
    CommandResult r = p.execute("apply_scene", args);
    if (!r.ok || r.data.contains("changed")) std::fprintf(stderr, "    again: %s\n", r.data.dump().c_str());
    CHECK(r.ok && !r.data.contains("changed") && !r.data.contains("created") && !r.data.contains("deleted") && p.revision() == revision);
    CommandProcessor q;
    r = q.execute("apply_scene", args);
    if (!r.ok) std::fprintf(stderr, "    anew: %s\n", error_of(r).c_str());
    CHECK(r.ok);
    const json made = document(q);
    if (made["objects"] != doc["objects"]) std::fprintf(stderr, "    differs: %s\n", json::diff(doc["objects"], made["objects"]).dump().c_str());
    CHECK(made["objects"] == doc["objects"] && made["environment"] == doc["environment"]);
}

constexpr const char* kRoom = R"({
    "Vase": {"make": {"lathe": [[0, 0], [0.05, 0], [0.07, 0.1], [0.03, 0.22]]}, "material": {"color": "#2f5d8a", "roughness": 0.2}, "on": "Table", "at": [0.3, 0.5]},
    "Table": {"make": {"furniture": "table", "dimensions": [1.4, 0.8, 0.75]}, "material": "walnut", "on": "Floor", "location": [0, 1]},
    "Floor": {"make": {"shape": "box", "dimensions": [5, 4, 0.1]}, "material": "oak", "location": [0, 0, -0.05]},
    "Lamp": {"light": {"type": "area", "power": 60, "size": 0.5}, "location": [1, -1, 2.5], "look_at": "Table"},
    "Camera A": {"camera": {"lens": 35, "fstop": 2.8, "focus_on": "Vase"}, "location": [3, -3, 1.6], "look_at": "Vase"}
})";

void test_create() {
    test::context = "a room in one call, in any order";
    CommandProcessor p;
    const CommandResult r = apply(p, kRoom, {{"environment", {{"sky", "sky"}, {"exposure", 0.5}}}});
    CHECK(r.ok && r.data["created"].size() == 5 && r.data["placed"].contains("Vase"));
    CHECK(near(bounds(p, "Table").min.z, 0.0f) && near(bounds(p, "Table").max.z, 0.75f) && near(bounds(p, "Vase").min.z, 0.75f));
    CHECK(near(bounds(p, "Table").center().y, 1.0f) && near(get(p, "Vase").material.roughness, 0.2f));
    CHECK(get(p, "Camera A").camera.focus_object == get(p, "Vase").id && p.scene().active_camera() == &get(p, "Camera A"));
    CHECK(near(p.scene().environment().exposure, 0.5f));
    check_round_trip(p);

    test::context = "a taller table in one call";
    const CommandResult taller = apply(p, R"({"Table": {"make": {"dimensions": [1.6, 0.9, 0.95]}}})");
    CHECK(taller.ok && taller.data["changed"] == json({"Table"}) && taller.data["followed"].dump().find("Vase") != std::string::npos);
    CHECK(near(bounds(p, "Vase").min.z, 0.95f));
    check_round_trip(p);
    CHECK(p.execute("undo").ok && near(bounds(p, "Vase").min.z, 0.75f));
    CHECK(p.execute("undo").ok && p.scene().objects().empty());
    CHECK(p.execute("redo").ok && p.scene().objects().size() >= 5);
}

void test_changes() {
    test::context = "changes to what stands";
    CommandProcessor p;
    CHECK(apply(p, kRoom).ok);
    const float x = bounds(p, "Vase").center().x;
    CHECK(apply(p, R"({"Vase": {"color": "#ff0000"}})").ok);
    CHECK(near(get(p, "Vase").material.base_color.r, 1.0f) && near(get(p, "Vase").material.roughness, 0.2f) && near(bounds(p, "Vase").center().x, x));
    CHECK(apply(p, R"({"Vase": {"on": null, "location": [2, 0, 1]}})").ok);
    CHECK(get(p, "Vase").relations.empty() && near(get(p, "Vase").transform.translation.z, 1.0f));
    CHECK(apply(p, R"({"Vase": {"on": "Floor", "location": [2, 0.5]}})").ok);
    CHECK(near(bounds(p, "Vase").min.z, 0.0f) && near(get(p, "Vase").transform.translation.y, 0.5f));
    CHECK(apply(p, R"({"Vase": null, "Lamp": {"visible": false}})").ok && !there(p, "Vase") && !get(p, "Lamp").visible);
    check_round_trip(p);

    test::context = "nothing to do, and only trying";
    const auto revision = p.revision();
    CommandResult r = apply(p, R"({"Lamp": {"visible": false}})");
    CHECK(r.ok && r.data.contains("message") && p.revision() == revision);
    r = apply(p, R"({"Ball": {"make": {"shape": "uv_sphere", "radius": 0.2}, "on": "Table"}, "Lamp": null})", {{"dry_run", true}});
    CHECK(r.ok && r.data["created"] == json({"Ball"}) && r.data.contains("dry_run") && !there(p, "Ball") && there(p, "Lamp") && p.revision() == revision);
    r = p.execute("run_tools", {{"steps", {{{"tool", "apply_scene"}, {"arguments", {{"dry_run", true}, {"objects", {{"Lamp", nullptr}}}}}}}}});
    CHECK(r.ok && there(p, "Lamp"));

    test::context = "replace";
    r = apply(p, R"({"Table": {"make": {"furniture": "table"}, "on": "ground"}})", {{"mode", "replace"}});
    CHECK(r.ok && !there(p, "Floor") && !there(p, "Camera A") && there(p, "Table") && get(p, "Table").relations.size() == 1);
    check_round_trip(p);
}

void test_relations_and_copies() {
    test::context = "relations of new objects hold";
    CommandProcessor p;
    CHECK(apply(p, R"({
        "Wall": {"make": {"shape": "box", "dimensions": [4, 0.1, 2.5]}, "on": "ground", "location": [0, 2]},
        "Sofa": {"make": {"furniture": "sofa"}, "on": "ground", "against": {"object": "Wall", "side": "-y"}},
        "Side table": {"make": {"furniture": "table", "dimensions": [0.5, 0.5, 0.5]}, "on": "ground", "beside": {"object": "Sofa", "side": "+x", "gap": 0.1}}
    })").ok);
    CHECK(near(bounds(p, "Sofa").max.y, bounds(p, "Wall").min.y, 0.01f));
    CHECK(near(bounds(p, "Side table").min.x - bounds(p, "Sofa").max.x, 0.1f, 0.01f));
    CHECK(get(p, "Sofa").relations.size() == 2 && get(p, "Side table").relations.size() == 2);
    CHECK(apply(p, R"({"Wall": {"location": [0, 3]}})").ok && near(bounds(p, "Sofa").max.y, bounds(p, "Wall").min.y, 0.01f));
    check_round_trip(p);

    test::context = "a part that carried it moves up";
    CHECK(apply(p, R"({"Mug": {"make": {"shape": "cylinder", "radius": 0.04, "depth": 0.1}, "on": "Side table"},
                       "Handle": {"make": {"shape": "box", "dimensions": [0.02, 0.01, 0.05]}, "parent": "Mug", "location": [0.05, 0, -0.06]}})").ok);
    CHECK(near(bounds(p, "Handle").min.z, 0.5f) && bounds(p, "Mug").min.z > 0.51f);
    CHECK(apply(p, R"({"Handle": {"location": [0.05, 0, 0]}})").ok && near(bounds(p, "Mug").min.z, 0.5f));
    CHECK(apply(p, R"({"Handle": {"location": [0.05, 0, -0.06]}})").ok && near(bounds(p, "Handle").min.z, 0.5f));
    CHECK(p.execute("delete_objects", {{"names", {"Handle"}}}).ok && near(bounds(p, "Mug").min.z, 0.5f));

    test::context = "a pane held by its corners is not hidden";
    {
        CommandProcessor q;
        CHECK(apply(q, R"({"Frame": {"make": {"extrusion": [[-1, -1], [1, -1], [1, 1], [-1, 1]], "height": 0.06, "holes": [[[-0.9, -0.9], [-0.05, -0.9], [-0.05, 0.9], [-0.9, 0.9]], [[0.05, -0.9], [0.9, -0.9], [0.9, 0.9], [0.05, 0.9]]]}},
                           "Pane": {"make": {"shape": "box", "dimensions": [1.9, 1.9, 0.01]}, "material": "glass"},
                           "Block": {"make": {"shape": "cube", "size": 2}, "location": [9, 0, 0]}, "Pea": {"make": {"shape": "sphere", "radius": 0.1}, "location": [9, 0, 0]}})").ok);
        const std::string found = q.execute("check_scene", json::object()).data.dump();
        CHECK(!contains(found, "'Pane' is completely inside") && contains(found, "'Pea' is completely inside"));
    }

    test::context = "copies";
    CHECK(apply(p, R"({"Chair": {"make": {"furniture": "chair"}, "material": "oak", "on": "ground", "location": [-3, 0]},
                       "Chair 2": {"make": {"copy": "Chair"}, "on": "ground", "location": [-3, -1]},
                       "Table 2": {"make": {"copy": "Side table", "dimensions": [1, 0.5, 0.5]}, "on": "ground", "location": [-3, -3]}})").ok);
    CHECK(near(bounds(p, "Chair 2").size().z, bounds(p, "Chair").size().z) && near(bounds(p, "Chair 2").center().y, bounds(p, "Chair").center().y - 1.0f, 0.01f));
    CHECK(near(bounds(p, "Table 2").size().x, 1.0f, 0.01f) && near(bounds(p, "Table 2").size().z, 0.5f, 0.01f));
    check_round_trip(p);
    CHECK(contains(refused(p, R"({"A": {"make": {"copy": "B"}}, "B": {"make": {"copy": "A"}}})"), "nothing was changed"));
}

void test_shapes() {
    test::context = "modifiers, edits, children and motion";
    CommandProcessor p;
    CHECK(apply(p, R"({
        "Block": {"make": {"shape": "box", "dimensions": [2, 1, 1]}, "on": "ground", "modifiers": [{"type": "boolean", "object": "Drill"}, {"type": "bevel", "width": 0.02}]},
        "Drill": {"make": {"shape": "cylinder", "radius": 0.2, "depth": 3}, "location": [0.5, 0, 0.5]},
        "House": {"make": {"shape": "box", "dimensions": [3, 3, 2]}, "on": "ground", "location": [6, 0], "rotation": [0, 0, 30],
                  "edits": [{"facing": "up", "extrude": 1, "scale": 0.5}]},
        "Door": {"make": {"shape": "box", "dimensions": [0.8, 0.05, 1.6]}, "parent": "House", "location": [0, -1.52, -0.2]},
        "Ball": {"make": {"shape": "sphere", "radius": 0.2}, "location": [0, -3, 0.2],
                 "animation": {"keys": [{"time": 0, "location": [0, -3, 0.2]}, {"time": 1, "location": [2, -3, 0.2], "interpolation": "linear"}]}},
        "Eye": {"camera": {}, "location": [0, -8, 2], "animation": {"track": "Ball"}}
    })").ok);
    CHECK(!get(p, "Drill").visible && get(p, "Block").modifiers.size() == 2 && get(p, "Block").modifiers[0].error.empty());
    CHECK(near(bounds(p, "House").max.z, 3.0f, 0.01f) && get(p, "Door").parent == get(p, "House").id);
    CHECK(near(bounds(p, "Door").min.z, 0.0f, 0.01f));
    CHECK(get(p, "Ball").animation.location.size() == 2 && get(p, "Eye").animation.track == get(p, "Ball").id);
    check_round_trip(p);
    CHECK(apply(p, R"({"House": {"make": {"dimensions": [4, 3, 2.5]}}})").ok && near(bounds(p, "House").max.z, 3.5f, 0.01f));
    CHECK(apply(p, R"({"Block": {"modifiers": null}, "Ball": {"animation": null}})").ok);
    CHECK(get(p, "Block").modifiers.empty() && get(p, "Ball").animation.location.empty());

    test::context = "the kind named again keeps the rest";
    CHECK(apply(p, R"({"Slab": {"make": {"extrusion": [[0, 0], [1, 0], [1, 1], [0, 1]], "height": 0.7}, "location": [0, 20, 0]}, "Post": {"make": {"shape": "box", "dimensions": [0.2, 0.2, 3]}, "location": [3, 20, 0]}})").ok);
    CHECK(apply(p, R"({"Slab": {"make": {"extrusion": [[0, 0], [2, 0], [2, 1], [0, 1]]}}, "Post": {"make": {"shape": "box", "bevel": 0.02}}})").ok);
    CHECK(near(bounds(p, "Slab").size().z, 0.7f) && near(bounds(p, "Slab").size().x, 2.0f) && near(bounds(p, "Post").size().z, 3.0f));
    CHECK(apply(p, R"({"Post": {"make": {"shape": "cylinder", "radius": 0.5}}})").ok && near(bounds(p, "Post").size().x, 1.0f, 0.01f));

    test::context = "parts of furniture and trees";
    CHECK(apply(p, R"({"Oak": {"make": {"tree": "round", "height": 4}, "on": "ground", "location": [0, 9]},
                       "Reading lamp": {"make": {"furniture": "floor_lamp"}, "on": "ground", "location": [-5, 0]}})").ok);
    check_round_trip(p);
    std::string part;
    for (const Object& o : p.scene().objects()) {
        if (!o.recipe_part.empty() && o.type == ObjectType::Mesh) part = o.name;
    }
    CHECK(!part.empty());
    CHECK(p.execute("apply_scene", {{"objects", {{part, {{"material", {{"color", "#ff0000"}}}}}}}}).ok);
    CHECK(near(get(p, part.c_str()).material.base_color.r, 1.0f) && document(p)["objects"].contains(part));
    check_round_trip(p);
}

void test_errors() {
    test::context = "mistakes change nothing";
    CommandProcessor p;
    CHECK(apply(p, kRoom).ok);
    CHECK(contains(refused(p, R"({"New": {"make": {"shape": "box"}}, "Vase": {"colour": "red"}})"), "colour"));
    CHECK(contains(refused(p, R"({"Vase": {"dimensions": [1, 1, 1]}})"), "inside 'make'"));
    CHECK(contains(refused(p, R"({"Nothing": {"material": "oak"}})"), "no such object"));
    CHECK(contains(refused(p, R"({"Nothing": null})"), "no such object"));
    CHECK(contains(refused(p, R"({"Box": {"make": {"shape": "box", "dimensionz": [1, 1, 1]}}})"), "'Box'"));
    CHECK(contains(refused(p, R"({"Box": {"make": {"shape": "box", "text": "x"}}})"), "two kinds"));
    CHECK(!refused(p, R"({"Box": {"make": {"shape": "box"}, "on": "Nowhere"}})").empty());
    CHECK(!refused(p, R"({"Table": {"on": "Vase"}})").empty());
    CHECK(!refused(p, R"({"Table": 5})").empty() && !refused(p, R"({"": {"make": {"shape": "box"}}})").empty());
    CHECK(!refused(p, R"({"Table": {"location": [1, "a"]}})").empty() && !refused(p, R"({"Table": {"modifiers": 3}})").empty());
    CHECK(!refused(p, R"({"Vase": null})", {{"mode", "other"}}).empty());
    CHECK(!p.execute("apply_scene", {{"mode", "replace"}}).ok && !p.execute("apply_scene", json::object()).ok);
    CHECK(!p.execute("apply_scene", {{"environment", {{"sky", "purple"}}}}).ok);

    test::context = "reading part of it";
    const json some = document(p, {{"names", {"Vase"}}, {"solved", true}});
    CHECK(some["objects"].size() == 1 && some["objects"]["Vase"]["on"].is_string() && near(some["objects"]["Vase"]["solved"]["min"][2].get<float>(), 0.75f));
    CHECK(some["objects"]["Vase"].value("location", json({0, 0})).size() == 2);
}

void test_merge() {
    test::context = "two agents, different objects";
    CommandProcessor p;
    CHECK(apply(p, kRoom).ok);
    const auto known = p.revision();
    CHECK(p.execute("set_material", {{"names", {"Vase"}}, {"color", "#00ff00"}}).ok);
    CHECK(p.execute("set_material", {{"names", {"Floor"}}, {"color", "#0000ff"}, {"expected_revision", known}}).ok);
    CommandResult r = p.execute("set_material", {{"names", {"Vase"}}, {"color", "#ff0000"}, {"expected_revision", known}});
    CHECK(!r.ok && contains(error_of(r), "'Vase'") && !contains(error_of(r), "Floor") && near(get(p, "Vase").material.base_color.g, 1.0f));
    CHECK(r.data["revision"] == p.revision());

    // The table under it grows: the vase only follows, which is no quarrel with its new color.
    r = p.execute("apply_scene", {{"objects", {{"Table", {{"make", {{"dimensions", {1.4, 0.8, 1.0}}}}}}}}, {"expected_revision", known}});
    CHECK(r.ok && near(bounds(p, "Vase").min.z, 1.0f));
    r = p.execute("delete_objects", {{"names", {"Vase"}}, {"expected_revision", known}});
    CHECK(!r.ok && contains(error_of(r), "'Vase'") && there(p, "Vase"));
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Mine"}, {"location", {0, 0, 9}}, {"expected_revision", known}}).ok);

    test::context = "the surroundings, undo and what cannot be merged";
    const auto then = p.revision();
    CHECK(p.execute("set_environment", {{"exposure", 1}}).ok);
    r = p.execute("set_environment", {{"exposure", -1}, {"expected_revision", then}});
    CHECK(!r.ok && contains(error_of(r), "environment") && near(p.scene().environment().exposure, 1.0f));
    CHECK(!p.execute("undo", {{"expected_revision", then}}).ok);
    const auto before_undo = p.revision();
    CHECK(p.execute("undo").ok);
    CHECK(!p.execute("set_environment", {{"exposure", 2}, {"expected_revision", before_undo}}).ok);
    CHECK(!p.execute("set_environment", {{"exposure", 2}, {"expected_revision", p.revision() + 5}}).ok);
}

void write(const std::filesystem::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; }
std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void test_folder() {
    test::context = "a scene as a folder";
    const std::filesystem::path work = std::filesystem::temp_directory_path() / "shapeword_document_test";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    CommandProcessor p;
    p.set_export_directory(work);
    CHECK(apply(p, kRoom).ok);
    CommandResult r = p.execute("save_scene", {{"path", "room.shapeword"}, {"folder", true}});
    if (!r.ok) std::fprintf(stderr, "    save: %s\n", error_of(r).c_str());
    CHECK(r.ok && r.data["folder"] == true);
    const std::filesystem::path room = work / "room.shapeword", assets = room / "assets";
    const auto count = [&] { return std::distance(std::filesystem::directory_iterator(assets), std::filesystem::directory_iterator()); };
    CHECK(std::filesystem::is_regular_file(room / "scene.json") && count() > 0);
    const std::string text = read(room / "scene.json");
    const auto files = count();

    CommandProcessor q;
    q.set_export_directory(work);
    CHECK(q.execute("open_scene", {{"path", "room.shapeword"}}).ok);
    CHECK(document(q) == document(p) && q.scene().objects().size() == p.scene().objects().size());

    // A new color is a small change to the text and to no other file; saving again keeps it a folder.
    CHECK(apply(p, R"({"Vase": {"color": "#ff0000"}})").ok);
    CHECK(p.execute("save_scene").ok && count() == files);
    const std::string later = read(room / "scene.json");
    CHECK(later != text && std::count(later.begin(), later.end(), '\n') == std::count(text.begin(), text.end(), '\n'));
    write(assets / "notes.txt", "mine");
    CHECK(apply(p, R"({"Vase": null})").ok && p.execute("save_scene").ok);
    CHECK(count() < files + 1 && read(assets / "notes.txt") == "mine");  // unused assets go, other files stay

    test::context = "a folder and a file do not take each other's place";
    CHECK(!p.execute("save_scene", {{"path", "room.shapeword"}, {"folder", false}, {"overwrite", true}}).ok);
    CHECK(p.execute("save_scene", {{"path", "one.shapeword"}}).ok);
    CHECK(!p.execute("save_scene", {{"path", "one.shapeword"}, {"folder", true}, {"overwrite", true}}).ok);
    std::filesystem::create_directories(work / "photos.shapeword");
    write(work / "photos.shapeword" / "a.txt", "mine");
    CHECK(!p.execute("save_scene", {{"path", "photos.shapeword"}, {"folder", true}, {"overwrite", true}}).ok);

    test::context = "damaged folders";
    const std::string good = read(room / "scene.json");
    const auto opens = [&](const std::string& with) {
        write(room / "scene.json", with);
        CommandProcessor other;
        other.set_export_directory(work);
        const CommandResult opened = other.execute("open_scene", {{"path", "room.shapeword"}});
        CHECK(opened.ok || other.scene().objects().empty());
        return opened.ok;
    };
    const auto swapped = [&](const std::string& from, const std::string& to) {
        std::string s = good;
        const std::size_t at = s.find(from);
        CHECK(at != std::string::npos);
        return at == std::string::npos ? s : s.replace(at, from.size(), to);
    };
    CHECK(opens(good));
    CHECK(!opens("") && !opens("[]") && !opens(good.substr(0, good.size() / 2)) && !opens("<<<<<<< HEAD\n" + good));
    const std::size_t at = good.find("\"asset\": \"") + 10;
    const std::string name = good.substr(at, 32);
    CHECK(!opens(swapped(name, "../../../../../../secret.txt")) && !opens(swapped(name, std::string(32, '0'))) && !opens(swapped(name, "")));
    CHECK(!opens(swapped("\"count\": ", "\"count\": 9999999")));
    CHECK(!opens(swapped("\"asset\": \"" + name + "\"", "\"offset\": 0")));
    CHECK(opens(good));
    const std::string bytes = read(assets / name);
    write(assets / name, bytes.substr(0, bytes.size() / 2));
    CHECK(!opens(good));
    std::filesystem::remove_all(work);
}

}  // namespace

void run_document_tests() {
    test_create();
    test_changes();
    test_relations_and_copies();
    test_shapes();
    test_errors();
    test_merge();
    test_folder();
}
