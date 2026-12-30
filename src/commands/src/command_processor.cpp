#include "shapeword/commands/command_processor.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "args.hpp"
#include "formula.hpp"
#include "recipes.hpp"
#include "relations.hpp"
#include "rules.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_check.hpp"
#include "scene_commands.hpp"

namespace shapeword {

using nlohmann::json;

namespace {

constexpr const char* kExpectedRevision = "expected_revision";
constexpr const char* kDocumentTool = "apply_scene";
constexpr const char* kAgain = "again";
constexpr std::size_t kKeptDocuments = 8;  // several agents may each be correcting one

// The types of value a property takes, as far as its schema says.
std::vector<std::string> types_of(const json& schema) {
    std::vector<std::string> out;
    const auto add = [&](const json& type) {
        if (type.is_string()) out.push_back(type.get<std::string>());
    };
    if (!schema.is_object()) return out;
    if (const auto type = schema.find("type"); type != schema.end()) {
        if (type->is_array()) std::for_each(type->begin(), type->end(), add);
        else add(*type);
    }
    if (const auto any = schema.find("anyOf"); any != schema.end()) {
        for (const json& one : *any) {
            const std::vector<std::string> more = types_of(one);
            out.insert(out.end(), more.begin(), more.end());
        }
    }
    return out;
}

// A value written as text, "[0, 0, 1]" or "0.5": what an AI's client sends for a tool that is listed without its
// arguments (see listed_whole), as it cannot know their types. Read as what the tool takes there; text stays text
// where the tool takes text, unless it is a whole list or object.
void read_text_values(const json& properties, json& arguments) {
    for (auto& [key, value] : arguments.items()) {
        if (!value.is_string() || !properties.contains(key)) continue;
        const std::vector<std::string> types = types_of(properties.at(key));
        const auto takes = [&](const char* type) { return std::find(types.begin(), types.end(), type) != types.end(); };
        const std::string& text = value.get_ref<const std::string&>();
        const std::size_t first = text.find_first_not_of(" \t\r\n");
        if (types.empty() || first == std::string::npos) continue;
        if (takes("string") && text[first] != '[' && text[first] != '{') continue;
        json read = json::parse(text, nullptr, false);
        const bool fits = (read.is_array() && takes("array")) || (read.is_object() && takes("object")) || (read.is_boolean() && takes("boolean")) ||
                          (read.is_number() && takes("number")) || (read.is_number_integer() && takes("integer")) || (read.is_null() && takes("null"));
        if (fits) value = std::move(read);
    }
}

// Puts right common slips in the arguments, then checks them. Returns what is wrong, or "".
std::string prepare_arguments(const CommandSpec& spec, json& arguments) {
    // A single object given as 'name' to a command that takes a list of 'names' (set_material, place_on, ...):
    // the commands differ, and this slip only costs the model a turn.
    if (const json& properties = spec.input_schema.value("properties", json::object());
        properties.contains("names") && !properties.contains("name") && arguments.contains("name") &&
        !arguments.contains("names") && arguments.at("name").is_string()) {
        arguments["names"] = json::array({arguments.at("name")});
        arguments.erase("name");
    }
    read_text_values(spec.input_schema.value("properties", json::object()), arguments);
    return detail::check_arguments(spec.input_schema, arguments, spec.quiet_properties);
}

// A changing command's result within run_tools: names instead of whole object descriptions, plus its
// plain values and notes. Warnings are gathered apart.
json brief(const json& data) {
    json out = json::object();
    for (const auto& [key, value] : data.items()) {
        if (key == "revision" || key == "warnings") continue;
        if (value.is_primitive()) {
            out[key] = value;
        } else if (value.is_object() && value.contains("name")) {
            out[key] = value["name"];
        } else if (value.is_array()) {
            json names = json::array();
            for (const json& item : value) {
                if (item.is_string()) names.push_back(item);
                else if (item.is_object() && item.contains("name")) names.push_back(item["name"]);
            }
            if (names.size() > 20) {
                const std::size_t more = names.size() - 20;
                names.erase(names.begin() + 20, names.end());
                names.push_back("... and " + std::to_string(more) + " more");
            }
            if (!names.empty()) out[key] = std::move(names);
        }
    }
    return out;
}

// What solving the relations did, for the result: who came along, which relations ended or broke.
void add_solved(const detail::SolveReport& report, json& data) {
    if (!data.is_object()) return;
    constexpr std::size_t kListed = 20;
    if (!report.followed.empty()) {
        json names = json::array();
        for (std::size_t i = 0; i < report.followed.size() && i < kListed; ++i) names.push_back(report.followed[i]);
        if (report.followed.size() > kListed) names.push_back("... and " + std::to_string(report.followed.size() - kListed) + " more");
        data["followed"] = std::move(names);
    }
    if (!report.notes.empty()) {
        json& notes = data["relations_ended"];
        for (std::size_t i = 0; i < report.notes.size() && i < kListed; ++i) notes.push_back(report.notes[i]);
    }
    if (!report.warnings.empty()) {
        json& warnings = data["warnings"];
        if (!warnings.is_array()) warnings = json::array();
        for (std::size_t i = 0; i < report.warnings.size() && i < kListed; ++i) warnings.push_back(report.warnings[i]);
    }
}

// Whether something was said of the object itself: with `followed`, being moved along does not count.
bool object_differs(const Object& a, const Object& b, bool followed) {
    if (!followed && !(a.transform == b.transform)) return true;
    return a.name != b.name || a.mesh != b.mesh || a.recipe != b.recipe || a.parent != b.parent || a.relations != b.relations || a.nudge != b.nudge || a.scatter != b.scatter ||
           a.visible != b.visible || a.collection != b.collection || !(a.material == b.material) || a.modifiers != b.modifiers ||
           !(a.animation == b.animation) || !(a.light == b.light) || !(a.camera == b.camera) || !(a.bone == b.bone) || a.shapes != b.shapes ||
           a.shape_values != b.shape_values || a.skin.bones != b.skin.bones;
}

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
    detail::register_body_commands(*this);
    detail::register_modifier_commands(*this);
    detail::register_lighting_commands(*this);
    detail::register_animation_commands(*this);
    detail::register_file_commands(*this);
    detail::register_render_commands(*this);
    detail::register_layout_commands(*this);
    detail::register_rig_commands(*this);
    detail::register_clip_commands(*this);
    detail::register_click_commands(*this);
    detail::register_shape_commands(*this);
    detail::register_cloth_commands(*this);
    detail::register_recipe_commands(*this);
    detail::register_relation_commands(*this);
    detail::register_document_commands(*this);
    detail::register_present_commands(*this);
    detail::register_help_command(*this);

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

    CommandSpec run_tools;
    run_tools.name = "run_tools";
    run_tools.description =
        "Run many tool calls in one call: use it whenever you already know the next several steps (all the "
        "furniture of a room, a set of lights, building something and then looking at it). Steps run in order "
        "and later ones can use objects that earlier ones made, by the names you gave them. All tools and "
        "argument names are checked before anything runs. If a step fails the rest are not run, the steps before it "
        "stay, and the result says which one failed: fix it and continue from there. The whole call is one "
        "undo step. The result is short: each step's object names and notes, every warning once, and only the "
        "last picture, so end with one capture_view.";
    run_tools.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "steps": {"type": "array", "minItems": 1, "maxItems": 500,
                      "items": {"type": "object",
                                "properties": {"tool": {"type": "string"}, "arguments": {"type": "object"}},
                                "required": ["tool"], "additionalProperties": false},
                      "description": "The calls, e.g. [{\"tool\": \"create_furniture\", \"arguments\": {\"kind\": \"table\", \"name\": \"Desk\"}}, {\"tool\": \"capture_view\"}]. Any tool but run_tools, undo and redo."}
        },
        "required": ["steps"],
        "additionalProperties": false
    })");
    run_tools.undoable = false;
    run_tools.composite = true;
    run_tools.destructive = true;  // a step may delete things
    run_tools.run = [this](Scene&, const json& args) { return run_steps(args.at("steps")); };
    add(std::move(run_tools));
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
        // Listed bare: the server instructions explain it once instead of in every tool.
        spec.input_schema["properties"][kExpectedRevision] = {{"type", "integer"}, {"minimum", 0}};
    }
    commands_.push_back(std::move(spec));
}

const CommandSpec* CommandProcessor::find(std::string_view name) const {
    const auto it = std::find_if(commands_.begin(), commands_.end(), [&](const CommandSpec& c) { return c.name == name; });
    return it == commands_.end() ? nullptr : &*it;
}

CommandResult CommandProcessor::execute(std::string_view name, const json& args) {
    return name == kDocumentTool ? execute_document(args) : execute_whole(name, args);
}

void CommandProcessor::keep_document(std::uint64_t number, json document, CommandResult& result) {
    if (!document.is_object() || document.empty()) return;
    if (number == 0) number = ++last_kept_;
    kept_documents_[number] = std::move(document);
    while (kept_documents_.size() > kKeptDocuments) kept_documents_.erase(kept_documents_.begin());
    const std::string n = std::to_string(number);
    result.data["kept"] = result.ok ? "as number " + n + ": {\"again\": " + n + ", \"dry_run\": false} applies it"
                                    : "the whole description is kept as number " + n + ": send only what to correct, e.g. {\"again\": " + n +
                                          ", \"objects\": {\"Table\": {\"material\": {\"roughness\": 0.5}}}}; null takes a field or object out";
}

CommandResult CommandProcessor::execute_document(const json& args) {
    const CommandSpec* spec = find(kDocumentTool);
    json document = args.is_null() ? json::object() : args;
    if (spec == nullptr || !document.is_object()) return execute_whole(kDocumentTool, args);
    read_text_values(spec->input_schema.value("properties", json::object()), document);
    std::uint64_t number = 0;
    if (document.contains(kAgain)) {
        const json again = document[kAgain];
        document.erase(kAgain);
        if (!again.is_number_integer() || again.get<std::int64_t>() < 1) {
            return CommandResult::failure("'again' must be the number a rejected description was kept as");
        }
        number = again.get<std::uint64_t>();
        const auto kept = kept_documents_.find(number);
        if (kept == kept_documents_.end()) {
            return CommandResult::failure("no description is kept as number " + std::to_string(number) + " (it was applied, or is too old): give the whole description, without 'again'");
        }
        // A slip in the correction itself must not get into what is kept.
        json checked = document;
        for (const auto& [key, value] : document.items()) {
            if (value.is_null()) checked.erase(key);
        }
        if (const std::string problem = detail::check_arguments(spec->input_schema, checked, spec->quiet_properties); !problem.empty()) {
            CommandResult result = CommandResult::failure(problem);
            keep_document(number, kept->second, result);
            return result;
        }
        document = detail::corrected_document(kept->second, std::move(document));
    }
    CommandResult result = execute_whole(kDocumentTool, document);
    if (result.ok && !result.data.contains("dry_run")) kept_documents_.erase(number);
    else keep_document(number, std::move(document), result);
    return result;
}

CommandResult CommandProcessor::execute_whole(std::string_view name, const json& args) {
    const CommandSpec* spec = find(name);
    if (spec == nullptr) {
        return CommandResult::failure("unknown command '" + std::string(name) + "'");
    }
    json arguments = args.is_null() ? json::object() : args;
    if (!arguments.is_object()) {
        return CommandResult::failure("arguments must be a JSON object");
    }
    // "Book {i}" in a list of names stands for all objects of that repeat, and answers name them so.
    const bool about_named = arguments.contains("names") || arguments.contains("name");
    const bool by_rules = scene_.rules() != nullptr && name != kDocumentTool && !spec->composite;
    if (by_rules && detail::has_formula(arguments)) {
        arguments = detail::Rules(scene_).spread(arguments);
    }
    if (const std::string problem = prepare_arguments(*spec, arguments); !problem.empty()) {
        return CommandResult::failure(problem);
    }
    std::optional<std::uint64_t> known;  // an older revision the change was made on: fine if it touches nothing changed since
    if (arguments.contains(kExpectedRevision)) {
        const json& expected = arguments.at(kExpectedRevision);
        if (!expected.is_number_unsigned()) {
            return CommandResult::failure("'expected_revision' must be a whole number from a previous result's 'revision'");
        }
        if (expected.get<std::uint64_t>() < revision_ && spec->undoable && !spec->replaces_scene) {
            known = expected.get<std::uint64_t>();
        } else if (expected.get<std::uint64_t>() != revision_) {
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
        if (result.ok && spec->makes_object) detail::record_recipe(*spec, scene_, arguments, result.data);
        if (result.ok && records_history && !spec->replaces_scene && !spec->solves) {
            ops::evaluate_modifiers(scene_);
            add_solved(detail::solve_relations(scene_, before), result.data);
        }
    } catch (const std::exception& e) {
        result = CommandResult::failure(e.what());
    }

    if (known && result.ok && records_history && !result.unchanged) {
        if (const std::string touched = conflict_since(*known, before, result.data); !touched.empty()) {
            result = CommandResult::failure("the scene changed since revision " + std::to_string(*known) + " (it is now " + std::to_string(revision_) +
                                            "), and this would change what another has changed: " + touched + ". Nothing was done: look at it again, then "
                                            "retry with expected_revision " + std::to_string(revision_) + " if your change still makes sense");
            result.data["revision"] = revision_;
        }
    }

    if (records_history) {
        if (!result.ok || result.unchanged) {
            scene_ = std::move(before);  // all or nothing
        } else {
            undo_.push_back(std::move(before));
            if (undo_.size() > kMaxUndo) {
                undo_.erase(undo_.begin());
            }
            redo_.clear();
            ++revision_;
            stamp_changes(undo_.back());
        }
    } else if (result.ok && !spec->read_only && !spec->composite) {
        ++revision_;  // undo, redo and set_time change the scene without an undo step of their own
    }
    if (result.ok && !spec->read_only) {
        ops::evaluate_modifiers(scene_);
        add_modifier_warnings(result);
    }
    if (result.ok && spec->replaces_scene) {
        note_second_look();
        corrections_due_ = false;
    }
    if (pending_saved_) {
        pending_saved_ = false;
        if (result.ok) {
            scene_file_ = std::move(pending_file_);
            saved_revision_ = revision_;
        }
    }
    if (result.ok && result.data.is_object() && (name == "capture_view" || name == "render_image" || name == "export_gltf" || result.data.contains("picture"))) {
        add_scene_warnings(result);
    }
    if (result.ok && result.data.is_object()) {
        if (scene_.rules() != nullptr && !spec->composite && name != "get_scene_document" && !(about_named && spec->read_only)) {
            result.data = detail::summed_up(result.data, detail::Rules(scene_).groups());
        }
        result.data["revision"] = revision_;
    }
    return result;
}

bool CommandProcessor::second_look_due() const {
    const auto left = std::count_if(looked_at_.begin(), looked_at_.end(), [&](ObjectId id) { return scene_.find(id) != nullptr; });
    return static_cast<std::size_t>(left) * 2 <= looked_at_.size();
}

void CommandProcessor::note_second_look() {
    looked_at_.clear();
    for (const Object& o : scene_.objects()) looked_at_.push_back(o.id);
    told_.clear();
}

void CommandProcessor::stamp_changes(const Scene& before) {
    for (const Object& o : scene_.objects()) {
        const Object* was = before.find(o.id);
        if (was == nullptr || object_differs(o, *was, false)) changed_at_[o.id] = revision_;
    }
    if (!(scene_.environment() == before.environment())) environment_changed_at_ = revision_;
}

std::string CommandProcessor::conflict_since(std::uint64_t known, const Scene& before, const json& result) const {
    const json followed = result.is_object() && result.contains("followed") ? result["followed"] : json::array();
    std::string names;
    int count = 0;
    for (const Object& was : before.objects()) {
        const auto at = changed_at_.find(was.id);
        if (at == changed_at_.end() || at->second <= known) continue;
        const Object* now = scene_.find(was.id);
        bool along = std::find(followed.begin(), followed.end(), was.name) != followed.end();
        if (now != nullptr && !along) {  // scattered copies are not listed one by one: they followed if their surface changed
            along = std::any_of(now->relations.begin(), now->relations.end(), [&](const Relation& r) {
                const Object *on = scene_.find(r.target), *on_was = before.find(r.target);
                return r.rooted && on != nullptr && on_was != nullptr && (on->shown_mesh() != on_was->shown_mesh() || !(on->transform == on_was->transform));
            });
        }
        if (now != nullptr && !object_differs(*now, was, along)) continue;
        if (++count <= 8) names += (names.empty() ? "'" : ", '") + was.name + "'";
    }
    if (count > 8) names += " and " + std::to_string(count - 8) + " more";
    if (environment_changed_at_ > known && !(scene_.environment() == before.environment())) names += std::string(names.empty() ? "" : ", ") + "the environment";
    return names;
}

void CommandProcessor::add_scene_warnings(CommandResult& result) {
    // Looking at or exporting the scene is when mistakes that are hard to see matter: say what the
    // scene check finds (check_scene gives the full list). What was said before is only counted: some of it is
    // meant (a window set into its wall), and repeating it with every picture buries what is new.
    // The same about several copies of a thing is one warning.
    constexpr std::size_t kListed = 8;
    const ops::SceneCheck check = ops::check_scene(scene_, detail::kCheckedIssues);
    // Through a camera: also whether something right in front of it hides the view.
    const json& data = result.data;
    const std::string view = data.value(data.contains("picture") ? "picture" : "view", json()).is_string()
                                 ? data[data.contains("picture") ? "picture" : "view"].get<std::string>() : std::string();
    const Object* camera = nullptr;
    if (data.contains("camera") && data["camera"].is_string()) {
        camera = scene_.find_by_name(data["camera"].get<std::string>());
    } else if (view.rfind("camera ", 0) == 0) {
        camera = scene_.find_by_name(view.substr(7));
    }
    float aspect = data.contains("picture") ? 4.0f / 3.0f : 0.0f;
    if (data.contains("width") && data.contains("height") && data["width"].is_number() && data["height"].is_number() && data["height"].get<float>() > 0.0f) {
        aspect = data["width"].get<float>() / data["height"].get<float>();
    }
    std::set<std::string> found;
    std::size_t known = 0, more = 0;
    std::string known_names;  // the first few of those told before, so that the AI knows which
    std::vector<std::pair<const ops::SceneIssue*, std::string>> unknown;  // with what told_ knows them by
    const auto tell = [&](const ops::SceneIssue& issue, std::string key) {
        for (const ObjectId id : issue.objects) key += " " + std::to_string(id);
        if (!found.insert(key).second) return;
        if (told_.count(key) != 0) {
            if (++known <= 3) {
                const Object* first = issue.objects.empty() ? nullptr : scene_.find(issue.objects.front());
                known_names += (known == 1 ? "" : ", ") + issue.kind + (first != nullptr ? " '" + first->name + "'" : std::string());
            }
        } else {
            unknown.emplace_back(&issue, std::move(key));
        }
    };
    for (const ops::SceneIssue& issue : check.issues) tell(issue, issue.kind);
    const std::string blocked = "view_blocked";
    const std::string here = camera != nullptr && aspect > 0.0f ? blocked + " from " + std::to_string(camera->id) + ":" : std::string();
    const std::optional<ops::SceneIssue> view_issue = !here.empty() ? ops::check_view(scene_, *camera, aspect) : std::nullopt;
    if (view_issue) tell(*view_issue, here);
    json fresh = json::array();
    std::vector<const ops::SceneIssue*> untold;
    for (const auto& [issue, key] : unknown) untold.push_back(issue);
    for (const auto& group : detail::alike(scene_, untold)) {
        if (fresh.size() == kListed) {
            more += group.size();
            continue;
        }
        fresh.push_back(detail::message_of(scene_, group));
        for (const auto& [issue, key] : unknown) {
            if (std::find(group.begin(), group.end(), issue) != group.end()) told_.insert(key);
        }
    }
    // What is gone is told again if it comes back; what could not be seen this time is kept.
    std::erase_if(told_, [&](const std::string& key) {
        if (found.count(key) != 0) return false;
        if (key.rfind(blocked, 0) == 0) return !here.empty() && key.rfind(here, 0) == 0;
        return check.issues.size() < detail::kCheckedIssues;
    });
    if (known > 0) {
        result.data["known_problems"] = std::to_string(known) + " named before " + (known == 1 ? "is" : "are") + " still there (" + known_names +
                                        (known > 3 ? ", ..." : "") + "): check_scene lists all";
    }
    if (more > 0) fresh.push_back("and " + std::to_string(more) + " more: check_scene lists them");
    if (fresh.empty()) return;
    json& list = result.data["warnings"];
    if (!list.is_array()) list = json::array();
    for (json& message : fresh) list.push_back(std::move(message));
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

CommandResult CommandProcessor::run_steps(const json& steps) {
    if (!steps.is_array() || steps.empty() || steps.size() > kMaxSteps) {
        return CommandResult::failure("'steps' must be a list of 1 to " + std::to_string(kMaxSteps) + " tool calls");
    }
    // Look over every step first, so a slip in the last one does not leave half the work done.
    std::vector<std::pair<std::string, json>> calls;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const json& step = steps[i];
        const std::string where = "step " + std::to_string(i + 1);
        const std::string nothing = "; nothing was run";
        if (!step.is_object() || !step.contains("tool") || !step["tool"].is_string()) {
            return CommandResult::failure(where + " needs a 'tool' name" + nothing);
        }
        for (const auto& [key, unused] : step.items()) {
            if (key != "tool" && key != "arguments") {
                return CommandResult::failure(where + ": unknown key '" + key + "' (the tool's arguments go in 'arguments')" + nothing);
            }
        }
        const std::string tool = step["tool"].get<std::string>();
        const CommandSpec* spec = find(tool);
        if (spec == nullptr) return CommandResult::failure(where + ": unknown tool '" + tool + "'" + nothing);
        if (spec->composite || tool == "undo" || tool == "redo") {
            return CommandResult::failure(where + ": " + tool + " cannot be a step of run_tools" + nothing);
        }
        json arguments = step.contains("arguments") && !step["arguments"].is_null() ? step["arguments"] : json::object();
        if (!arguments.is_object()) return CommandResult::failure(where + ": 'arguments' must be an object" + nothing);
        if (const std::string problem = prepare_arguments(*spec, arguments); !problem.empty()) {
            CommandResult result = CommandResult::failure(where + " (" + tool + "): " + problem + nothing);
            if (tool == kDocumentTool && !arguments.contains(kAgain)) keep_document(0, std::move(arguments), result);
            return result;
        }
        calls.emplace_back(tool, std::move(arguments));
    }

    // The steps record their history on an empty stack, which then becomes one step of the real one.
    Scene before = scene_;
    std::vector<Scene> history = std::move(undo_);
    undo_.clear();

    json done = json::array();
    json warnings = json::array();
    std::vector<ImageResult> images;
    std::string failure;
    json kept;  // what a failed apply_scene says of its description
    for (std::size_t i = 0; i < calls.size(); ++i) {
        const auto& [tool, arguments] = calls[i];
        CommandResult result = execute(tool, arguments);
        if (!result.ok) {
            failure = "step " + std::to_string(i + 1) + " (" + tool + ") failed: " + result.data.value("error", "failed");
            kept = result.data.value("kept", json());
            break;
        }
        if (result.data.contains("warnings") && result.data["warnings"].is_array()) {
            for (json& w : result.data["warnings"]) {
                if (std::find(warnings.begin(), warnings.end(), w) == warnings.end()) warnings.push_back(std::move(w));
            }
        }
        json entry;
        if (find(tool)->read_only) {  // asked for its answer: keep all of it
            entry = std::move(result.data);
            entry.erase("revision");
            entry.erase("warnings");
        } else {
            entry = brief(result.data);
        }
        entry["tool"] = tool;
        done.push_back(std::move(entry));
        if (!result.images.empty()) images = std::move(result.images);
    }

    const bool changed = !undo_.empty();
    undo_ = std::move(history);
    if (changed) {
        undo_.push_back(std::move(before));
        if (undo_.size() > kMaxUndo) undo_.erase(undo_.begin());
    }

    CommandResult result = failure.empty() ? CommandResult::success(json::object()) : CommandResult::failure(failure);
    if (!failure.empty()) {
        result.data["note"] = "steps done and kept: " + std::to_string(done.size()) + "; not run: " +
                              std::to_string(calls.size() - done.size() - 1);
        result.data["revision"] = revision_;
        if (!kept.is_null()) result.data["kept"] = std::move(kept);
    }
    result.data["steps"] = std::move(done);
    if (!warnings.empty()) result.data["warnings"] = std::move(warnings);
    result.images = std::move(images);
    return result;
}

CommandResult CommandProcessor::step_history(std::vector<Scene>& from, std::vector<Scene>& to, int steps, const char* verb) {
    if (steps < 1) {
        return CommandResult::failure("'steps' must be at least 1");
    }
    const Scene before = scene_;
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
    ++revision_;  // execute counts it once more when it is done
    stamp_changes(before);
    --revision_;
    return CommandResult::success({
        {"message", std::string(verb) + " " + std::to_string(done) + " change" + (done == 1 ? "" : "s")},
        {"undo_available", undo_.size()},
        {"redo_available", redo_.size()},
        {"object_count", scene_.objects().size()},
    });
}

}  // namespace shapeword
