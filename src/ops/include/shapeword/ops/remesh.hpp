#pragma once

#include <cstddef>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

// Merges vertices closer than `distance` meters to each other (Blender's merge by distance): the
// loose triangles of an STL file become one connected surface, and tiny gaps close. Triangles that
// collapse, and pairs of triangles that end up on top of each other, are dropped.
struct WeldResult {
    Mesh mesh;
    std::size_t merged = 0;  // vertices fewer than before
};
WeldResult merge_by_distance(const Mesh& mesh, float distance);

// Fewer triangles for nearly the same shape: collapses the edges whose removal changes the surface
// least (quadric error) until `ratio` of the triangles are left. Open borders and sharp creases are
// kept as well as the budget allows; no triangle is turned over.
Mesh decimate(const Mesh& mesh, float ratio);

// Rebuilds the surface from a grid of `voxel_size` meter cells: one closed, even mesh without holes,
// overlaps or inner walls, whatever the input was (overlapping parts merge; cracks narrower than a
// cell close). Detail smaller than a cell is lost. Throws std::invalid_argument when the grid would
// need more than kMaxRemeshCells cells.
Mesh voxel_remesh(const Mesh& mesh, float voxel_size);
constexpr std::size_t kMaxRemeshCells = 16'000'000;

// The voxel size voxel_remesh needs at least for this mesh to stay within kMaxRemeshCells.
float smallest_voxel_size(const Mesh& mesh);

}  // namespace shapeword::ops
