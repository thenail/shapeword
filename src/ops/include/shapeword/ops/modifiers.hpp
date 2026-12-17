#pragma once

#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

// Brings every object's evaluated mesh up to date with its own mesh, transform and modifier stack.
// Objects whose inputs did not change are skipped; boolean tools are evaluated before the objects
// that use them. A modifier that fails is skipped and its `error` explains why; it never throws.
void evaluate_modifiers(Scene& scene);

// Upper bound on vertices a modifier stack may produce, to keep one request from exhausting memory.
constexpr std::size_t kMaxModifierVertices = 4'000'000;

}  // namespace shapeword::ops
