#pragma once

#include <string>

#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::detail {

// set_environment's looks: 'interior' lights a room by day, 'evening' a room or street with its lamps on. The
// surroundings, the sun, film tones and exposure are set, but for what `given` (the call's own arguments) says of
// them, and lights are added: in each window, and a soft fill from the side left open. They replace those of an
// earlier look; 'none' only takes these away. Lights made otherwise stay. Returns what was done, for the result.
// The modifiers must be up to date.
nlohmann::json apply_look(Scene& scene, const std::string& look, const nlohmann::json& given);

}  // namespace shapeword::detail
