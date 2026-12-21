#pragma once

#include <array>
#include <cstddef>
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
// `kept`, if given, receives for each triangle of the result the triangle of `mesh` it came from.
SharedVertexMesh weld(const Mesh& mesh, std::vector<std::uint32_t>* kept = nullptr);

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

// New normals by angle (Blender's "shade auto smooth"): faces that meet at less than
// `smooth_angle_degrees` blend smoothly, sharper edges stay crisp. Unlike with_auto_smooth_normals it
// keeps the mesh's vertices apart where they were (texture seams); corners at one place share
// normals across them. Faces count by their angle at the corner. Shared like flat_shaded.
Mesh smooth_shaded(const Mesh& mesh, float smooth_angle_degrees);
std::shared_ptr<const Mesh> smooth_shaded(const std::shared_ptr<const Mesh>& mesh, float smooth_angle_degrees);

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

// The part of the mesh where `distance` (one per vertex, as to a plane) is at least 0; triangles
// that cross are cut, the new corners shared along each cut edge. The cut stays open.
Mesh keep_above(const Mesh& mesh, const std::vector<float>& distance);

// Joins vertices closer than `distance` whose texture coordinates match and whose normals point
// within 60 degrees of each other, averaging those normals: the seam of a mirror or an array
// disappears. Drops vertices left unused. Returns how many were joined.
std::size_t merge_close(Mesh& mesh, float distance);

// Triangles that fill a flat face given as loops of points: outlines, and holes inside them (a loop
// inside one other is a hole, inside two an island in it, and so on), whichever way each loop runs.
// Each triangle holds three indices into all the loops' points one after another. A face that will
// not fill this way (loops that cross) is filled loop by loop instead.
std::vector<std::array<std::size_t, 3>> triangulate_loops(const std::vector<std::vector<glm::dvec3>>& loops);

}  // namespace shapeword::ops
