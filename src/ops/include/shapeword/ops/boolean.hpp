#pragma once

#include <cstddef>
#include <vector>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

enum class BooleanOp { Union, Difference, Intersection };

// Combines two closed solids given in the same coordinate space.
// Throws std::invalid_argument naming the problem if an input is not a closed solid
// ("first" or "second" in the message), or if the result is empty and `allow_empty` is false.
// An empty `first` counts as nothing (so union gives `second`).
Mesh boolean(const Mesh& first, const Mesh& second, BooleanOp op, bool allow_empty = false);

// The same with several tools at once, as if applied one after another (cut them all out, merge
// them all in, or keep what lies inside all of them), in one pass: much faster than one by one.
// If a tool is not a closed solid, the message names "the second object" and `bad_tool` (when
// given) is set to its index; for `first` it is set to SIZE_MAX.
Mesh boolean(const Mesh& first, const std::vector<Mesh>& tools, BooleanOp op, bool allow_empty = false,
             std::size_t* bad_tool = nullptr);

}  // namespace shapeword::ops
