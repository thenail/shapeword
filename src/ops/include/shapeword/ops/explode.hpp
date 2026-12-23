#pragma once

// Exploded views: the parts of a model moved apart, so that each can be seen.

#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

struct PartOffset {
    ObjectId object = 0;
    glm::vec3 offset{0.0f};  // meters in the world
};

// The parts of the model `id` belongs to: the visible meshes under its topmost parent, or if that is a
// single one, those of its collection. Meshes bent by bones are left out: their bones place them.
std::vector<ObjectId> model_parts(const Scene& scene, ObjectId id);

// Where each part goes: away from the model's middle, by `distance` times how far it is from there, and all
// of them so high that the lowest is where the model's bottom was (nothing goes into the ground). Parts
// around the same middle, such as a motor in its housing, are drawn apart upward. `scene` as shown (posed).
std::vector<PartOffset> explode(const Scene& scene, const std::vector<ObjectId>& parts, float distance = 1.0f);

// Moves the parts by `amount` (0 to 1) of their offsets. A part under another one goes by its own offset
// only; what hangs on a part and is none itself, such as a lamp, goes with it.
void move_parts(Scene& scene, const std::vector<PartOffset>& offsets, float amount);

}  // namespace shapeword::ops
