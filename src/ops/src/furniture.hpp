#pragma once

#include "shapeword/ops/generators.hpp"

namespace shapeword::ops {

// The straight blocks of FurnitureStyle::Simple, and the kinds that have one look only: stool, bench, lamps, crate
// and the bookcase's boards. `options` have been checked.
Generated make_simple_furniture(const FurnitureOptions& options);

}  // namespace shapeword::ops
