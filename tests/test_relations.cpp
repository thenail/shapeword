// Relations: objects stay on, beside and against each other when either changes.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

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
Bounds bounds(const CommandProcessor& p, const char* name) { return p.scene().world_bounds(get(p, name)); }
bool listed(const CommandResult& r, const char* key, const std::string& part) {
    if (!r.data.contains(key)) return false;
    return std::any_of(r.data[key].begin(), r.data[key].end(), [&](const json& t) { return contains(t.get<std::string>(), part); });
}
void box(CommandProcessor& p, const char* name, json size, json location) {
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", name}, {"dimensions", size}, {"location", location}}).ok);
}
CommandResult relate(CommandProcessor& p, const char* name, json arguments) {
    arguments["names"] = {name};
    CommandResult r = p.execute("set_relations", arguments);
    if (!r.ok) std::printf("    set_relations: %s\n", error_of(r).c_str());
    return r;
}
CommandResult move(CommandProcessor& p, const char* name, json arguments) {
    arguments["name"] = name;
    return p.execute("set_transform", arguments);
}
CommandResult resize(CommandProcessor& p, const char* name, json size) {
    return p.execute("set_recipe", {{"name", name}, {"arguments", {{"dimensions", size}}}});
}

void test_on() {
    test::context = "standing on something";
    CommandProcessor p;
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}}).ok);
    box(p, "Vase", {0.1, 0.1, 0.3}, {0.4, 0.2, 2});
    box(p, "Flower", {0.05, 0.05, 0.2}, {0.4, 0.2, 3});
    CHECK(p.execute("place_on", {{"names", {"Vase", "Flower"}}}).ok);
    CHECK(near(bounds(p, "Vase").min.z, 0.75f) && near(bounds(p, "Flower").min.z, 1.05f));

    // The gate: a taller table is one call, and what stands on it, and on that, comes along.
    CommandResult r = resize(p, "Table", {1.6, 0.9, 0.95});
    CHECK(r.ok && r.data["followed"] == json({"Vase", "Flower"}));
    CHECK(near(bounds(p, "Vase").min.z, 0.95f) && near(bounds(p, "Flower").min.z, 1.25f));
    CHECK(near(bounds(p, "Vase").center().x, 0.4f) && near(bounds(p, "Vase").center().y, 0.2f));
    CHECK(p.execute("undo").ok && near(bounds(p, "Vase").min.z, 0.75f) && near(bounds(p, "Flower").min.z, 1.05f));

    // Moved and turned: they keep their place on it.
    CHECK(move(p, "Table", {{"location", {3, 1, 0}}, {"rotation", {0, 0, 90}}}).ok);
    CHECK(near(bounds(p, "Vase").center().x, 2.8f) && near(bounds(p, "Vase").center().y, 1.4f) && near(bounds(p, "Vase").min.z, 0.75f));
    CHECK(near(get(p, "Vase").transform.rotation.z, 90.0f, 0.1f));
    CHECK(near(bounds(p, "Flower").center().x, 2.8f) && near(bounds(p, "Flower").min.z, 1.05f));

    // The thing itself changes: it still stands on it.
    CHECK(resize(p, "Vase", {0.1, 0.1, 0.6}).ok);
    CHECK(near(bounds(p, "Vase").min.z, 0.75f) && near(bounds(p, "Flower").min.z, 1.35f));

    // A smaller table: kept from falling off.
    CHECK(p.execute("set_transform", {{"name", "Table"}, {"location", {0, 0, 0}}, {"rotation", {0, 0, 0}}}).ok);
    CHECK(near(bounds(p, "Vase").center().x, 0.4f));
    CHECK(resize(p, "Table", {0.6, 0.9, 0.75}).ok);
    CHECK(near(bounds(p, "Vase").max.x, 0.3f, 5e-3f) && near(bounds(p, "Vase").min.z, 0.75f));

    // By hand: sideways on the table keeps it on it, up or away ends it, and says so.
    r = move(p, "Vase", {{"location", {0, 0, get(p, "Vase").transform.translation.z}}});
    CHECK(r.ok && !r.data.contains("relations_ended") && get(p, "Vase").relations.size() == 1);
    r = move(p, "Vase", {{"location", {5, 0, get(p, "Vase").transform.translation.z}}});
    CHECK(r.ok && listed(r, "relations_ended", "off 'Table'") && get(p, "Vase").relations.empty());
    CHECK(near(bounds(p, "Vase").center().x, 5.0f));
    r = move(p, "Flower", {{"location", {5, 0, 4}}});
    CHECK(r.ok && listed(r, "relations_ended", "no longer kept on 'Vase'") && near(get(p, "Flower").transform.translation.z, 4.0f));

    // keep: false is for once only.
    CHECK(p.execute("place_on", {{"names", {"Flower"}}, {"keep", false}}).ok && get(p, "Flower").relations.empty());

    // On the ground.
    box(p, "Crate", {1, 1, 1}, {8, 0, 3});
    CHECK(p.execute("place_on", {{"names", {"Crate"}}}).ok && near(bounds(p, "Crate").min.z, 0.0f));
    CHECK(resize(p, "Crate", {1, 1, 3}).ok && near(bounds(p, "Crate").min.z, 0.0f) && near(bounds(p, "Crate").max.z, 3.0f));
}

void test_shelf() {
    test::context = "a book on a shelf";
    CommandProcessor p;
    CHECK(p.execute("create_furniture", {{"kind", "bookcase"}, {"name", "Bookcase"}}).ok);
    const Bounds b = bounds(p, "Bookcase");
    box(p, "Book", {0.03, 0.1, 0.12}, {0, b.center().y, b.min.z + 0.55 * b.size().z});
    CHECK(p.execute("place_on", {{"names", {"Book"}}}).ok);
    const float height = bounds(p, "Book").min.z / b.size().z;
    CHECK(height > 0.1f && height < 0.9f);
    const glm::vec3 size = b.size();
    CHECK(resize(p, "Bookcase", {size.x, size.y, size.z * 1.07f}).ok);
    CHECK(near(bounds(p, "Book").min.z / bounds(p, "Bookcase").size().z, height, 0.02f));  // on the same shelf, not on top
    // Tall enough to get another shelf: on one of them still, touching it.
    CHECK(resize(p, "Bookcase", {size.x, size.y, size.z * 1.3f}).ok);
    CHECK(bounds(p, "Book").max.z < 0.9f * bounds(p, "Bookcase").max.z && bounds(p, "Book").min.z > 0.2f);
    const float stands = bounds(p, "Book").min.z;
    CHECK(p.execute("place_on", {{"names", {"Book"}}}).ok && near(bounds(p, "Book").min.z, stands));
}

void test_places() {
    test::context = "relations across the floor";
    CommandProcessor p;
    box(p, "Wall", {6, 0.2, 3}, {0, 3, 1.5});
    box(p, "Side wall", {0.2, 6, 3}, {3, 0, 1.5});
    box(p, "Sofa", {2, 0.8, 0.8}, {0.5, 0, 0.4});
    CHECK(relate(p, "Sofa", {{"on", "ground"}, {"against", "Wall"}}).ok);
    CHECK(near(bounds(p, "Sofa").max.y, 2.9f) && near(bounds(p, "Sofa").center().x, 0.5f) && near(bounds(p, "Sofa").min.z, 0.0f));
    box(p, "Lamp", {0.3, 0.3, 1.5}, {-4, -4, 5});
    CHECK(relate(p, "Lamp", {{"on", "ground"}, {"beside", {{"object", "Sofa"}, {"side", "-x"}, {"gap", 0.1}}}}).ok);
    CHECK(near(bounds(p, "Lamp").max.x, -0.6f) && near(bounds(p, "Lamp").center().y, 2.5f));

    // Moving the wall moves the sofa and the lamp with it.
    CommandResult r = move(p, "Wall", {{"location", {0, 4, 1.5}}});
    CHECK(r.ok && r.data["followed"].size() == 2);
    CHECK(near(bounds(p, "Sofa").max.y, 3.9f) && near(bounds(p, "Lamp").center().y, 3.5f));
    CHECK(resize(p, "Sofa", {3, 0.8, 0.8}).ok && near(bounds(p, "Lamp").max.x, -1.1f));

    // A corner, a spot and an edge of a table, between two things, facing.
    CHECK(relate(p, "Sofa", {{"against", {{{"object", "Wall"}, {"side", "-y"}}, {{"object", "Side wall"}, {"side", "-x"}}}}}).ok);
    CHECK(near(bounds(p, "Sofa").max.y, 3.9f) && near(bounds(p, "Sofa").max.x, 2.9f));
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}, {"dimensions", {2, 1, 0.7}}}).ok);
    box(p, "Cup", {0.1, 0.1, 0.1}, {9, 9, 9});
    CHECK(relate(p, "Cup", {{"on", "Table"}, {"at", {0.25, 0.75}}}).ok);
    CHECK(near(bounds(p, "Cup").center().x, -0.5f) && near(bounds(p, "Cup").center().y, 0.25f) && near(bounds(p, "Cup").min.z, 0.7f));
    CHECK(move(p, "Table", {{"rotation", {0, 0, 180}}}).ok);
    CHECK(near(bounds(p, "Cup").center().x, 0.5f) && near(bounds(p, "Cup").center().y, -0.25f));
    CHECK(relate(p, "Cup", {{"at", "+y"}, {"nudge", {0, -0.05, 0}}}).ok);
    CHECK(near(bounds(p, "Cup").max.y, 0.45f) && near(bounds(p, "Cup").center().x, 0.0f));
    CHECK(resize(p, "Table", {2, 2, 0.7}).ok && near(bounds(p, "Cup").max.y, 0.95f));
    box(p, "Rug", {1, 1, 0.01}, {0, 0, 0.005});
    CHECK(relate(p, "Rug", {{"between", {"Table", "Sofa"}}}).ok);
    CHECK(near(bounds(p, "Rug").center().x, 0.7f) && near(bounds(p, "Rug").center().y, 1.75f));
    CHECK(p.execute("create_furniture", {{"kind", "chair"}, {"name", "Chair"}, {"location", {-3, 0, 0}}}).ok);
    CHECK(relate(p, "Chair", {{"facing", "Table"}}).ok);
    CHECK(near(get(p, "Chair").transform.rotation.z, 90.0f, 0.2f));  // its front, -Y, toward +X
    CHECK(move(p, "Table", {{"location", {-3, 5, 0}}}).ok && near(std::abs(get(p, "Chair").transform.rotation.z), 180.0f, 0.2f));

    // Shown as they are given.
    const json shown = p.execute("get_scene", {{"names", {"Cup"}}}).data["objects"][0]["relations"];
    CHECK(shown["on"] == "Table" && shown["at"] == "+y" && shown["nudge"].size() == 3);

    // Refused, with nothing changed.
    const auto revision = p.revision();
    r = p.execute("set_relations", {{"names", {"Table"}}, {"beside", "Cup"}});
    CHECK(!r.ok && contains(error_of(r), "itself placed by"));
    r = p.execute("set_relations", {{"names", {"Sofa"}}, {"beside", {{"object", "Table"}, {"side", "+x"}}}});
    CHECK(!r.ok && contains(error_of(r), "cannot be both against 'Side wall' and beside 'Table'"));
    r = p.execute("set_relations", {{"names", {"Cup"}}, {"on", "Nothing"}});
    CHECK(!r.ok && contains(error_of(r), "no object named"));
    r = p.execute("set_relations", {{"names", {"Rug"}}, {"at", {0.5, 0.5}}});
    CHECK(!r.ok && contains(error_of(r), "has neither"));
    r = p.execute("set_relations", {{"names", {"Rug"}}, {"against", {{"object", "Wall"}, {"face", "x"}}}});
    CHECK(!r.ok && contains(error_of(r), "unknown key"));
    r = p.execute("set_parent", {{"names", {"Table"}}, {"parent", "Cup"}});
    CHECK(!r.ok && contains(error_of(r), "before the other"));
    CHECK(p.revision() == revision);

    // Removing one leaves it where it is; deleting what it relates to too.
    const glm::vec3 at = get(p, "Cup").transform.translation;
    r = p.execute("delete_objects", {{"names", {"Table"}}});
    CHECK(r.ok && listed(r, "relations_ended", "'Cup' was on 'Table'"));
    CHECK(glm::length(get(p, "Cup").transform.translation - at) < 1e-5f && get(p, "Cup").relations.empty());
    CHECK(relate(p, "Lamp", {{"remove", {"beside"}}}).ok && get(p, "Lamp").relations.size() == 1);
}

void test_inside_and_tilt() {
    test::context = "inside and leaning";
    CommandProcessor p;
    CHECK(p.execute("create_lathe", {{"name", "Bowl"}, {"location", {1, 1, 0}},
                                     {"profile", {{0, 0}, {0.3, 0}, {0.3, 0.3}, {0.27, 0.3}, {0.27, 0.05}, {0, 0.05}}}}).ok);
    box(p, "Die", {0.1, 0.1, 0.1}, {0, 0, 5});
    CHECK(relate(p, "Die", {{"inside", "Bowl"}}).ok);
    CHECK(near(bounds(p, "Die").min.z, 0.05f) && near(bounds(p, "Die").center().x, 1.0f));
    CHECK(move(p, "Bowl", {{"location", {4, 1, 1}}}).ok && near(bounds(p, "Die").min.z, 1.05f) && near(bounds(p, "Die").center().x, 4.0f));
    box(p, "Solid", {1, 1, 1}, {-3, 0, 0.5});
    const CommandResult r = p.execute("set_relations", {{"names", {"Die"}}, {"inside", "Solid"}});
    CHECK(!r.ok && contains(error_of(r), "does not fit inside"));

    // Leaning is made anew each time, not added to the last.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Ramp"}, {"dimensions", {4, 4, 0.2}}, {"rotation", {0, 20, 0}}, {"location", {0, 9, 3}}}).ok);
    box(p, "Sign", {0.4, 0.4, 0.4}, {0, 9, 9});
    CHECK(relate(p, "Sign", {{"on", "Ramp"}, {"tilt", true}}).ok);
    CHECK(near(get(p, "Sign").transform.rotation.y, 20.0f, 0.2f));
    CHECK(move(p, "Ramp", {{"rotation", {0, 10, 0}}}).ok && near(get(p, "Sign").transform.rotation.y, 10.0f, 0.2f));
    CHECK(move(p, "Ramp", {{"rotation", {0, 0, 0}}}).ok && near(get(p, "Sign").transform.rotation.y, 0.0f, 0.2f));
    CHECK(near(bounds(p, "Sign").min.z, 3.1f, 5e-3f));
}

void test_other_tools() {
    test::context = "relations from other tools";
    CommandProcessor p;
    for (int i = 0; i < 4; ++i) box(p, ("Chair " + std::to_string(i)).c_str(), {0.5, 0.5, 1}, {i * 2, 0, 0.5});
    const json chairs = {"Chair 0", "Chair 1", "Chair 2", "Chair 3"};
    CHECK(p.execute("distribute_objects", {{"names", chairs}, {"axis", "x"}, {"gap", 0.3}}).ok);
    CHECK(resize(p, "Chair 1", {1, 0.5, 1}).ok);
    CHECK(near(bounds(p, "Chair 1").min.x - bounds(p, "Chair 0").max.x, 0.3f) && near(bounds(p, "Chair 3").min.x - bounds(p, "Chair 2").max.x, 0.3f));
    box(p, "Table", {1, 1, 1}, {0, 5, 0.5});
    CHECK(p.execute("align_objects", {{"names", {"Chair 0"}}, {"axes", {"y"}}, {"side", "center"}, {"to", "Table"}}).ok);
    CHECK(move(p, "Table", {{"location", {0, 7, 0.5}}}).ok && near(bounds(p, "Chair 0").center().y, 7.0f));

    // With a parent: a group moves as one.
    box(p, "Cup", {0.1, 0.1, 0.1}, {0, 7, 3});
    CHECK(p.execute("place_on", {{"names", {"Cup"}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Cup"}}, {"parent", "Table"}}).ok);
    CHECK(get(p, "Cup").relations.size() == 1);
    CommandResult r = move(p, "Table", {{"location", {3, 7, 0.5}}});
    CHECK(r.ok && near(bounds(p, "Cup").center().x, 3.0f) && near(bounds(p, "Cup").min.z, 1.0f));
    CHECK(resize(p, "Table", {1, 1, 2}).ok && near(bounds(p, "Cup").min.z, 1.5f));

    // Copies: on the same table they stay on it, elsewhere they are free.
    CHECK(p.execute("duplicate_object", {{"name", "Cup"}, {"new_name", "Cup 2"}}).ok && get(p, "Cup 2").relations.size() == 1);
    CHECK(p.execute("duplicate_object", {{"name", "Cup"}, {"new_name", "Cup 3"}, {"location", {4, 4, 4}}}).ok && get(p, "Cup 3").relations.empty());

    // A hole cut where a thing stands: it is solved from the shape after the cut.
    box(p, "Slab", {2, 2, 1}, {0, -5, 0.5});
    box(p, "Ball", {0.4, 0.4, 0.4}, {0, -5, 4});
    CHECK(p.execute("place_on", {{"names", {"Ball"}}}).ok && near(bounds(p, "Ball").min.z, 1.0f));
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Cutter"}, {"dimensions", {1, 1, 1}}, {"location", {0, -5, 1}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Slab"}, {"type", "boolean"}, {"object", "Cutter"}, {"operation", "difference"}}).ok);
    CHECK(near(bounds(p, "Ball").min.z, 0.5f));
}

void test_files_and_speed() {
    test::context = "relations in scene files";
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "shapeword_relations.shapeword";
    {
        CommandProcessor p;
        CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}}).ok);
        box(p, "Vase", {0.1, 0.1, 0.3}, {0.4, 0.2, 2});
        CHECK(p.execute("place_on", {{"names", {"Vase"}}}).ok);
        CHECK(p.execute("save_scene", {{"path", path.string()}, {"overwrite", true}}).ok);
    }
    {
        CommandProcessor p;
        box(p, "Other", {1, 1, 1}, {0, 0, 0});  // has the id the table gets
        CHECK(p.execute("open_scene", {{"path", path.string()}}).ok);
        CHECK(near(bounds(p, "Vase").min.z, 0.75f) && get(p, "Vase").relations.size() == 1);
        CHECK(resize(p, "Table", {1.6, 0.9, 0.95}).ok && near(bounds(p, "Vase").min.z, 0.95f));
    }
    // Damaged: the vase on itself. Refused, not solved forever.
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const auto at = bytes.find("\"target\":0");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) {
        bytes.replace(at, 10, "\"target\":1");
        std::ofstream(path, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        CommandProcessor p;
        CHECK(contains(error_of(p.execute("open_scene", {{"path", path.string()}})), "loop"));
    }
    std::error_code error;
    std::filesystem::remove(path, error);

    // The gate: after a change to one object in a room of 200, everything is in place in 50 ms.
    test::context = "solving a room of 200";
    CommandProcessor p;
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}, {"dimensions", {12, 12, 0.7}}}).ok);
    json names = json::array();
    for (int i = 0; i < 199; ++i) {
        const std::string name = "Thing " + std::to_string(i);
        CHECK(p.execute("create_primitive", {{"shape", i % 2 ? "cylinder" : "uv_sphere"}, {"name", name}, {"radius", 0.2},
                                             {"location", {(i % 15) * 0.7 - 5, (i / 15) * 0.7 - 5, 2}}}).ok);
        names.push_back(name);
    }
    CHECK(p.execute("place_on", {{"names", names}, {"onto", "Table"}}).ok);
    double moving = 1e9, resizing = 1e9;
    const auto timed = [](double& best, const auto& run) {
        const auto start = std::chrono::steady_clock::now();
        const CommandResult r = run();
        best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        CHECK(r.ok && !r.data.contains("warnings") && r.data["followed"].size() == 21);
    };
    for (int i = 0; i < 3; ++i) {
        timed(moving, [&] { return move(p, "Table", {{"location", {0, 0, 0.1 * (i + 1)}}}); });
        timed(resizing, [&] { return resize(p, "Table", {12, 12, 0.8 + 0.1 * i}); });
    }
    std::printf("    199 things on a table: moved %.1f ms, made taller %.1f ms\n", moving, resizing);
    CHECK(near(bounds(p, "Thing 7").min.z, 1.3f) && near(bounds(p, "Thing 198").min.z, 1.3f));
#ifdef NDEBUG
    CHECK(moving < 50.0 && resizing < 50.0);
#endif
}

}  // namespace

void run_relation_tests() {
    test_on();
    test_shelf();
    test_places();
    test_inside_and_tilt();
    test_other_tools();
    test_files_and_speed();
}
