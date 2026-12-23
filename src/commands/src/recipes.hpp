#pragma once

#include <glm/mat4x4.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"

namespace shapeword::detail {

// Notes on the object a tool with makes_object just made which arguments made it (Object::recipe).
void record_recipe(const CommandSpec& spec, Scene& scene, const nlohmann::json& arguments, const nlohmann::json& result);

// {"tool", "arguments", "face_edits"} for get_scene; null when the object has no recipe that holds.
nlohmann::json recipe_to_json(const Object& object);

// Makes the object anew with a create tool and all of its arguments, in place: its name, placement,
// modifiers, relations, animation and children stay. The face edits are made again when the tool is the
// one that made it, or replaced by `edits` (edit_faces' arguments without the name, each with an
// optional 'from': see edit_placement).
CommandResult rebuild_object(const CommandProcessor& processor, Scene& scene, ObjectId id, const std::string& tool,
                             const nlohmann::json& arguments, const nlohmann::json* edits);

// Where a face edit of a scene document counts its object as standing: at the origin, unturned, unless
// its 'from' (taken out of `edit`) says otherwise.
glm::mat4 edit_placement(nlohmann::json& edit, const glm::vec3& scale);

// What a recipe makes, without its face edits, in a scene of its own.
Scene fresh_build(const CommandProcessor& processor, const Recipe& recipe, ObjectId& root);

// The edit_faces tool. With `placement` the object counts as standing there instead of where it is:
// for making an edit again as it was first made.
CommandResult edit_faces(Scene& scene, const nlohmann::json& args, const glm::mat4* placement);

}  // namespace shapeword::detail
