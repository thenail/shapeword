#pragma once

#include <cstdint>

#include "shapeword/core/mesh.hpp"

// The shapes of trees, bushes and houseplants, for make_tree: branches that end in twigs with leaves.
// Each is about 1 m tall and stands on z = 0. Every branch, leaf and needle is a small closed solid,
// so a plant can be checked, joined and printed like anything else.
namespace shapeword::ops {

struct Plant {
    Mesh wood;    // trunk and branches
    Mesh leaves;  // leaves or needles
};

Plant grow_broadleaf(std::uint32_t seed);
// `bare`: the share of its height without branches. `fine`: the size of its needles, 1 for a young tree; smaller
// ones are more.
Plant grow_pine(std::uint32_t seed, float bare = 0.12f, float fine = 1.0f);
Plant grow_bush(std::uint32_t seed);
// Stems and leaves for a pot whose soil is a disk of `radius` at height `soil`.
Plant grow_houseplant(std::uint32_t seed, float soil, float radius);

}  // namespace shapeword::ops
