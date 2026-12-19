#pragma once

#include <optional>
#include <unordered_set>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

// The turn of a matrix, without its scale.
glm::mat3 turn_of(const glm::mat4& m);

// The shortest turn taking direction `from` to direction `to`.
glm::quat turn_between(const glm::vec3& from, const glm::vec3& to);

// Where a bone starts and ends in the world.
glm::vec3 bone_head(const Scene& scene, const Object& bone);
glm::vec3 bone_tail(const Scene& scene, const Object& bone);

// Turns a bone in the world by `turn` about its head: its rotation relative to its parent changes.
void turn_bone(Scene& scene, Object& bone, const glm::quat& turn);

// Points a bone's tail at `target`, turning it about its head the shortest way.
void aim_bone(Scene& scene, Object& bone, const glm::vec3& target);

// The chain of up to `length` bones ending at `tip`, tip first (it stops at a non-bone parent).
std::vector<Object*> bone_chain(Scene& scene, Object& tip, int length);

// Turns the chain of `length` bones ending at `tip` so the tip's tail reaches `target`: one bone
// aims, two (an arm, a leg) bend at the middle joint toward `bend` (a world direction; none: the
// way it bends now, or +y when straight), longer chains share the bend (FABRIK), bowed toward
// `bend` if given. Returns the distance left (more than 0 when the target is out of reach).
float reach_with_chain(Scene& scene, Object& tip, int length, const glm::vec3& target, const std::optional<glm::vec3>& bend,
                       std::vector<ObjectId>* touched = nullptr);

// Solves every live reach (Animation::ik) in a posed scene, chains nearer the root first.
void solve_live_ik(Scene& scene);

// The bones that live reaches turn: they move although they may have no keys of their own.
std::unordered_set<ObjectId> ik_driven(const Scene& scene);

}  // namespace shapeword
