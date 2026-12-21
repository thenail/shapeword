#pragma once

#include <manifold/cross_section.h>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops::detail {

struct RoundedExtrusion {
    Mesh mesh;
    float bevel = 0.0f;  // the rounding used: less than asked where thin parts would not take it
};

// Extrudes a cross-section from z = 0 to `depth` with its front and back edges rounded over
// `segments` steps by `bevel` meters (1 step is a chamfer), as Blender's text and curve bevel: the
// side walls keep the outline, the faces are inset by the bevel. The bevel is at most half the depth
// and is made smaller until no part of the outline, inset, crosses another (thin strokes).
RoundedExtrusion rounded_extrude(const manifold::CrossSection& section, float depth, float bevel, int segments, float smooth_angle);

}  // namespace shapeword::ops::detail
