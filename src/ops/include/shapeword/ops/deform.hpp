#pragma once

// Deformations for the modifier stack. All work on a mesh in the object's sized frame (meters along
// its own axes). Axes are 0 (x), 1 (y) and 2 (z).

#include <cstdint>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// Bend, twist and taper act along `axis`, from the low end of the shape (which stays where it is) to
// the high end. They first split edges that are long along the axis (see refine_along), so even a
// plain box bends smoothly, and keep the mesh's sharp edges and texture coordinates.

// Curves the shape by `angle_degrees` over its length toward `toward` (another axis; negative angles
// bend the other way), like Blender's simple deform bend. Throws std::invalid_argument for equal axes.
Mesh bend(const Mesh& mesh, int axis, int toward, float angle_degrees);
// Turns each slice about the shape's center line, by `angle_degrees` at the high end.
Mesh twist(const Mesh& mesh, int axis, float angle_degrees);
// Scales each slice about the center line: 1 at the low end, `factor` at the high end.
Mesh taper(const Mesh& mesh, int axis, float factor);

// Smooth value noise in [-1, 1] (four octaves, the same everywhere): displace's and the volumes'.
float fractal_noise(const glm::vec3& p, std::uint32_t seed);

// Moves the surface in and out along its normals by up to `strength` meters, with smooth noise whose
// bumps are about `size` meters across; `seed` picks another pattern. Corners split for sharp edges
// move together, so the surface does not tear. Needs enough vertices to show (subdivide first).
// `axis` 0..2 moves along that axis instead (terrain heights, ripples); `midlevel` is the noise
// level (0..1) that stays where it is: 0.5 moves both ways, 0 only out, 1 only in.
Mesh displace(const Mesh& mesh, float strength, float size, std::uint32_t seed, int axis = -1, float midlevel = 0.5f);

// Gives the surface `thickness` meters, growing against its normals, and closes open edges with a
// rim: a plane becomes a slab, an open cylinder a pipe, a closed shape a hollow shell. The wall
// keeps its thickness at corners too (Blender's "even thickness"). Rebuilds the surface (texture
// coordinates are dropped).
Mesh solidify(const Mesh& mesh, float thickness);

// Lays the mesh onto `target` (triangles in the same frame) along `direction`: every vertex moves
// along it until the mesh's leading side (the vertices furthest along it) touches the target's first
// surface there, and vertices further back keep their distance from it, so a path keeps its thickness
// and raised letters their depth while following hills or a bottle's curve. `gap` leaves that much
// room. Long edges are split first so the shape can bend. Vertices that miss the target move as much
// as the others on average. Throws std::invalid_argument when nothing of the target lies that way.
Mesh conform(const Mesh& mesh, const std::vector<glm::vec3>& target_triangles, const glm::vec3& direction, float gap);

// Halves edges longer than `max_extent` along `axis` until none are, keeping the shape exactly, its
// sharp-edge splits and texture coordinates. Neighbors split their shared edges the same way, so no
// cracks open. Stops before the mesh grows past `max_vertices`.
Mesh refine_along(const Mesh& mesh, int axis, float max_extent, std::size_t max_vertices = 500000);

// Vertex normals from the triangles around each vertex (area weighted), keeping the mesh's own
// splits: vertices that were separate for sharp edges stay separate.
void recompute_normals(Mesh& mesh);

}  // namespace shapeword::ops
