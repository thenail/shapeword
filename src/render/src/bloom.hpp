#pragma once

#include <vector>

#include <glm/vec3.hpp>

namespace shapeword::render::detail {

// Light much brighter than white spills over its surroundings, as in a camera's lens: only what is above white at
// this exposure spreads, up to 50 times white, blurred at three widths that follow the picture's height, so a small
// draft looks like the large picture. `amount` 0 changes nothing.
void add_bloom(std::vector<glm::vec3>& light, int width, int height, float amount, float exposure);

}  // namespace shapeword::render::detail
