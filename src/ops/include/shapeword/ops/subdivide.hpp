#pragma once

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// Catmull-Clark subdivision, `levels` times (1..5). Pairs of coplanar triangles that form a
// convex quad are first merged back into quads, so boxes and cylinders smooth symmetrically, the
// way they do in Blender. Open edges (like a plane's border) stay in place as boundaries.
// The result has smooth normals. Throws std::invalid_argument for bad levels or non-manifold edges.
struct SubdivisionOptions {
    bool simple = false;        // only split the faces, keeping the shape (Blender's Simple)
    float crease = 0.0f;        // 0..1: how long edges sharper than crease_angle stay sharp; 1 for ever
    float crease_angle = 30.0f;  // degrees between faces
};

Mesh subdivide(const Mesh& mesh, int levels, const SubdivisionOptions& options = {});

}  // namespace shapeword::ops
