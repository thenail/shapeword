#pragma once

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

struct BevelResult {
    Mesh mesh;
    float used_width = 0.0f;  // smaller than requested when the geometry was too small for it
};

// Rounds (or with segments == 1, chamfers) every edge whose faces meet at more than
// `angle_degrees`, with radius `width`. Convex edges are rounded off, concave ones filled in.
// Works on closed solids made of flat faces (boxes, extrusions, boolean results) and on curved
// ones whose sharp edges form loops (holes drilled into a ball or through a can's side, a
// cylinder's rims); the gentle creases between the small facets of a curved surface stay smooth.
// If `width` does not fit, a smaller width is used and reported.
// Throws std::invalid_argument for open meshes and geometry it cannot handle.
BevelResult bevel(const Mesh& mesh, float width, int segments = 3, float angle_degrees = 30.0f);

}  // namespace shapeword::ops
