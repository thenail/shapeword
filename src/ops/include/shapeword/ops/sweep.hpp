#pragma once

#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// A circle of `sides` points with the given radius, for use as a sweep profile.
std::vector<glm::vec2> circle_profile(float radius, int sides);

// Sweeps a flat profile along a 3D path, making a closed solid: pipes, cables, handles, railings,
// frames. With `smooth` the path is a curve through the points (Catmull-Rom); without, it is a
// polyline with mitred corners. A `closed_path` loops back to its first point (a ring); otherwise
// both ends are capped. The profile is drawn in the plane across the path: x points sideways,
// y "up" (as near world +Z as the path allows). `scales` (empty, or one per path point, each > 0)
// sizes the profile at each point, eased smoothly between them: a horn, a branch, a tapered handle.
// Throws std::invalid_argument for bad input.
Mesh make_sweep(const std::vector<glm::vec3>& path, const std::vector<glm::vec2>& profile, bool smooth = true,
                bool closed_path = false, const std::vector<float>& scales = {});

}  // namespace shapeword::ops
