#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// Positions with shared vertices and no normals: the form booleans and normal generation work on.
struct SharedVertexMesh {
    std::vector<glm::vec3> positions;
    std::vector<std::uint32_t> indices;  // three per triangle
};

// Merges vertices closer than a tolerance scaled to the mesh size, and drops triangles that collapse.
SharedVertexMesh weld(const Mesh& mesh);

// Builds a renderable mesh: faces meeting at less than `smooth_angle_degrees` share smooth normals,
// sharper edges stay crisp (like Blender's auto smooth). Each face counts by its area, or with
// `by_corner_angle` by its angle at the vertex, which does not depend on how a surface happens to be
// cut into triangles (thin slivers left by booleans then count as little as they show).
// `ignore(face, vertex)`, if given, leaves a face out of the normal at one of its corners (a bevel's
// strip at the line where it meets the surface, so that line keeps the surface's own normal).
Mesh with_auto_smooth_normals(const SharedVertexMesh& geometry, float smooth_angle_degrees = 40.0f, bool by_corner_angle = false,
                              const std::function<bool(std::uint32_t face, std::uint32_t vertex)>& ignore = {});

// Every triangle with its own three corners and its face's normal: the faceted look of low-poly
// models (Blender's "shade flat"). Texture coordinates are kept.
Mesh flat_shaded(const Mesh& mesh);
// The same, shared: copies of one mesh (scattered objects) get one faceted mesh.
std::shared_ptr<const Mesh> flat_shaded(const std::shared_ptr<const Mesh>& mesh);

// Applies a transform to positions and normals; flips the winding if the transform mirrors.
Mesh transformed(const Mesh& mesh, const glm::mat4& matrix);

// Appends `other` to `mesh`.
void append(Mesh& mesh, const Mesh& other);

// True if every edge is shared by exactly two triangles: a closed surface without holes.
bool is_closed(const Mesh& mesh);

// Enclosed volume of a closed mesh (positive when the normals face outward).
double signed_volume(const Mesh& mesh);

// `count` copies, each shifted by `offset` from the previous one. Throws std::invalid_argument.
Mesh array(const Mesh& mesh, int count, const glm::vec3& offset);

// The mesh plus its mirror image across the plane through the origin perpendicular to `axis` (0, 1 or 2).
Mesh mirrored(const Mesh& mesh, int axis);

}  // namespace shapeword::ops
