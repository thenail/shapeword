#pragma once

// Relations between objects (Relation): keeping them true after every change, and the tools that set them.

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <glm/mat4x4.hpp>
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

// Keeps objects that fell from these places and came to rest falling again from there when what they lie
// in or among changes.
void keep_settled(Scene& scene, const std::vector<std::pair<ObjectId, glm::mat4>>& starts);

// Where an object that is kept settled falls from; nothing if it is not.
std::optional<glm::mat4> settle_start(const Scene& scene, const Object& object);

// Stands scattered copies on their surface by their own shapes, which modifiers may have made different
// from the source's (a displacement is in meters, whatever the size of the copy). Updates the modifiers.
void settle_scattered(Scene& scene, const std::vector<ObjectId>& copies);

// The relation of a scattered copy to the surface it stands on, from its words in the document: a name, or
// {"object", "up"} for one that leans with it. Throws if it is neither.
Relation read_rooted(const Scene& scene, const nlohmann::json& value);

// In set_relations' words (and "rooted" for scattered copies); null without any.
nlohmann::json relations_to_json(const Scene& scene, const Object& object);

}  // namespace shapeword::detail
