#pragma once

#include <cmath>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

struct BevelResult {
    Mesh mesh;
    float used_width = 0.0f;  // smaller than requested when the geometry was too small for it
};

// Which of the sharp edges a bevel rounds (all by default): those running along one of the mesh's
// axes (within 10 degrees), and those lying inside a box (both ends, in the mesh's own space).
struct BevelEdges {
    int along = -1;  // 0 x, 1 y, 2 z; -1 any way
    bool boxed = false;
    glm::vec3 low{0.0f}, high{0.0f};

    bool picks(const glm::vec3& a, const glm::vec3& b) const {
        if (along >= 0) {
            const glm::vec3 d = b - a;
            const float length = glm::length(d);
            if (!(length > 0.0f) || std::abs(d[along]) < 0.985f * length) return false;
        }
        if (boxed) {
            for (const glm::vec3* p : {&a, &b}) {
                for (int k = 0; k < 3; ++k) {
                    const float margin = 1e-5f * (1.0f + std::abs((*p)[k]));
                    if ((*p)[k] < low[k] - margin || (*p)[k] > high[k] + margin) return false;
                }
            }
        }
        return true;
    }
};

// Rounds (or with segments == 1, chamfers) every edge whose faces meet at more than
// `angle_degrees`, with radius `width`. Convex edges are rounded off, concave ones filled in.
// Works on closed solids made of flat faces (boxes, extrusions, boolean results) and on curved
// ones whose sharp edges form loops (holes drilled into a ball or through a can's side, a
// cylinder's rims); the gentle creases between the small facets of a curved surface stay smooth.
// If `width` does not fit, the widest that does is used and reported. `profile` shapes the
// rounding: 0.5 round, 0.25 a straight chamfer, toward 1 squarer, toward 0 hollowed in.
// Throws std::invalid_argument for open meshes and geometry it cannot handle.
// `edges` narrows that to some of them.
BevelResult bevel(const Mesh& mesh, float width, int segments = 3, float angle_degrees = 30.0f, float profile = 0.5f,
                  const BevelEdges& edges = {});

}  // namespace shapeword::ops
