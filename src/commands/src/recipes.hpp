#pragma once

#include <glm/mat4x4.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"

namespace shapeword::detail {

// Notes on the object a tool with makes_object just made which arguments made it (Object::recipe).
void record_recipe(const CommandSpec& spec, Scene& scene, const nlohmann::json& arguments, const nlohmann::json& result);

// {"tool", "arguments", "face_edits"} for get_scene; null when the object has no recipe that holds.
nlohmann::json recipe_to_json(const Object& object);

// The edit_faces tool. With `placement` the object counts as standing there instead of where it is:
// for making an edit again as it was first made.
CommandResult edit_faces(Scene& scene, const nlohmann::json& args, const glm::mat4* placement);

}  // namespace shapeword::detail
