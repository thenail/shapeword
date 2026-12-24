// run_tools (many tool calls as one), 'material' as an object, and the size of the tool list.

#include <filesystem>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::string error_of(const CommandResult& r) { return r.data.value("error", ""); }
bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

json step(const char* tool, json arguments) { return {{"tool", tool}, {"arguments", std::move(arguments)}}; }

void test_one_undo_step() {
    test::context = "run_tools";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}}).ok);

    CommandResult r = p.execute("run_tools", {{"steps", json::array({
        step("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"location", {0, 0, 3}}}),
        step("place_on", {{"name", "Box"}, {"onto", "Floor"}}),  // 'name' for 'names', as outside
        step("measure", {{"from", "Box"}, {"to", "Floor"}}),
    })}});
    CHECK(r.ok);
    CHECK(r.data["steps"].size() == 3);
    CHECK(r.data["steps"][0]["created"] == "Box");
    CHECK(r.data["steps"][2]["tool"] == "measure" && r.data["steps"][2].size() > 1);
    CHECK(r.data["revision"] == p.revision());
    CHECK(p.scene().objects().size() == 2);
    CHECK(p.undo_depth() == 2);
    CHECK(p.execute("undo").ok);
    CHECK(p.scene().objects().size() == 1 && p.scene().find_by_name("Floor") != nullptr);
    CHECK(p.execute("redo").ok);
    CHECK(p.scene().find_by_name("Box") != nullptr);

    // Only looking leaves neither history nor a new revision.
    const auto revision = p.revision();
    const auto depth = p.undo_depth();
    CHECK(p.execute("run_tools", {{"steps", {step("get_scene", json::object())}}}).ok);
    CHECK(p.revision() == revision && p.undo_depth() == depth);
}

void test_failures() {
    test::context = "run_tools failures";
    CommandProcessor p;
    // Slips found beforehand: nothing runs.
    const json good = step("create_primitive", {{"shape", "cube"}});
    for (const auto& [bad, message] : {std::pair<json, const char*>{step("no_such_tool", json::object()), "unknown tool"},
                                       {step("create_primitive", {{"shape", "cube"}, {"colour", "red"}}), "unknown argument 'colour'"},
                                       {step("undo", json::object()), "cannot be a step"},
                                       {step("run_tools", {{"steps", {good}}}), "cannot be a step"},
                                       {json{{"tool", "create_primitive"}, {"args", json::object()}}, "unknown key 'args'"},
                                       {json("create_primitive"), "needs a 'tool' name"}}) {
        const CommandResult r = p.execute("run_tools", {{"steps", json::array({good, bad})}});
        CHECK(!r.ok && contains(error_of(r), message) && contains(error_of(r), "step 2"));
        CHECK(p.scene().objects().empty() && p.undo_depth() == 0 && p.revision() == 0);
    }
    CHECK(!p.execute("run_tools", {{"steps", json::array()}}).ok);
    CHECK(!p.execute("run_tools", {{"steps", 3}}).ok);

    // A step that fails while running: the ones before it stay, as one undo step.
    const CommandResult r = p.execute("run_tools", {{"steps", json::array({good, good, step("create_primitive", {{"shape", "pyramid"}}), good})}});
    CHECK(!r.ok && contains(error_of(r), "step 3 (create_primitive) failed"));
    CHECK(r.data["steps"].size() == 2 && r.data["revision"] == p.revision());
    CHECK(p.scene().objects().size() == 2 && p.undo_depth() == 1);
    CHECK(p.execute("undo").ok && p.scene().objects().empty());

    // The revision check covers the whole call.
    CHECK(!p.execute("run_tools", {{"steps", {good}}, {"expected_revision", p.revision() + 1}}).ok);
    CHECK(p.scene().objects().empty());
    CHECK(p.execute("run_tools", {{"steps", {good}}, {"expected_revision", p.revision()}}).ok);
}

void test_saving() {
    test::context = "run_tools saving";
    CommandProcessor p;
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "shapeword_run_tools.shapeword";
    std::error_code error;
    std::filesystem::remove(path, error);
    CHECK(p.execute("run_tools", {{"steps", json::array({step("create_primitive", {{"shape", "cube"}}), step("save_scene", {{"path", path.string()}})})}}).ok);
    CHECK(!p.unsaved_changes());
    std::filesystem::remove(path, error);
}

void test_material_object() {
    test::context = "material object";
    CommandProcessor p;
    const auto material = [&](const char* name) { return p.scene().find_by_name(name)->material; };
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "A"}, {"material", {{"preset", "oak"}, {"pattern_scale", 2}}}, {"roughness", 0.9}}).ok);
    CHECK(material("A").pattern == Pattern::Timber && material("A").pattern_scale == 2.0f && material("A").roughness == 0.9f);
    // The same as the fields given one by one, which stay accepted.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "B"}, {"material", "oak"}, {"pattern_scale", 2}, {"roughness", 0.9}}).ok);
    CHECK(material("A").base_color == material("B").base_color && material("A").bump == material("B").bump);
    CHECK(p.execute("create_tube", {{"points", {{0, 0, 0}, {0, 0, 1}}}, {"radius", 0.1}, {"name", "T"}, {"material", {{"color", "#ffffff"}, {"transmission", 1}}}}).ok);
    CHECK(material("T").transmission == 1.0f);

    CommandResult r = p.execute("create_primitive", {{"shape", "cube"}, {"material", {{"shiny", 1}}}});
    CHECK(!r.ok && contains(error_of(r), "unknown material field 'shiny'"));
    r = p.execute("create_primitive", {{"shape", "cube"}, {"color", "#ff0000"}, {"material", {{"color", "#00ff00"}}}});
    CHECK(!r.ok && contains(error_of(r), "give it once"));
    r = p.execute("create_primitive", {{"shape", "cube"}, {"material", {{"preset", 3}}}});
    CHECK(!r.ok && contains(error_of(r), "preset"));
    r = p.execute("create_primitive", {{"shape", "cube"}, {"material", {{"material", {{"preset", "oak"}}}}}});
    CHECK(!r.ok);
}

// Every AI session reads the whole list on every turn: keep it from growing back unnoticed.
void test_tool_list_size() {
    test::context = "tool list size";
    CommandProcessor p;
    std::size_t total = 0, brief = 0;
    for (const CommandSpec& c : p.commands()) {
        const std::size_t whole = c.name.size() + c.description.size() + c.input_schema.dump().size();
        total += whole;
        brief += listed_whole(c.name) ? whole : c.name.size() + first_sentence(c.description).size() + 17;  // {"type":"object"}
    }
    std::printf("  tool list: %zu characters as an AI gets it, %zu in full\n", brief, total);
    CHECK(brief < 30'000);
    CHECK(total < 180'000);  // with --all-tools
}

}  // namespace

void run_run_tools_tests() {
    test_one_undo_step();
    test_failures();
    test_saving();
    test_material_object();
    test_tool_list_size();
}
