#pragma once

#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// One cross-section of a loft: an outline around `at`.
struct LoftSection {
    glm::vec3 at{0.0f};
    glm::vec2 size{1.0f};             // width and height
    float round = 1.0f;               // 1: an ellipse, 0: a rectangle, between: a rectangle with ever softer corners
    std::vector<glm::vec2> outline;   // instead of size and round: its own shape, in meters around `at`
};

enum class LoftEnds { Flat, Round, Open };

// A smooth body through cross-sections, as a hull, a car, a bottle or a shoe has: the outlines are matched
// point by point, from the one farthest to the right on, and the surface curves through them (with `smooth`;
// else it runs straight from one to the next). Each section stands across the line through their places.
// Along level lines its x points right, seen from the first section toward the last, and y up; along an upright
// line x and y are the world's. Throws std::invalid_argument for bad input.
Mesh make_loft(const std::vector<LoftSection>& sections, bool smooth = true, LoftEnds ends = LoftEnds::Flat, int sides = 48);

}  // namespace shapeword::ops
