#pragma once

#include <memory>
#include <vector>

#include <glm/vec4.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// MikkTSpace tangent frames, the ones normal maps are baked against in Blender and glTF, one per
// corner (in the order of mesh.indices). xyz is the tangent along the image's +X, w the sign of the
// bitangent: bitangent = cross(normal, tangent) * w points up the image (+Y of the normal map). Empty
// when the mesh has no texture coordinates.
std::vector<glm::vec4> mikk_tangents(const Mesh& mesh);

// mikk_tangents kept between calls, found by the mesh's content: moving an object or rendering the
// next animation frame rebuilds its mesh unchanged, and its frames (about 1.7 s for a million
// triangles) are not made again. Holds frames for up to 8 million corners (128 MB); the least recently
// used go first.
std::shared_ptr<const std::vector<glm::vec4>> shared_mikk_tangents(const Mesh& mesh);

}  // namespace shapeword::ops
