// Recipes: objects remember the tool call that made them, and set_recipe changes it.

#include <algorithm>
#include <cmath>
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
bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
bool near(float a, float b, float tolerance = 1e-3f) { return std::abs(a - b) <= tolerance; }

const Object& get(const CommandProcessor& p, const char* name) {
    static const Object none;
    const Object* o = p.scene().find_by_name(name);
    CHECK(o != nullptr);
    return o ? *o : none;
}

Bounds bounds(const CommandProcessor& p, const char* name) { return p.scene().world_bounds(get(p, name)); }

CommandResult change(CommandProcessor& p, const char* name, json arguments) {
    return p.execute("set_recipe", {{"name", name}, {"arguments", std::move(arguments)}});
}

void test_shapes() {
    test::context = "recipes of shapes";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Box"}, {"dimensions", {1, 1, 1}}, {"location", {2, 0, 0.5}},
                                         {"material", {{"preset", "oak"}}}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Box"}, {"type", "bevel"}, {"width", 0.05}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Child"}, {"size", 0.1}}).ok);
    CHECK(p.execute("set_parent", {{"names", {"Child"}}, {"parent", "Box"}}).ok);

    const CommandResult r = change(p, "Box", {{"dimensions", {1, 1, 3}}});
    CHECK(r.ok);
    CHECK(r.data["recipe"]["tool"] == "create_primitive");
    CHECK(r.data["recipe"]["arguments"] == json({{"shape", "box"}, {"dimensions", {1, 1, 3}}}));  // no name, place or material
    CHECK(contains(r.data.value("note", ""), "place_on"));
    CHECK(near(bounds(p, "Box").size().z, 3.0f) && near(bounds(p, "Box").center().x, 2.0f));
    CHECK(get(p, "Box").material.pattern == Pattern::Timber && get(p, "Box").modifiers.size() == 1);
    CHECK(get(p, "Box").evaluated && get(p, "Box").evaluated->triangle_count() > 12);
    CHECK(get(p, "Child").parent == get(p, "Box").id);
    CHECK(p.execute("undo").ok && near(bounds(p, "Box").size().z, 1.0f));
    CHECK(change(p, "Box", {{"dimensions", {1, 1, 2}}}).ok);  // the recipe came back with it

    // null: back to the default. Listing by name shows the recipe; plain listings stay short.
    CHECK(change(p, "Box", {{"dimensions", nullptr}}).ok && near(bounds(p, "Box").size().x, 2.0f));
    CHECK(p.execute("get_scene", {{"names", {"Box"}}}).data["objects"][0]["recipe"]["arguments"] == json({{"shape", "box"}}));
    CHECK(!p.execute("get_scene").data["objects"][0].contains("recipe"));

    // What does not belong in it, and arguments its tool refuses, change nothing.
    const auto revision = p.revision();
    CHECK(contains(error_of(change(p, "Box", {{"location", {0, 0, 0}}})), "set_transform"));
    CHECK(contains(error_of(change(p, "Box", {{"color", "#ff0000"}})), "set_material"));
    CHECK(contains(error_of(change(p, "Box", {{"pattern_scale", 2}})), "set_material"));
    CHECK(contains(error_of(change(p, "Box", {{"wheels", 4}})), "unknown argument 'wheels'"));
    CHECK(contains(error_of(change(p, "Box", {{"radius", 1}})), "does not apply"));
    CHECK(contains(error_of(change(p, "Box", {{"shape", nullptr}})), "missing required"));
    CHECK(!change(p, "Box", json::object()).ok);
    CHECK(p.revision() == revision && near(bounds(p, "Box").size().x, 2.0f));
}

void test_tube_stays_on_its_path() {
    test::context = "recipe of a tube";
    CommandProcessor p;
    CHECK(p.execute("create_tube", {{"name", "Rail"}, {"points", {{0, 0, 0}, {0, 0, 2}}}, {"radius", 0.1}, {"location", {5, 0, 0}}}).ok);
    CHECK(near(bounds(p, "Rail").min.z, 0.0f) && near(bounds(p, "Rail").max.z, 2.0f));
    CHECK(change(p, "Rail", {{"points", {{0, 0, 0}, {0, 0, 4}}}}).ok);
    CHECK(near(bounds(p, "Rail").min.z, 0.0f) && near(bounds(p, "Rail").max.z, 4.0f) && near(bounds(p, "Rail").center().x, 5.0f));
    CHECK(change(p, "Rail", {{"radius", 0.2}}).ok);
    CHECK(near(bounds(p, "Rail").max.z, 4.0f) && near(bounds(p, "Rail").size().x, 0.4f, 0.02f));
}

void test_generated_things() {
    test::context = "recipes of generated things";
    CommandProcessor p;
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}, {"location", {1, 2, 0}}}).ok);
    CHECK(p.execute("set_material", {{"names", {"Table"}}, {"material", "walnut"}}).ok);
    const glm::vec3 walnut = get(p, "Table").material.base_color;
    CHECK(change(p, "Table", {{"dimensions", {1.6, 0.9, 0.95}}}).ok);
    CHECK(near(bounds(p, "Table").min.z, 0.0f) && near(bounds(p, "Table").max.z, 0.95f));
    CHECK(get(p, "Table").material.base_color == walnut);  // a new size keeps the look
    CHECK(change(p, "Table", {{"material", "oak"}}).ok && get(p, "Table").material.base_color != walnut);

    // Parts follow: the light rises with the lamp, one moved by hand or deleted stays so.
    CHECK(p.execute("create_furniture", {{"kind", "floor_lamp"}, {"name", "Lamp"}}).ok);
    const std::size_t parts = p.scene().children(get(p, "Lamp").id).size();
    CHECK(parts == 2);
    const float light = get(p, "Lamp light").transform.translation.z;
    CommandResult r = change(p, "Lamp", {{"dimensions", {0.4, 0.4, 2.4}}});
    CHECK(r.ok && r.data["parts"].size() == 2);
    CHECK(get(p, "Lamp light").transform.translation.z > light + 0.3f);
    CHECK(p.execute("set_transform", {{"name", "Lamp light"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("delete_objects", {{"names", {"Lamp shade"}}}).ok);
    CHECK(change(p, "Lamp", {{"dimensions", {0.4, 0.4, 1.6}}}).ok);
    CHECK(near(get(p, "Lamp light").transform.translation.z, 1.0f));
    CHECK(p.scene().children(get(p, "Lamp").id).size() == 1);
    CHECK(change(p, "Lamp", {{"light", false}}).ok && p.scene().find_by_name("Lamp light") == nullptr);

    // A part points to the thing it belongs to.
    CHECK(p.execute("create_tree", {{"name", "Tree"}}).ok);
    r = change(p, "Tree crown", {{"seed", 2}});
    CHECK(!r.ok && contains(error_of(r), "part of 'Tree'"));
    const auto crown = get(p, "Tree crown").mesh;
    CHECK(change(p, "Tree", {{"seed", 2}}).ok && get(p, "Tree crown").mesh != crown);

    // A copy has a recipe of its own.
    CHECK(p.execute("duplicate_object", {{"name", "Table"}, {"new_name", "Table 2"}}).ok);
    CHECK(change(p, "Table 2", {{"dimensions", {1, 1, 0.5}}}).ok);
    CHECK(near(bounds(p, "Table").size().z, 0.95f) && near(bounds(p, "Table 2").size().z, 0.5f));
}

void test_face_edits() {
    test::context = "recipes with face edits";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "House"}, {"dimensions", {4, 4, 4}}, {"location", {0, 0, 2}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "House"}, {"facing", "front"}, {"grid", {3, 2}}, {"inset", 0.2}, {"extrude", -0.1}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "House"}, {"facing", "up"}, {"outermost", true}, {"extrude", 1}, {"scale", {1, 0, 1}}}).ok);
    CHECK(near(bounds(p, "House").max.z, 5.0f));
    const std::size_t triangles = get(p, "House").mesh->triangle_count();
    // Edits speak of the world as it was: moving the house since makes no difference.
    CHECK(p.execute("set_transform", {{"name", "House"}, {"location", {10, 0, 2}}, {"rotation", {0, 0, 90}}}).ok);
    CommandResult r = change(p, "House", {{"dimensions", {6, 4, 4}}});
    CHECK(r.ok && r.data["recipe"]["face_edits"].size() == 2 && !r.data.contains("warnings"));
    CHECK(get(p, "House").mesh->triangle_count() == triangles);
    CHECK(near(bounds(p, "House").size().y, 6.0f) && near(bounds(p, "House").size().z, 5.0f));
    CHECK(near(bounds(p, "House").center().x, 10.0f, 0.06f));

    // An edit that finds nothing on the new shape: the whole change is refused.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Block"}, {"dimensions", {1, 1, 1}}}).ok);
    CHECK(p.execute("edit_faces", {{"name", "Block"}, {"within", {{"min", {-1, -1, 0.4}}, {"max", {1, 1, 0.6}}}}, {"extrude", 0.5}}).ok);
    const auto mesh = get(p, "Block").mesh;
    r = change(p, "Block", {{"dimensions", {1, 1, 4}}});
    CHECK(!r.ok && contains(error_of(r), "face edit 1 of 1"));
    CHECK(get(p, "Block").mesh == mesh);
}

void test_when_it_ends() {
    test::context = "recipes ending";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "A"}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "B"}, {"location", {1, 1, 1}}}).ok);
    CHECK(p.execute("boolean", {{"target", "A"}, {"tools", {"B"}}, {"operation", "difference"}}).ok);
    CommandResult r = change(p, "A", {{"size", 3}});
    CHECK(!r.ok && contains(error_of(r), "no longer has the shape"));
    CHECK(p.execute("undo").ok && change(p, "A", {{"size", 3}}).ok);

    CHECK(p.execute("create_light", {{"type", "point"}, {"name", "Lamp"}}).ok);
    CHECK(contains(error_of(change(p, "Lamp", {{"power", 3}})), "has no recipe"));

    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Arm"}}).ok);
    CHECK(p.execute("create_shape_key", {{"name", "Arm"}, {"key", "Fat"}, {"pull", {{"at", {1, 0, 1}}, {"by", {0.5, 0, 0}}, {"radius", 1}}}}).ok);
    CHECK(get(p, "Arm").shapes != nullptr);
    CHECK(contains(error_of(change(p, "Arm", {{"depth", 3}})), "shape keys"));
}

void test_files() {
    test::context = "recipes in scene files";
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "shapeword_recipes.shapeword";
    const json save = {{"path", path.string()}, {"overwrite", true}};
    {
        CommandProcessor p;
        CHECK(p.execute("create_furniture", {{"kind", "floor_lamp"}, {"name", "Lamp"}}).ok);
        CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Box"}, {"dimensions", {1, 1, 1}}}).ok);
        CHECK(p.execute("edit_faces", {{"name", "Box"}, {"facing", "up"}, {"extrude", 0.5}}).ok);
        CHECK(p.execute("save_scene", save).ok);
    }
    {
        CommandProcessor p;
        CHECK(p.execute("open_scene", {{"path", path.string()}}).ok);
        CHECK(change(p, "Lamp", {{"dimensions", {0.4, 0.4, 2.0}}}).ok && p.scene().children(get(p, "Lamp").id).size() == 2);
        const CommandResult r = change(p, "Box", {{"dimensions", {2, 1, 1}}});
        CHECK(r.ok && near(bounds(p, "Box").size().z, 1.5f) && near(bounds(p, "Box").size().x, 2.0f));
    }

    // A file's recipe can name any tool; only ones that make objects are run.
    std::string bytes;
    {
        std::ifstream in(path, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const std::string tool = "create_primitive", other = "duplicate_object";  // as long, so the file stays whole
    const auto at = bytes.find(tool);
    CHECK(at != std::string::npos);
    bytes.replace(at, tool.size(), other);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    CommandProcessor p;
    CHECK(p.execute("open_scene", {{"path", path.string()}}).ok);
    const CommandResult r = change(p, "Box", {{"name", "Box"}});
    CHECK(!r.ok && contains(error_of(r), "does not make objects"));
    std::error_code error;
    std::filesystem::remove(path, error);
}

}  // namespace

void run_recipe_tests() {
    test_shapes();
    test_tube_stays_on_its_path();
    test_generated_things();
    test_face_edits();
    test_when_it_ends();
    test_files();
}
