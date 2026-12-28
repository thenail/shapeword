// set_recipe: changing how an object was made. The recipe is the tool call that made it; changing it
// runs that tool again in a scene of its own and puts the new shape in the object's place.

#include <algorithm>
#include <cmath>
#include <functional>
#include <set>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>

#include "args.hpp"
#include "body_commands.hpp"
#include "layout.hpp"
#include "recipes.hpp"
#include "scene_commands.hpp"
#include "shapeword/ops/modifiers.hpp"

namespace shapeword::detail {
namespace {

// Where the object is and what it is called: its own fields, not part of how it was made.
constexpr const char* kPlacement[] = {"name", "location", "rotation", "scale", "expected_revision"};

// The tools that take set_material's fields give their look to the object's material, which stays
// as it is set. The generators' colors are arguments like their sizes: they color several parts.
bool look_is_material(const CommandSpec& spec) { return !spec.quiet_properties.empty(); }

bool is_material_field(const std::string& key) {
    return key == "material" || key == "color" || key == "roughness" || key == "metallic" || material_quiet_properties().contains(key);
}

// Generator arguments that change how the parts look.
bool changes_look(const json& changes) {
    static const std::set<std::string> look = {"material", "color", "accent_color", "trunk_color", "leaf_color", "faceted", "style", "kind", "light"};
    return std::any_of(changes.items().begin(), changes.items().end(), [](const auto& item) { return look.count(item.key()) != 0; });
}

struct Built {
    Scene scene;
    ObjectId root = 0;
    json data;
};

Built build(const CommandSpec& maker, const json& arguments) {
    if (const std::string problem = check_arguments(maker.input_schema, arguments); !problem.empty()) throw std::invalid_argument(problem);
    Built built;
    CommandResult result = maker.run(built.scene, arguments);
    if (!result.ok) throw std::invalid_argument(result.data.value("error", "it could not be made"));
    built.root = built.scene.find_by_name(result.data.at("created").at("name").get<std::string>())->id;
    built.data = std::move(result.data);
    return built;
}

const Object* part_of(const Scene& scene, ObjectId root, const std::string& part) {
    for (const ObjectId id : scene.children(root)) {
        const Object* child = scene.find(id);
        if (child->recipe_part == part) return child;
    }
    return nullptr;
}

void require_recipe(const Scene& scene, ObjectId id) {
    {
        const Object& object = *scene.find(id);
        const std::string name = "'" + object.name + "'";
        if (!object.recipe && !object.recipe_part.empty() && object.parent != 0) {
            throw std::invalid_argument(name + " is a part of '" + scene.find(object.parent)->name + "': change that object's recipe");
        }
        if (!object.recipe) {
            throw std::invalid_argument(name + " has no recipe: it was not made by a create tool (shapes, text, trees, rocks, furniture, backdrops), or comes from a "
                                               "scene file saved before recipes were kept. Make it anew to give it one");
        }
        if (!object.recipe_holds()) {
            throw std::invalid_argument(name + " no longer has the shape its recipe made: a command such as boolean or apply_modifiers "
                                               "has replaced it. Undo that, or make the object anew");
        }
    }
}

CommandResult set_recipe(const CommandProcessor& processor, Scene& scene, const json& args) {
    const ObjectId id = require_object(scene, required_string(args, "name")).id;
    if (scene.find(id)->scatter) {
        json arguments = scatter_arguments(scene, *scene.find(id));
        if (arguments.is_null()) throw std::invalid_argument("what '" + scene.find(id)->name + "' was scattered from or over is gone: use scatter_objects");
        if (!args.at("arguments").is_object() || args.at("arguments").empty()) throw std::invalid_argument("'arguments' must be an object with at least one argument to change");
        for (const auto& [key, value] : args.at("arguments").items()) {
            if (key == "group" || key == "hide_source") throw std::invalid_argument("'" + key + "' is not part of the recipe");
            if (value.is_null()) arguments.erase(key);
            else arguments[key] = value;
        }
        const CommandSpec* spec = processor.find("scatter_objects");
        if (const std::string problem = check_arguments(spec->input_schema, arguments, spec->quiet_properties); !problem.empty()) throw std::invalid_argument(problem);
        CommandResult result = scatter_again(scene, id, arguments);
        if (result.ok) result.data["recipe"] = {{"tool", "scatter_objects"}, {"arguments", std::move(arguments)}};
        return result;
    }
    require_recipe(scene, id);
    const Recipe old = *scene.find(id)->recipe;
    const CommandSpec* maker = processor.find(old.tool);
    // A recipe can come from a scene file: only tools that make objects are ever run from one.
    if (maker == nullptr || !maker->makes_object) throw std::invalid_argument("its recipe names '" + old.tool + "', which does not make objects");

    const json& changes = args.at("arguments");
    if (!changes.is_object() || changes.empty()) throw std::invalid_argument("'arguments' must be an object with at least one argument to change");
    json arguments = json::parse(old.arguments);
    for (const auto& [key, value] : changes.items()) {
        if (std::find(std::begin(kPlacement), std::end(kPlacement), key) != std::end(kPlacement)) {
            throw std::invalid_argument("'" + key + "' is not part of the recipe: use " + (key == "name" ? "rename_object" : "set_transform"));
        }
        if (look_is_material(*maker) && is_material_field(key)) {
            throw std::invalid_argument("'" + key + "' is not part of the recipe: use set_material");
        }
        if (value.is_null()) {
            arguments.erase(key);
        } else if (old.tool == "create_body" && value.is_object() && arguments.contains(key)) {
            merge_figure(arguments[key], value);
        } else {
            arguments[key] = value;
        }
    }

    return rebuild_object(processor, scene, id, old.tool, arguments, nullptr);
}

}  // namespace

CommandResult rebuild_object(const CommandProcessor& processor, Scene& scene, ObjectId id, const std::string& tool, const json& arguments, const json* edits) {
    const CommandSpec* maker = processor.find(tool);
    if (maker == nullptr || !maker->makes_object) throw std::invalid_argument("'" + tool + "' does not make objects");
    if (tool == "create_body") {
        const Object& object = *scene.find(id);
        if ((edits != nullptr && !edits->empty()) || (object.recipe_holds() && !object.recipe->edits.empty())) {
            throw std::invalid_argument("a body takes no face edits: use its 'marks', 'carve' and joints");
        }
        if (object.shapes) throw std::invalid_argument("'" + object.name + "' has shape keys fitted to its present shape, which a rebuilt one would not match");
        if (const std::string problem = check_arguments(maker->input_schema, arguments); !problem.empty()) throw std::invalid_argument(problem);
        CommandResult result = rebuild_body(scene, id, arguments);
        result.data["recipe"] = recipe_to_json(*scene.find(id));
        return result;
    }
    Recipe old;  // empty when it was made another way, or not by a recipe
    {
        const Object& object = *scene.find(id);
        if (object.shapes || object.skin.bound()) {
            throw std::invalid_argument("'" + object.name + "' has shape keys or bones fitted to its present shape, which a rebuilt one would not match");
        }
        if (object.recipe_holds()) old = *object.recipe;
    }
    const bool same_tool = old.tool == tool;
    json changes = json::object();
    if (same_tool) {
        const json was = json::parse(old.arguments);
        for (const auto& [key, value] : arguments.items()) {
            if (!was.contains(key) || was[key] != value) changes[key] = value;
        }
        for (const auto& [key, value] : was.items()) {
            if (!arguments.contains(key)) changes[key] = nullptr;
        }
    } else {
        old = {};
        // Another kind of thing: the parts of the old one go.
        for (const ObjectId child : scene.children(id)) {
            if (!scene.find(child)->recipe_part.empty()) scene.remove(child);
        }
    }

    Built built = build(*maker, arguments);
    json warnings = built.data.value("warnings", json::array());
    Recipe recipe;
    recipe.tool = tool;
    recipe.arguments = arguments.dump(-1, ' ', false, json::error_handler_t::replace);
    {
        const Object& root = *built.scene.find(built.root);
        if (root.recipe) recipe.origin = root.recipe->origin;
    }

    // The face edits again, in the order they were made, where the object stood when each was made.
    const glm::vec3 shift = same_tool ? recipe.origin - old.origin : glm::vec3(0.0f);
    if (edits != nullptr) {
        old.edits.clear();
        for (const json& given : *edits) {
            Recipe::Edit edit;
            json call = given;
            edit.placement = edit_placement(call, scene.find(id)->transform.scale);
            edit.arguments = call.dump(-1, ' ', false, json::error_handler_t::replace);
            old.edits.push_back(std::move(edit));
        }
    }
    for (std::size_t i = 0; i < old.edits.size(); ++i) {
        Recipe::Edit edit = old.edits[i];
        if (edits == nullptr) edit.placement = glm::translate(edit.placement, shift);
        json call = json::parse(edit.arguments);
        call["name"] = built.scene.find(built.root)->name;
        const std::string which = "face edit " + std::to_string(i + 1) + " of " + std::to_string(old.edits.size()) + " (" + edit.arguments + ")";
        CommandResult result;
        try {
            result = edit_faces(built.scene, call, &edit.placement);
        } catch (const std::exception& e) {
            throw std::invalid_argument(which + " no longer works on the new shape, so nothing was changed: " + e.what());
        }
        const std::size_t faces = result.data.at("picked").at("faces").get<std::size_t>();
        if (edits != nullptr) {
            for (const json& w : result.data.value("warnings", json::array())) warnings.push_back(w);
        } else if (faces != edit.faces) {
            warnings.push_back(which + " picked " + std::to_string(faces) + " faces, not " + std::to_string(edit.faces) + " as before: look at the result");
        }
        edit.faces = faces;
        recipe.edits.push_back(std::move(edit));
    }

    // What the old recipe made, to tell what was changed by hand since: parts deleted or moved stay so.
    std::vector<ObjectId> new_parts = built.scene.children(built.root);
    json changed_parts = json::array();
    const bool look = !look_is_material(*maker) && (!same_tool || changes_look(changes));
    const Bounds before = scene.world_bounds(*scene.find(id));
    if (!new_parts.empty() || !scene.children(id).empty()) {
        Built original;
        try {
            if (same_tool) original = build(*maker, json::parse(old.arguments));
        } catch (const std::exception&) {
            original = {};
        }
        for (const ObjectId part_id : new_parts) {
            const Object& part = *built.scene.find(part_id);
            const Object* was = original.root != 0 ? part_of(original.scene, original.root, part.recipe_part) : nullptr;
            const Object* present = part_of(scene, id, part.recipe_part);
            if (present == nullptr) {
                if (was != nullptr) continue;  // deleted since
                Object added = part;
                added.id = 0;
                added.parent = id;
                added.name = scene.find(id)->name + part.recipe_part;
                added.recipe_mesh = added.mesh;
                changed_parts.push_back(scene.find(scene.add(std::move(added)))->name);
                continue;
            }
            Object& object = *scene.find(present->id);
            if (object.mesh && !object.part_holds()) {
                warnings.push_back("'" + object.name + "' was reshaped since it was made and stays as it is");
                continue;
            }
            object.mesh = part.mesh;
            object.recipe_mesh = part.mesh;
            if (look) {
                object.material = part.material;
                object.light = part.light;
            }
            if (was != nullptr && glm::length(object.transform.translation - was->transform.translation) < 1e-4f) {
                object.transform.translation = part.transform.translation;
            }
            changed_parts.push_back(object.name);
        }
        // Parts the new recipe no longer makes (a lamp's light, switched off).
        for (const ObjectId child : scene.children(id)) {
            const std::string part = scene.find(child)->recipe_part;
            if (!part.empty() && part_of(built.scene, built.root, part) == nullptr) scene.remove(child);
        }
    }

    Object& object = *scene.find(id);
    const Object& root = *built.scene.find(built.root);
    object.mesh = root.mesh;
    object.kind = root.kind;
    if (look) object.material = root.material;
    object.transform.translation += glm::mat3(object.transform.matrix()) * shift;  // a tube's path stays where it is
    object.recipe = std::make_shared<const Recipe>(recipe);
    object.recipe_mesh = object.mesh;

    json result = {{"updated", describe(scene, object)}, {"recipe", recipe_to_json(object)}};
    if (!changed_parts.empty()) result["parts"] = changed_parts;
    const Bounds after = scene.world_bounds(*scene.find(id));
    const bool rests = std::any_of(object.relations.begin(), object.relations.end(), [](const Relation& r) { return (r.owns() & Relation::kZ) != 0; });
    if (!rests && !before.empty && !after.empty && (std::abs(after.min.z - before.min.z) > 1e-4f || std::abs(after.max.z - before.max.z) > 1e-4f)) {
        const auto mm = [](float v) { return json(std::round(static_cast<double>(v) * 1000.0) / 1000.0).dump(); };
        result["note"] = "it now reaches from z = " + mm(after.min.z) + " to " + mm(after.max.z) + " (before: " + mm(before.min.z) + " to " +
                         mm(before.max.z) + "); place_on rests it again, and keeps it so";
    }
    for (const ObjectId child : scene.children(id)) {
        if (scene.find(child)->kind == "hair") warnings.push_back("'" + scene.find(child)->name + "' grows on the old shape: call grow_hair again");
    }
    if (!warnings.empty()) result["warnings"] = warnings;
    return CommandResult::success(result);
}

glm::mat4 edit_placement(json& edit, const glm::vec3& scale) {
    Transform from;
    from.scale = scale;
    if (edit.contains("from")) {
        const json& place = edit.at("from");
        if (!place.is_object()) throw std::invalid_argument("an edit's 'from' must be {\"location\", \"rotation\", \"scale\"}");
        apply_transform_args(from, place);
        edit.erase("from");
    }
    return from.matrix();
}

Scene fresh_build(const CommandProcessor& processor, const Recipe& recipe, ObjectId& root) {
    const CommandSpec* maker = processor.find(recipe.tool);
    if (maker == nullptr || !maker->makes_object) throw std::invalid_argument("its recipe names '" + recipe.tool + "', which does not make objects");
    Built built = build(*maker, json::parse(recipe.arguments));
    root = built.root;
    return std::move(built.scene);
}

void record_recipe(const CommandSpec& spec, Scene& scene, const json& arguments, const json& result) {
    if (!result.contains("created") || !result["created"].is_object()) return;
    Object* object = scene.find_by_name(result["created"].value("name", ""));
    if (object == nullptr || !object->mesh) return;
    Recipe recipe;
    if (object->recipe) recipe.origin = object->recipe->origin;  // noted by the tool
    recipe.tool = spec.name;
    json kept = arguments;
    for (const char* key : kPlacement) kept.erase(key);
    if (look_is_material(spec)) {
        for (const auto& [key, unused] : arguments.items()) {
            if (is_material_field(key)) kept.erase(key);
        }
    }
    recipe.arguments = kept.dump(-1, ' ', false, json::error_handler_t::replace);
    object->recipe = std::make_shared<const Recipe>(std::move(recipe));
    object->recipe_mesh = object->mesh;
}

json recipe_to_json(const Object& object) {
    if (!object.recipe_holds()) return nullptr;
    json result = {{"tool", object.recipe->tool}, {"arguments", json::parse(object.recipe->arguments)}};
    if (!object.recipe->edits.empty()) {
        json edits = json::array();
        for (const Recipe::Edit& e : object.recipe->edits) edits.push_back(json::parse(e.arguments));
        result["face_edits"] = std::move(edits);
    }
    return result;
}

void register_recipe_commands(CommandProcessor& processor) {
    CommandSpec c;
    c.name = "set_recipe";
    c.description =
        "Change how an object was made and rebuild it in place: a table's dimensions, a box's bevel, a text's words, a "
        "tree's seed, a vase's profile. Use this instead of scaling (which stretches details) or deleting and "
        "making it again: its name, placement, material, modifiers, animation and children stay, and edit_faces "
        "changes are made again on the new shape. On the group of scatter_objects' copies it scatters them again. Works on anything a create tool made; get_scene with 'names' "
        "shows each object's recipe. What it stands on and what stands on it (place_on, set_relations) stays true; "
        "other shapes centered on their location grow both ways.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "name": {"type": "string", "description": "Object to rebuild."},
            "arguments": {"type": "object", "description": "Only the arguments to change, as its create tool takes them, e.g. {\"dimensions\": [1.6, 0.9, 0.95]}; null puts one back to its default. Not placement (set_transform) or, for shapes, material (set_material)."}
        },
        "required": ["name", "arguments"],
        "additionalProperties": false
    })");
    c.run = [&processor](Scene& scene, const json& args) { return set_recipe(processor, scene, args); };
    processor.add(std::move(c));
}

}  // namespace shapeword::detail
