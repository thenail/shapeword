#pragma once

#include <optional>
#include <string>

#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

namespace shapeword::detail {

// The critical look before a final picture: a small render through its camera, what can be measured in it and in
// the scene, and questions only whoever knows the request can answer. Saves nothing. The modifiers must be up to date.
CommandResult second_look(const Scene& scene, render::RenderSettings settings);

// That the frame cuts off the main thing, the largest one over the middle of the picture; nothing for a close-up.
std::optional<std::string> cut_subject(const Scene& scene, const Object& camera, float aspect);

}  // namespace shapeword::detail
