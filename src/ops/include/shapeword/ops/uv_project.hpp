#pragma once

// Texture coordinates for any mesh, for images shown with image_mapping "uv" and for export.

#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

enum class UvProjection {
    Box,       // each face from the side it faces most, like a box around the object
    Plane,     // one image across the whole object, seen along the axis
    Cylinder,  // wrapped around the axis: labels on bottles and cans, bands on columns
    Sphere,    // longitude and latitude around the axis: globes, balls, eyes
    Smart,     // split into nearly flat patches packed side by side, without stretching
    Unwrap,    // cut along seams and laid flat with as little stretch as can be, like a pattern for sewing
};

// Unwrap's seams: edges bending more than `seam_angle` degrees (180: none), and the shortest runs of
// edges between the vertices nearest each path's points (in the mesh's coordinates). Patches that would
// not lie flat (a closed ball, a tube) are cut further, along the middle between their farthest parts.
struct UnwrapOptions {
    float seam_angle = 60.0f;
    std::vector<std::vector<glm::vec3>> seams;
};

// Returns the mesh with texture coordinates in glTF's convention (v = 0 is the image's top row);
// images read upright and unmirrored from outside. Vertices are split where neighboring faces need
// different coordinates (seams). `axis` (0 x, 1 y, 2 z) is the one Plane looks along and Cylinder and
// Sphere turn around. With `tile_size` > 0, Box and Plane repeat the image every that many meters;
// otherwise it is stretched once over the object. Smart packs all patches into one square at the same
// scale everywhere, with a small margin between them; so does Unwrap, whose patches are flattened as
// least squares conformal maps: every small piece keeps its shape, only its size changes a little.
// `set` 1 writes the first set of texture coordinates (Mesh::uvs), 2 the second (Mesh::uvs2: a
// lightmap or occlusion layout); the other set is kept.
Mesh project_uvs(const Mesh& mesh, UvProjection projection, int axis = 2, float tile_size = 0.0f, const UnwrapOptions& unwrap = {},
                 int set = 1);

}  // namespace shapeword::ops
