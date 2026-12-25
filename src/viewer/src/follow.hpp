#pragma once

#include <optional>
#include <string>
#include <unordered_map>

#include "camera.hpp"
#include "shapeword/core/scene.hpp"

namespace shapeword::detail {

// Where to look from while a scene is being built: at what the last change added, moved or reshaped, with
// some of what is around it, and past what stands in the way.
class BuildFollower {
public:
    // Call with every new version of the scene. The view to go to from `now`, or none to stay: nothing was
    // built, or it is seen well already. The first scene after a reset() is framed as a whole.
    std::optional<OrbitCamera> next(const Scene& scene, const OrbitCamera& now, float aspect);
    // Forgets the scene: another one comes next.
    void reset();
    bool started() const { return started_; }

private:
    bool started_ = false;
    std::unordered_map<std::string, Bounds> seen_;  // the visible objects of the last scene, by name
};

// How much of `region` is seen from `camera`, 0 to 1. Only what is large next to it counts as in the way.
float seen_share(const Scene& scene, const Bounds& region, const OrbitCamera& camera);

// The middle of what the scene shows, without a wide ground or sky, if all of it is in the picture or nearly so.
std::optional<glm::vec3> middle_in_view(const Scene& scene, const OrbitCamera& camera, float aspect);

// Between two views, `share` 0 to 1.
OrbitCamera between(const OrbitCamera& from, const OrbitCamera& to, float share);

}  // namespace shapeword::detail
