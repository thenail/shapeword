// Command processor: validation, atomicity and undo/redo.

#include <string>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using nlohmann::json;
using test::approx;

namespace {

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

glm::vec3 location_of(const CommandProcessor& p, const std::string& name) {
    const Object* o = p.scene().find_by_name(name);
    return o ? o->transform.translation : glm::vec3(NAN);
}

void test_create_and_validate() {
    test::context = "create_primitive";
    CommandProcessor p;

    CommandResult r = p.execute("create_primitive", {{"shape", "cube"}, {"location", {0, 0, 1}}});
    CHECK(r.ok);
    CHECK(r.data["created"]["name"] == "Cube");
    CHECK(r.data["created"]["dimensions"] == json::array({2.0, 2.0, 2.0}));
    CHECK(p.scene().objects().size() == 1);
    CHECK(p.undo_depth() == 1);

    r = p.execute("create_primitive", {{"shape", "cube"}, {"size", 0.5}, {"scale", {2, 1, 1}}});
    CHECK(r.ok && r.data["created"]["name"] == "Cube.001");
    CHECK(r.data["created"]["dimensions"] == json::array({1.0, 0.5, 0.5}));

    r = p.execute("create_primitive", {{"shape", "pyramid"}});
    CHECK(!r.ok && contains(error_of(r), "unknown shape"));

    r = p.execute("create_primitive", {{"shape", "uv_sphere"}, {"size", 2}});
    CHECK(!r.ok && contains(error_of(r), "'size' does not apply to a uv_sphere"));

    r = p.execute("create_primitive", {{"shape", "cube"}, {"colour", "#ff0000"}});
    CHECK(!r.ok && contains(error_of(r), "unknown argument 'colour'"));

    r = p.execute("create_primitive", json::object());
    CHECK(!r.ok && contains(error_of(r), "missing required argument 'shape'"));

    r = p.execute("create_primitive", {{"shape", "cube"}, {"location", {0, 0}}});
    CHECK(!r.ok && contains(error_of(r), "array of 3 numbers"));

    r = p.execute("create_primitive", {{"shape", "uv_sphere"}, {"segments", 100000}});
    CHECK(!r.ok && contains(error_of(r), "at most"));

    r = p.execute("create_primitive", {{"shape", "cube"}, {"size", -1}});
    CHECK(!r.ok && contains(error_of(r), "positive"));

    r = p.execute("no_such_command");
    CHECK(!r.ok && contains(error_of(r), "unknown command"));

    // Failed commands change nothing and add no history.
    CHECK(p.scene().objects().size() == 2);
    CHECK(p.undo_depth() == 2);
}

void test_edit_commands() {
    test::context = "edit commands";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Leg"}}).ok);

    CommandResult r = p.execute("set_transform", {{"name", "Leg"}, {"location", {1, 2, 3}}, {"rotation", {0, 0, 45}}});
    CHECK(r.ok);
    CHECK(approx(location_of(p, "Leg"), glm::vec3(1, 2, 3)));
    CHECK(r.data["updated"]["rotation"] == json::array({0.0, 0.0, 45.0}));

    r = p.execute("set_transform", {{"name", "Leg"}});
    CHECK(!r.ok && contains(error_of(r), "at least one"));

    r = p.execute("set_transform", {{"name", "Arm"}, {"location", {0, 0, 0}}});
    CHECK(!r.ok && contains(error_of(r), "no object named 'Arm'") && contains(error_of(r), "Leg"));

    r = p.execute("set_material", {{"names", {"Leg"}}, {"color", "#FF8800"}});
    CHECK(r.ok && r.data["updated"][0]["color"] == "#ff8800");
    r = p.execute("set_material", {{"names", {"Leg"}}, {"roughness", 0.2}, {"metallic", 1}});
    CHECK(r.ok);
    r = p.execute("get_scene");
    CHECK(r.ok && r.data["objects"][0]["color"] == "#ff8800");  // unchanged by the second call
    CHECK(r.data["objects"][0]["roughness"] == 0.2 && r.data["objects"][0]["metallic"] == 1.0);
    r = p.execute("set_material", {{"names", {"Leg"}}, {"color", "orange"}});
    CHECK(!r.ok && contains(error_of(r), "hex color"));
    r = p.execute("set_material", {{"names", {"Leg"}}, {"metallic", 2}});
    CHECK(!r.ok && contains(error_of(r), "between 0 and 1"));
    r = p.execute("set_material", {{"names", {"Leg"}}});
    CHECK(!r.ok && contains(error_of(r), "at least one"));

    r = p.execute("duplicate_object", {{"name", "Leg"}, {"location", {-1, 2, 3}}});
    CHECK(r.ok && r.data["created"]["name"] == "Leg.001");
    CHECK(p.scene().find_by_name("Leg")->mesh == p.scene().find_by_name("Leg.001")->mesh);  // shared, not copied
    CHECK(approx(location_of(p, "Leg.001"), glm::vec3(-1, 2, 3)));
    CHECK(p.scene().find_by_name("Leg.001")->transform.rotation.z == 45.0f);

    r = p.execute("rename_object", {{"name", "Leg.001"}, {"new_name", "Leg"}});
    CHECK(!r.ok && contains(error_of(r), "already exists"));
    CHECK(p.execute("rename_object", {{"name", "Leg.001"}, {"new_name", "Leg B"}}).ok);

    r = p.execute("delete_objects", {{"names", {"Leg", "Nope"}}});
    CHECK(!r.ok);
    CHECK(p.scene().objects().size() == 2);  // nothing deleted
    CHECK(p.execute("delete_objects", {{"names", {"Leg B"}}}).ok);
    CHECK(p.scene().objects().size() == 1);
}

void test_undo_redo() {
    test::context = "undo/redo";
    CommandProcessor p;
    CHECK(!p.execute("undo").ok);

    const std::uint64_t start = p.revision();
    CHECK(p.execute("create_primitive", {{"shape", "cube"}}).ok);
    CHECK(p.execute("set_transform", {{"name", "Cube"}, {"location", {5, 0, 0}}}).ok);
    CHECK(p.revision() == start + 2);

    CHECK(p.execute("get_scene").ok);
    CHECK(p.undo_depth() == 2);  // read-only commands add no history
    CHECK(p.revision() == start + 2);

    CHECK(p.execute("undo").ok);
    CHECK(approx(location_of(p, "Cube"), glm::vec3(0)));
    CHECK(p.execute("redo").ok);
    CHECK(approx(location_of(p, "Cube"), glm::vec3(5, 0, 0)));

    CommandResult r = p.execute("undo", {{"steps", 5}});
    CHECK(r.ok && r.data["message"] == "undid 2 changes");
    CHECK(p.scene().objects().empty());
    CHECK(!p.execute("undo").ok);

    CHECK(p.execute("redo", {{"steps", 1}}).ok);
    CHECK(p.scene().objects().size() == 1);
    CHECK(p.execute("clear_scene").ok);
    CHECK(p.scene().objects().empty());
    CHECK(p.redo_depth() == 0);  // a new change drops the redo stack
    CHECK(p.execute("undo").ok);
    CHECK(p.scene().objects().size() == 1);
}

void test_atomic_failure() {
    test::context = "atomicity";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}}).ok);

    CommandSpec broken;
    broken.name = "half_done";
    broken.input_schema = {{"type", "object"}, {"properties", json::object()}};
    broken.run = [](Scene& scene, const json&) -> CommandResult {
        scene = Scene();  // change something, then fail
        throw std::runtime_error("boom");
    };
    p.add(std::move(broken));

    const CommandResult r = p.execute("half_done");
    CHECK(!r.ok && error_of(r) == "boom");
    CHECK(p.scene().objects().size() == 1);  // the change was rolled back
    CHECK(p.undo_depth() == 1);
    CHECK(test::throws_invalid_argument([&] { p.add(CommandSpec{.name = "undo", .run = [](Scene&, const json&) { return CommandResult::success({}); }}); }));
}

}  // namespace

void run_command_tests() {
    test_create_and_validate();
    test_edit_commands();
    test_undo_redo();
    test_atomic_failure();
}
