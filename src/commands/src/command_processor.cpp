#include "shapeword/commands/command_processor.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "args.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_check.hpp"
#include "scene_commands.hpp"

namespace shapeword {

using nlohmann::json;

namespace {

constexpr const char* kExpectedRevision = "expected_revision";

}  // namespace

CommandResult CommandResult::success(json data) {
    CommandResult result;
    result.ok = true;
    result.data = std::move(data);
    return result;
}

CommandResult CommandResult::failure(const std::string& message) {
    CommandResult result;
    result.ok = false;
    result.data = {{"error", message}};
    return result;
}

CommandProcessor::CommandProcessor() {
    std::error_code error;
    export_directory_ = std::filesystem::current_path(error);
    detail::register_scene_commands(*this);
    detail::register_modeling_commands(*this);
    detail::register_generator_commands(*this);
    detail::register_modifier_commands(*this);
    detail::register_lighting_commands(*this);
    detail::register_animation_commands(*this);
    detail::register_file_commands(*this);
    detail::register_render_commands(*this);
    detail::register_layout_commands(*this);
    detail::register_rig_commands(*this);
    detail::register_clip_commands(*this);
    detail::register_shape_commands(*this);
    detail::register_cloth_commands(*this);

    const json steps_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "steps": {"type": "integer", "minimum": 1, "description": "How many changes to step through. Default 1."}
        },
        "additionalProperties": false
    })");

    CommandSpec undo;
    undo.name = "undo";
    undo.description = "Undo the most recent scene changes. Use it to back out of a change that did not look right.";
    undo.input_schema = steps_schema;
    undo.undoable = false;
    undo.run = [this](Scene&, const json& args) {
        return step_history(undo_, redo_, detail::optional_integer(args, "steps").value_or(1), "undid");
    };
    add(std::move(undo));

    CommandSpec redo;
    redo.name = "redo";
    redo.description = "Redo changes that were undone. Only possible until a new change is made.";
    redo.input_schema = steps_schema;
    redo.undoable = false;
    redo.run = [this](Scene&, const json& args) {
        return step_history(redo_, undo_, detail::optional_integer(args, "steps").value_or(1), "redid");
    };
    add(std::move(redo));
}

void CommandProcessor::add(CommandSpec spec) {
    if (find(spec.name) != nullptr) {
        throw std::invalid_argument("a command named '" + spec.name + "' already exists");
    }
    if (!spec.run) {
        throw std::invalid_argument("command '" + spec.name + "' has no implementation");
    }
    if (!spec.read_only && spec.input_schema.is_object()) {
        // Every command that changes the scene can refuse to run on a scene that changed meanwhile.
        spec.input_schema["properties"][kExpectedRevision] = {
            {"type", "integer"},
            {"minimum", 0},
            {"description",
             "Optional: the scene revision your plan is based on (each result reports 'revision'). If anyone has "
             "changed the scene since, the command does nothing and fails, so you can look again before editing. "
             "Use it when other agents may edit the same scene."}};
    }
    commands_.push_back(std::move(spec));
}

const CommandSpec* CommandProcessor::find(std::string_view name) const {
    const auto it = std::find_if(commands_.begin(), commands_.end(), [&](const CommandSpec& c) { return c.name == name; });
    return it == commands_.end() ? nullptr : &*it;
}

CommandResult CommandProcessor::execute(std::string_view name, const json& args) {
    const CommandSpec* spec = find(name);
    if (spec == nullptr) {
        return CommandResult::failure("unknown command '" + std::string(name) + "'");
    }
    json arguments = args.is_null() ? json::object() : args;
    if (!arguments.is_object()) {
        return CommandResult::failure("arguments must be a JSON object");
    }
    // A single object given as 'name' to a command that takes a list of 'names' (set_material, place_on, ...):
    // the commands differ, and this slip only costs the model a turn.
    if (const json& properties = spec->input_schema.value("properties", json::object());
        properties.contains("names") && !properties.contains("name") && arguments.contains("name") &&
        !arguments.contains("names") && arguments.at("name").is_string()) {
        arguments["names"] = json::array({arguments.at("name")});
        arguments.erase("name");
    }
    if (const std::string problem = detail::check_arguments(spec->input_schema, arguments); !problem.empty()) {
        return CommandResult::failure(problem);
    }
    if (arguments.contains(kExpectedRevision)) {
        const json& expected = arguments.at(kExpectedRevision);
        if (!expected.is_number_unsigned()) {
            return CommandResult::failure("'expected_revision' must be a whole number from a previous result's 'revision'");
        }
        if (expected.get<std::uint64_t>() != revision_) {
            CommandResult conflict = CommandResult::failure(
                "the scene changed since revision " + std::to_string(expected.get<std::uint64_t>()) + " (it is now " +
                std::to_string(revision_) + "), so nothing was done: call get_scene to see the current state, then "
                "retry with expected_revision " + std::to_string(revision_) + " if your change still makes sense");
            conflict.data["revision"] = revision_;
            return conflict;
        }
        arguments.erase(kExpectedRevision);
    }

    const bool records_history = !spec->read_only && spec->undoable;
    Scene before;
    if (records_history) {
        before = scene_;  // cheap: meshes are shared, not copied
    }

    CommandResult result;
    try {
        detail::set_file_directory(export_directory_);
        result = spec->run(scene_, arguments);
    } catch (const std::exception& e) {
        result = CommandResult::failure(e.what());
    }

    if (records_history) {
        if (!result.ok) {
            scene_ = std::move(before);  // all or nothing
        } else {
            undo_.push_back(std::move(before));
            if (undo_.size() > kMaxUndo) {
                undo_.erase(undo_.begin());
            }
            redo_.clear();
            ++revision_;
        }
    } else if (result.ok && !spec->read_only) {
        ++revision_;  // undo, redo and set_time change the scene without an undo step of their own
    }
    if (result.ok && !spec->read_only) {
        ops::evaluate_modifiers(scene_);
        add_modifier_warnings(result);
    }
    if (pending_saved_) {
        pending_saved_ = false;
        if (result.ok) {
            scene_file_ = std::move(pending_file_);
            saved_revision_ = revision_;
        }
    }
    if (result.ok && result.data.is_object() && (name == "capture_view" || name == "render_image" || name == "export_gltf")) {
        add_scene_warnings(result);
    }
    if (result.ok && result.data.is_object()) {
        result.data["revision"] = revision_;
    }
    return result;
}

void CommandProcessor::add_scene_warnings(CommandResult& result) const {
    // Looking at or exporting the scene is when mistakes that are hard to see matter: say what the
    // scene check finds (check_scene gives the full list).
    ops::SceneCheck check = ops::check_scene(scene_, 8);
    // Through a camera: also whether something right in front of it hides the view.
    const json& data = result.data;
    const Object* camera = nullptr;
    if (data.contains("camera") && data["camera"].is_string()) {
        camera = scene_.find_by_name(data["camera"].get<std::string>());
    } else if (data.contains("view") && data["view"].is_string() && data["view"].get<std::string>().rfind("camera ", 0) == 0) {
        camera = scene_.find_by_name(data["view"].get<std::string>().substr(7));
    }
    if (camera != nullptr && data.contains("width") && data.contains("height") && data["width"].is_number() && data["height"].is_number()) {
        const float height = data["height"].get<float>();
        if (height > 0.0f) {
            if (auto issue = ops::check_view(scene_, *camera, data["width"].get<float>() / height)) check.issues.push_back(std::move(*issue));
        }
    }
    if (check.issues.empty()) return;
    json& list = result.data["warnings"];
    if (!list.is_array()) list = json::array();
    for (const ops::SceneIssue& issue : check.issues) list.push_back(issue.message);
}

void CommandProcessor::add_modifier_warnings(CommandResult& result) const {
    // A change can break a modifier elsewhere (moving a cutter away, deleting it): say so.
    json warnings = json::array();
    for (const Object& o : scene_.objects()) {
        for (const Modifier& m : o.modifiers) {
            if (!m.error.empty() && warnings.size() < 20) {
                warnings.push_back("'" + o.name + "' modifier '" + m.name + "' is skipped: " + m.error);
            }
        }
    }
    if (!warnings.empty() && result.data.is_object()) {
        json& list = result.data["warnings"];  // keep the command's own warnings
        if (!list.is_array()) list = json::array();
        for (json& w : warnings) list.push_back(std::move(w));
    }
}

CommandResult CommandProcessor::step_history(std::vector<Scene>& from, std::vector<Scene>& to, int steps, const char* verb) {
    if (steps < 1) {
        return CommandResult::failure("'steps' must be at least 1");
    }
    int done = 0;
    while (done < steps && !from.empty()) {
        to.push_back(std::move(scene_));
        scene_ = std::move(from.back());
        from.pop_back();
        ++done;
    }
    if (done == 0) {
        return CommandResult::failure(std::string("nothing to ") + (&from == &undo_ ? "undo" : "redo"));
    }
    ops::evaluate_modifiers(scene_);  // snapshots carry their results; this only fills gaps
    return CommandResult::success({
        {"message", std::string(verb) + " " + std::to_string(done) + " change" + (done == 1 ? "" : "s")},
        {"undo_available", undo_.size()},
        {"redo_available", redo_.size()},
        {"object_count", scene_.objects().size()},
    });
}

}  // namespace shapeword
