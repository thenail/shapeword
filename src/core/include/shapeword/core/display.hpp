#pragma once

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

// Turns a linear scene color into what the screen shows, 0..1 and sRGB encoded, the way both
// renders and the viewer do: first scaled by 2^exposure, then either clipped (Standard: anything
// brighter than white is white) or passed through AgX, which rolls bright light off gently and
// desaturates it toward white like film, so white surfaces in strong light keep their shading.
// AgX is fitted to Blender 5.2's own output (within 1/255 on average). The viewer's shaders carry
// the same math.
glm::vec3 display_color(const glm::vec3& linear, ViewTransform view, float exposure);

}  // namespace shapeword
