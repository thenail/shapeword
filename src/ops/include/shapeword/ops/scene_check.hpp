#pragma once

// Checks a scene for mistakes that are easy to make without seeing it: faces of two objects in the
// same plane (they flicker, "z-fighting", in viewers and in Blender), objects floating just above
// what they should stand on, objects hidden inside others or partly buried under terrain, lamps and
// cameras inside objects, glass without thickness, relations that do not hold (not on what it is said to
// be on), and cameras that do not show what they are to frame. Uses the shown meshes, which must be up to date (evaluate_modifiers).

#include <optional>
#include <string>
#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

struct SceneIssue {
    std::string kind;              // "coplanar_faces", "floating", "hidden_inside", "buried",
                                   // "light_inside", "camera_inside", "thin_glass", "intersecting",
                                   // "tips_over", "broken_relation" or "not_framed"
    std::vector<ObjectId> objects; // the objects involved, the one to change first
    std::string message;           // what is wrong and how to fix it, naming the objects
};

struct SceneCheck {
    std::vector<SceneIssue> issues;
    bool complete = true;  // false when the scene was too large to check everything
};

SceneCheck check_scene(const Scene& scene, std::size_t max_issues = 20);

// Whether one object close in front of the camera fills most of its view (for an image of the given
// width / height) and hides the scene behind it, as a tree scattered next to the camera does. A
// subject meant to fill the picture (a product before its backdrop) is not reported: the rest of
// the scene is about as far away as it is. Kind "view_blocked".
std::optional<SceneIssue> check_view(const Scene& scene, const Object& camera, float aspect);

}  // namespace shapeword::ops
