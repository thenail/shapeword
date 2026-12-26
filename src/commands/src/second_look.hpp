#pragma once

#include "shapeword/commands/command_processor.hpp"
#include "shapeword/render/path_tracer.hpp"

namespace shapeword::detail {

// The critical look before a final picture: a small render through its camera, what can be measured in it and in
// the scene, and questions only whoever knows the request can answer. Saves nothing. The modifiers must be up to date.
CommandResult second_look(const Scene& scene, render::RenderSettings settings);

}  // namespace shapeword::detail
