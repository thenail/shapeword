#pragma once

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

enum class BooleanOp { Union, Difference, Intersection };

// Combines two closed solids given in the same coordinate space.
// Throws std::invalid_argument naming the problem if an input is not a closed solid
// ("first" or "second" in the message), or if the result is empty and `allow_empty` is false.
// An empty `first` counts as nothing (so union gives `second`).
Mesh boolean(const Mesh& first, const Mesh& second, BooleanOp op, bool allow_empty = false);

}  // namespace shapeword::ops
