// Relations: objects stay on, beside and against each other when either changes.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/scene_query.hpp"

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

// ---- Scattered copies ----

std::vector<const Object*> copies_in(const CommandProcessor& p, const char* group) {
    std::vector<const Object*> out;
    const ObjectId id = get(p, group).id;
    for (const Object& o : p.scene().objects()) {
        if (o.parent == id) out.push_back(&o);
    }
    return out;
}
glm::vec3 at(const CommandProcessor& p, const Object& o) { return glm::vec3(p.scene().world_matrix(o)[3]); }

// How many copies do not stand on the ground as they should: their lowest point at its height below their
// origin, or sunk in (on a slope) by less than half their height.
int out_of_place(CommandProcessor& p, const char* group, const char* ground) {
    int wrong = 0;
    const ops::SceneGeometry surface(p.scene(), [&](const Object& o) { return o.name == ground; });
    for (const Object* o : copies_in(p, group)) {
        const glm::vec3 where = at(p, *o);
        const Bounds b = p.scene().world_bounds(*o);
        const auto hit = surface.cast({where.x, where.y, 1000.0f}, {0, 0, -1}, 2000.0f);
        if (!hit || b.min.z > hit->point.z + 2e-3f || b.min.z < hit->point.z - 0.5f * b.size().z - 2e-3f) ++wrong;
    }
    return wrong;
}

void hills(CommandProcessor& p, float strength = 1.2f) {
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Hills"}, {"size", 40}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Hills"}, {"type", "subdivision"}, {"levels", 5}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Hills"}, {"type", "displace"}, {"strength", strength}, {"size", 8}, {"seed", 3}}).ok);
}
CommandResult raise(CommandProcessor& p, float strength) {
    const std::string name = get(p, "Hills").modifiers.back().name;
    CommandResult r = p.execute("set_modifier", {{"name", "Hills"}, {"modifier", name}, {"strength", strength}});
    if (!r.ok) std::printf("    set_modifier: %s\n", error_of(r).c_str());
    return r;
}
void trunk_and_crown(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Pine"}, {"radius", 0.15}, {"depth", 1}, {"location", {0, 0, 50.5}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cone"}, {"name", "Needles"}, {"radius", 0.6}, {"depth", 2}, {"location", {0, 0, 52}}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Needles"}}, {"parent", "Pine"}}).ok);
}

void test_scattered() {
    test::context = "scattered copies follow the hills";
    CommandProcessor p;
    hills(p);
    trunk_and_crown(p);
    CommandResult r = p.execute("scatter_objects", {{"source", "Pine"}, {"target", "Hills"}, {"count", 100}, {"scale_range", {0.6, 1.4}}, {"hide_source", true}, {"group", "Forest"}});
    CHECK(r.ok && r.data["placed"] == 100 && !r.data.contains("followed"));
    const std::vector<const Object*> before = copies_in(p, "Forest");
    CHECK(before.size() == 100 && out_of_place(p, "Forest", "Hills") == 0);
    CHECK(std::all_of(before.begin(), before.end(), [](const Object* o) { return o->relations.size() == 1 && o->relations[0].rooted; }));
    std::vector<glm::vec3> was;
    for (const Object* o : before) was.push_back(at(p, *o));

    // The gate: higher hills are one call, and every tree stands on them at its own spot.
    r = raise(p, 3.0f);
    CHECK(r.ok && r.data["followed"] == json::array({"100 scattered copies in 'Forest'"}) && !r.data.contains("relations_ended"));
    CHECK(out_of_place(p, "Forest", "Hills") == 0);
    std::vector<const Object*> now = copies_in(p, "Forest");
    bool same_spot = true, crown = true;
    float highest = 0.0f;
    for (std::size_t i = 0; i < now.size(); ++i) {
        const glm::vec3 here = at(p, *now[i]);
        same_spot = same_spot && near(here.x, was[i].x) && near(here.y, was[i].y);
        highest = std::max(highest, std::abs(here.z - was[i].z));
    }
    for (const Object& o : p.scene().objects()) {
        if (o.name.rfind("Needles.", 0) == 0) crown = crown && near(glm::length(at(p, o) - at(p, *p.scene().find(o.parent))), 1.5f * p.scene().find(o.parent)->transform.scale.x);
    }
    CHECK(same_spot && crown && highest > 0.3f);
    CHECK(p.execute("undo").ok && near(at(p, *copies_in(p, "Forest")[7]).z, was[7].z, 1e-5f));

    // There and back: they stand as they stood, so nothing creeps.
    CHECK(raise(p, 3.0f).ok && raise(p, 1.2f).ok);
    now = copies_in(p, "Forest");
    float crept = 0.0f;
    for (std::size_t i = 0; i < now.size(); ++i) crept = std::max(crept, glm::distance(at(p, *now[i]), was[i]));
    std::printf("    crept %.5f m after raising and lowering the hills\n", crept);
    CHECK(crept < 1e-3f);

    // Something else changes: nothing to say about them.
    CHECK(!move(p, "Pine", {{"location", {5, 5, 70}}}).data.contains("followed"));

    test::context = "scattered copies follow a moved, turned and resized ground";
    const glm::vec3 first = at(p, *copies_in(p, "Forest")[0]);
    CHECK(move(p, "Hills", {{"location", {10, 0, 2}}, {"rotation", {0, 0, 90}}}).ok);
    glm::vec3 here = at(p, *copies_in(p, "Forest")[0]);
    CHECK(near(here.x, 10.0f - first.y) && near(here.y, first.x) && near(here.z, first.z + 2.0f) && out_of_place(p, "Forest", "Hills") == 0);
    CHECK(move(p, "Hills", {{"location", {0, 0, 0}}, {"rotation", {0, 0, 0}}, {"scale", {2, 2, 1}}}).ok);
    here = at(p, *copies_in(p, "Forest")[0]);
    CHECK(near(here.x, 2.0f * first.x, 5e-3f) && near(here.y, 2.0f * first.y, 5e-3f) && out_of_place(p, "Forest", "Hills") == 0);
    CHECK(p.execute("undo").ok && p.execute("undo").ok);

    test::context = "scattered copies moved by hand";
    std::string name = copies_in(p, "Forest")[3]->name;
    glm::vec3 spot = at(p, get(p, name.c_str()));
    // Beside where it was: it stands on the ground there. Off it, or up in the air: its own again.
    r = move(p, name.c_str(), {{"location", {spot.x * 0.5, spot.y * 0.5, spot.z}}});
    CHECK(r.ok && out_of_place(p, "Forest", "Hills") == 0 && get(p, name.c_str()).relations.size() == 1);
    r = move(p, name.c_str(), {{"location", {100, 0, get(p, name.c_str()).transform.translation.z}}});
    CHECK(r.ok && listed(r, "relations_ended", "moved off 'Hills'") && get(p, name.c_str()).relations.empty());
    name = copies_in(p, "Forest")[4]->name;
    spot = at(p, get(p, name.c_str()));
    r = move(p, name.c_str(), {{"location", {spot.x, spot.y, spot.z + 4}}});
    CHECK(r.ok && listed(r, "relations_ended", "was moved") && near(at(p, get(p, name.c_str())).z, spot.z + 4));
    CHECK(p.execute("undo").ok && p.execute("undo").ok && p.execute("undo").ok);
    // The whole forest aside: over the hills there.
    CHECK(move(p, "Forest", {{"location", {0.7, 0.4, 0}}}).ok);
    CHECK(copies_in(p, "Forest").size() == 100);
    int off = 0;
    for (const Object* o : copies_in(p, "Forest")) off += o->relations.empty() ? 1 : 0;
    CHECK(out_of_place(p, "Forest", "Hills") <= off && off < 15);
    CHECK(p.execute("undo").ok);

    test::context = "ground smaller than the scatter, or gone";
    r = p.execute("set_recipe", {{"name", "Hills"}, {"arguments", {{"size", 30}}}});
    if (!r.ok) std::printf("    set_recipe: %s\n", error_of(r).c_str());
    CHECK(r.ok && listed(r, "warnings", "nothing of 'Hills' under them"));
    CHECK(p.execute("undo").ok);
    r = p.execute("delete_objects", {{"names", {"Hills"}}});
    CHECK(r.ok && r.data["relations_ended"] == json::array({"100 scattered copies stood on 'Hills', which is gone: they stay where they are"}));
    CHECK(near(glm::distance(at(p, *copies_in(p, "Forest")[0]), was[0]), 0.0f));
    CHECK(p.execute("undo").ok);

    test::context = "two agents and a forest";
    const auto known = p.revision();
    CHECK(p.execute("scatter_objects", {{"source", "Pine"}, {"target", "Hills"}, {"count", 40}, {"avoid_objects", false}, {"group", "More"}}).ok);
    const std::string modifier = get(p, "Hills").modifiers.back().name;
    r = p.execute("set_modifier", {{"name", "Hills"}, {"modifier", modifier}, {"strength", 2}, {"expected_revision", known}});
    CHECK(r.ok && out_of_place(p, "More", "Hills") == 0 && r.data["followed"].size() == 2);
}

void test_scattered_displaced() {
    test::context = "rough rocks of many sizes";
    // Displacement is in meters whatever a copy's size, so each has its own shape and its own bottom.
    for (const bool lean : {false, true}) {
        CommandProcessor p;
        hills(p);
        box(p, "Rock", {0.8, 0.6, 0.45}, {0, 0, 50});
        CHECK(p.execute("add_modifier", {{"name", "Rock"}, {"type", "subdivision"}, {"levels", 2}}).ok);
        CHECK(p.execute("add_modifier", {{"name", "Rock"}, {"type", "displace"}, {"strength", 0.08}, {"size", 0.3}}).ok);
        CHECK(p.execute("scatter_objects", {{"source", "Rock"}, {"target", "Hills"}, {"count", 60}, {"align_to_normal", lean}, {"scale_range", {0.4, 1.6}}, {"group", "Rocks"}}).ok);
        const std::vector<const Object*> rocks = copies_in(p, "Rocks");
        CHECK(rocks.size() == 60 && std::none_of(rocks.begin(), rocks.end(), [](const Object* o) { return o->relations.empty(); }));
        const CommandResult r = raise(p, 3.0f);
        CHECK(r.ok && r.data["followed"] == json::array({"60 scattered copies in 'Rocks'"}));
        if (!lean) CHECK(out_of_place(p, "Rocks", "Hills") == 0);
    }
}

void test_scattered_leaning() {
    test::context = "leaves all around a ball";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Crown"}, {"radius", 1}, {"location", {0, 0, 3}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Leaf"}, {"size", 0.05}, {"location", {0, 0, -5}}}).ok);
    CHECK(p.execute("scatter_objects", {{"source", "Leaf"}, {"target", "Crown"}, {"count", 300}, {"max_slope", 180}, {"align_to_normal", true},
                                        {"uncovered_only", false}, {"avoid_objects", false}, {"keep_apart", false}, {"group", "Leaves"}}).ok);
    // On a ball twice the size each is where it was, seen from the middle, under it and on its sides too.
    std::vector<glm::vec3> was;
    int below = 0, kept = 0;
    for (const Object* o : copies_in(p, "Leaves")) {
        was.push_back(at(p, *o) - glm::vec3(0, 0, 3));
        below += was.back().z < -0.3f ? 1 : 0;
        kept += o->relations.empty() ? 0 : 1;
    }
    CHECK(below > 60 && kept == 300);
    const auto wrong = [&](float radius) {
        int count = 0;
        const std::vector<const Object*> leaves = copies_in(p, "Leaves");
        for (std::size_t i = 0; i < leaves.size(); ++i) {
            const glm::vec3 out = at(p, *leaves[i]) - glm::vec3(0, 0, 3);
            const glm::vec3 up = glm::normalize(glm::vec3(p.scene().world_matrix(*leaves[i])[2]));
            const bool there = glm::dot(glm::normalize(out), glm::normalize(was[i])) > 0.98f && std::abs(glm::length(out) - radius) < 0.02f * radius;
            if (!there || glm::dot(up, glm::normalize(out)) < 0.97f) ++count;
        }
        return count;
    };
    CHECK(wrong(1.0f) == 0);
    CHECK(p.execute("set_recipe", {{"name", "Crown"}, {"arguments", {{"radius", 2}}}}).ok);
    std::printf("    %d of 300 leaves off a ball twice the size\n", wrong(2.0f));
    CHECK(wrong(2.0f) == 0);
    CHECK(p.execute("undo").ok && wrong(1.0f) == 0);
    CHECK(move(p, "Crown", {{"location", {4, 0, 3}}, {"rotation", {90, 0, 0}}}).ok);
    const std::vector<const Object*> leaves = copies_in(p, "Leaves");
    int astray = 0;
    for (std::size_t i = 0; i < leaves.size(); ++i) {  // tipped over with it: y to z, z to -y
        if (glm::distance(at(p, *leaves[i]) - glm::vec3(4, 0, 3), glm::vec3(was[i].x, -was[i].z, was[i].y)) > 5e-3f) ++astray;
    }
    CHECK(astray == 0);

    test::context = "on the lower shelf of two";
    CommandProcessor q;
    CHECK(q.execute("create_furniture", {{"kind", "bookcase"}, {"name", "Case"}}).ok);
    box(q, "Marble", {0.02, 0.02, 0.02}, {5, 5, 5});
    const CommandResult r = q.execute("scatter_objects", {{"source", "Marble"}, {"target", "Case"}, {"count", 40}, {"uncovered_only", false}, {"group", "Marbles"}});
    CHECK(r.ok);
    const Bounds small = bounds(q, "Case");
    std::vector<float> share;
    for (const Object* o : copies_in(q, "Marbles")) share.push_back(at(q, *o).z / small.max.z);
    CHECK(move(q, "Case", {{"scale", {1, 1, 1.5}}}).ok);
    const std::vector<const Object*> marbles = copies_in(q, "Marbles");
    int shelf_lost = 0;
    for (std::size_t i = 0; i < marbles.size(); ++i) shelf_lost += std::abs(at(q, *marbles[i]).z / (1.5f * small.max.z) - share[i]) > 0.02f ? 1 : 0;
    CHECK(shelf_lost == 0 && *std::max_element(share.begin(), share.end()) - *std::min_element(share.begin(), share.end()) > 0.3f);
}

void test_scattered_kept() {
    test::context = "scattered copies in files and documents";
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "shapeword_scattered.shapeword";
    CommandProcessor p;
    hills(p);
    box(p, "Stone", {0.4, 0.3, 0.2}, {0, 0, 50});
    CHECK(p.execute("scatter_objects", {{"source", "Stone"}, {"target", "Hills"}, {"count", 30}, {"align_to_normal", true}, {"group", "Stones"}}).ok);
    CHECK(p.execute("scatter_objects", {{"source", "Stone"}, {"target", "Hills"}, {"count", 30}, {"seed", 5}, {"group", "Blocks"}}).ok);
    CHECK(p.execute("save_scene", {{"path", path.string()}, {"overwrite", true}}).ok);
    CommandProcessor q;
    CHECK(q.execute("open_scene", {{"path", path.string()}}).ok);
    CHECK(raise(p, 2.5f).ok && raise(q, 2.5f).ok);
    int differ = 0;
    for (const char* group : {"Stones", "Blocks"}) {
        const std::vector<const Object*> a = copies_in(p, group), b = copies_in(q, group);
        CHECK(a.size() == 30 && b.size() == 30);
        for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) differ += glm::distance(at(p, *a[i]), at(q, *b[i])) > 1e-4f ? 1 : 0;
    }
    CHECK(differ == 0);

    // The document says it, and saying it again changes nothing.
    const std::string stone = copies_in(p, "Stones")[2]->name, block = copies_in(p, "Blocks")[2]->name;
    const CommandResult document = p.execute("get_scene_document", {{"names", {stone, block}}});
    CHECK(document.ok);
    json entries = document.data["objects"];
    CHECK(entries[block]["rooted"] == "Hills" && entries[stone]["rooted"]["object"] == "Hills" && !entries[stone].contains("on"));
    CommandResult r = p.execute("apply_scene", {{"objects", entries}, {"capture", false}});
    CHECK(r.ok && !r.data.contains("changed") && !r.data.contains("followed"));
    // Elsewhere, in words: it stands there, and stays rooted.
    r = p.execute("apply_scene", {{"objects", {{block, {{"location", {1, 1}}}}}}, {"capture", false}});
    if (!r.ok) std::printf("    apply_scene: %s\n", error_of(r).c_str());
    CHECK(r.ok && near(at(p, get(p, block.c_str())).x, 1.0f) && out_of_place(p, "Blocks", "Hills") == 0);
    // Let go, and told again.
    CHECK(p.execute("apply_scene", {{"objects", {{stone, {{"rooted", nullptr}}}}}, {"capture", false}}).ok && get(p, stone.c_str()).relations.empty());
    CHECK(p.execute("apply_scene", {{"objects", {{stone, {{"rooted", entries[stone]["rooted"]}}}}}, {"capture", false}}).ok);
    CHECK(get(p, stone.c_str()).relations.size() == 1 && raise(p, 1.0f).ok && listed(raise(p, 2.0f), "followed", "30 scattered copies in 'Stones'"));
    CHECK(!p.execute("apply_scene", {{"objects", {{stone, {{"rooted", "Nowhere"}}}}}, {"capture", false}}).ok);
    CHECK(!p.execute("apply_scene", {{"objects", {{stone, {{"rooted", {{"object", "Hills"}, {"up", {0, 0, 0}}}}}}}}, {"capture", false}}).ok);

    // Damaged files are refused.
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const auto found = bytes.find("\"rooted\":true");
    CHECK(found != std::string::npos);
    if (found != std::string::npos) {
        bytes.replace(found, 13, "\"rooted\":\"no\"");
        std::ofstream(path, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        CommandProcessor d;
        CHECK(!d.execute("open_scene", {{"path", path.string()}}).ok);
    }
    std::error_code error;
    std::filesystem::remove(path, error);

    test::context = "5,000 stones";
#ifdef NDEBUG
    const int count = 5000;
#else
    const int count = 500;  // the speed is the release build's to show
#endif
    CommandProcessor many;
    hills(many);
    box(many, "Stone", {0.2, 0.15, 0.1}, {0, 0, 50});
    const auto timed = [](const auto& run) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(run().ok);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    };
    const double scatter = timed([&] { return many.execute("scatter_objects", {{"source", "Stone"}, {"target", "Hills"}, {"count", count}, {"keep_apart", false}, {"group", "Stones"}}); });
    const double raised = timed([&] { return raise(many, 2.0f); });
    const double other = timed([&] { return move(many, "Stone", {{"location", {1, 0, 50}}}); });
    std::printf("    %d stones: scattered in %.0f ms, hills raised in %.0f ms, something else moved in %.0f ms\n", count, scatter, raised, other);
    CHECK(out_of_place(many, "Stones", "Hills") == 0);
#ifdef NDEBUG
    CHECK(raised < 1500.0);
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
    test_scattered();
    test_scattered_displaced();
    test_scattered_leaning();
    test_scattered_kept();
}
