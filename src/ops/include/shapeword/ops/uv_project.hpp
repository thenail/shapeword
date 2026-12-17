#pragma once

// Texture coordinates for any mesh, for images shown with image_mapping "uv" and for export.

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

enum class UvProjection {
    Box,       // each face from the side it faces most, like a box around the object
    Plane,     // one image across the whole object, seen along the axis
    Cylinder,  // wrapped around the axis: labels on bottles and cans, bands on columns
    Sphere,    // longitude and latitude around the axis: globes, balls, eyes
    Smart,     // split into nearly flat patches packed side by side, without stretching
};

// Returns the mesh with texture coordinates in glTF's convention (v = 0 is the image's top row);
// images read upright and unmirrored from outside. Vertices are split where neighboring faces need
// different coordinates (seams). `axis` (0 x, 1 y, 2 z) is the one Plane looks along and Cylinder and
// Sphere turn around. With `tile_size` > 0, Box and Plane repeat the image every that many meters;
// otherwise it is stretched once over the object. Smart packs all patches into one square at the same
// scale everywhere, with a small margin between them.
Mesh project_uvs(const Mesh& mesh, UvProjection projection, int axis = 2, float tile_size = 0.0f);

}  // namespace shapeword::ops
