#pragma once

// Relations between objects (Relation): keeping them true after every change, and the tools that set them.

#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::detail {

struct SolveReport {
    std::vector<std::string> followed;  // objects moved because what they relate to changed
    std::vector<std::string> notes;     // relations that ended, and why
    std::vector<std::string> warnings;  // relations that could not be kept true
};

// Places every object whose relations a change (from `before` to `scene`) touched, in the order they
// depend on each other. An object moved by hand off what a relation decides loses that relation.
// Meshes must be up to date in both; they are in `scene` afterwards. Throws for a loop of dependencies.
SolveReport solve_relations(Scene& scene, const Scene& before);

// Gives the object a relation it already satisfies, in place of those that decide the same things.
// Returns false, with a note, if the target already depends on the object.
bool keep_relation(Scene& scene, ObjectId object, const Relation& relation, nlohmann::json& notes);

// In set_relations' words; null without any.
nlohmann::json relations_to_json(const Scene& scene, const Object& object);

}  // namespace shapeword::detail
