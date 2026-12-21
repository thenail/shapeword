#pragma once

#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"

// Primitive generators. Every shape is centred on the origin, Z is up, and the
// defaults match Blender's "Add Mesh" defaults. Invalid parameters throw
// std::invalid_argument.
namespace shapeword::ops {

Mesh make_cube(float size = 2.0f);
Mesh make_plane(float size = 2.0f);
Mesh make_uv_sphere(float radius = 1.0f, int segments = 32, int rings = 16);
Mesh make_cylinder(float radius = 1.0f, float depth = 2.0f, int segments = 32);
Mesh make_cone(float radius = 1.0f, float depth = 2.0f, int segments = 32);
Mesh make_torus(float major_radius = 1.0f,
                float minor_radius = 0.25f,
                int major_segments = 48,
                int minor_segments = 12);

// Box with the given dimensions. With bevel > 0 every edge and corner is rounded with that
// radius (at most half the smallest dimension), using `bevel_segments` steps per 90 degrees.
Mesh make_box(const glm::vec3& dimensions, float bevel = 0.0f, int bevel_segments = 4);

// A flat outline in the XY plane extruded along Z, centered on z = 0.
// The outline must be a simple polygon (no self-intersections); either winding is accepted.
// `holes` are outlines cut through it (a washer, a frame, a wall with windows), each inside it.
// `bevel` rounds the top and bottom edges over `bevel_segments` steps; where the outline is too thin
// for it, less is used, and `bevel_used` (if given) says how much.
Mesh make_extrusion(const std::vector<glm::vec2>& outline, float height, const std::vector<std::vector<glm::vec2>>& holes = {},
                    float bevel = 0.0f, int bevel_segments = 4, float* bevel_used = nullptr);

// A profile of (radius, z) points revolved 360 degrees around the Z axis. Start and end the
// profile on the axis (radius 0) to get a closed solid.
// With `smooth` the profile is a curve through its points (as Blender's spin of a curve), not
// straight runs between them.
Mesh make_lathe(const std::vector<glm::vec2>& profile, int segments = 32, bool smooth = false);

}  // namespace shapeword::ops
