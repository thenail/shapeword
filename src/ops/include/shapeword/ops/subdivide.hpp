#pragma once

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// Catmull-Clark subdivision, `levels` times (1..5). Pairs of coplanar triangles that form a
// convex quad are first merged back into quads, so boxes and cylinders smooth symmetrically, the
// way they do in Blender. Open edges (like a plane's border) stay in place as boundaries.
// The result has smooth normals. Throws std::invalid_argument for bad levels or non-manifold edges.
Mesh subdivide(const Mesh& mesh, int levels);

}  // namespace shapeword::ops
