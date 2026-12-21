#pragma once

#include <cstddef>
#include <cstdint>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <vector>

#include "shapeword/core/mesh.hpp"

// Grass, fur and hair: strands grown out of a surface, as one mesh. Blades of grass are narrow,
// slightly folded ribbons that taper to a point; fur and hair strands are thin three-sided tubes.
// Strands start at random points spread evenly by area and leave the surface along its normal, a
// little tilted at random, then bend under gravity (droop), wind round (curl) and gather with
// their neighbors at the tips (clump). The same options and seed give the same strands. Texture
// coordinates run across each strand (u) and from root to tip (v), for a root-to-tip color.
namespace shapeword::ops {

enum class HairStyle { Grass, Fur, Hair };

struct HairOptions {
    HairStyle style = HairStyle::Grass;
    float length = 0.15f;      // meters, root to tip along the strand
    float density = 2000.0f;   // strands per square meter of surface
    std::size_t max_strands = 100'000;
    float thickness = 0.008f;  // meters: a blade's width, a strand's width, at the root
    float droop = 0.15f;       // 0 stands straight out, 1 hangs down
    float curl = 0.0f;         // 0 straight, 1 tight curls
    float clump = 0.0f;        // 0 every strand on its own, 1 tips gathered into locks
    float randomness = 0.3f;   // spread of length and direction
    float max_slope = 180.0f;  // degrees from facing up: steeper parts of the surface grow nothing
    int segments = 4;          // along each strand
    std::uint32_t seed = 1;
};

struct HairResult {
    Mesh mesh;
    std::size_t strands = 0;
    std::size_t wanted = 0;  // what the density asked for, before max_strands
    // Where each strand grows from: the surface triangle (its first corner's place in
    // surface.indices) and the point on it (weights of its second and third corners). A strand's
    // vertices follow one another in the mesh, `vertices_per_strand` of them.
    std::vector<std::size_t> root_faces;
    std::vector<glm::vec2> root_points;
    std::size_t vertices_per_strand = 0;
};

// Grows strands on `surface`, whose positions and normals are in the world (z up, gravity -z).
// Throws std::invalid_argument for invalid options or a surface with nothing to grow on.
HairResult grow_hair(const Mesh& surface, const HairOptions& options);

}  // namespace shapeword::ops
