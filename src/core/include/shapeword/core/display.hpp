#pragma once

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

// Turns a linear scene color into what the screen shows, 0..1 and gamma-2.2 encoded, the way both
// renders and the viewer do: first scaled by 2^exposure, then either clipped (Standard: anything
// brighter than white is white) or passed through AgX, which rolls bright light off gently and
// desaturates it toward white like film, so white surfaces in strong light keep their shading.
// AgX is a fit of Blender's (Troy Sobotka's AgX, minimal version by Benjamin Wrensch). The viewer's
// shaders carry the same math.
glm::vec3 display_color(const glm::vec3& linear, ViewTransform view, float exposure);

}  // namespace shapeword
