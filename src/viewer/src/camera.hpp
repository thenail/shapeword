#pragma once

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/viewer/viewer.hpp"

namespace shapeword::detail {

// Camera orbiting a target point, Z up. Angles are in radians.
struct OrbitCamera {
    glm::vec3 target{0.0f};
    float distance = 12.0f;
    float yaw = -0.785f;   // around +Z; 0 looks from +X toward the target
    float pitch = 0.49f;   // above the ground plane
    float fov_y = 0.785f;  // vertical field of view (45 degrees)

    glm::vec3 eye() const;
    glm::mat4 view() const;
    glm::mat4 projection(float aspect) const;

    // Turns around `pivot`, which stays where it is in the picture.
    void orbit(float dx_pixels, float dy_pixels, const glm::vec3& pivot);
    void pan(float dx_pixels, float dy_pixels, float viewport_height_pixels);
    // Moves toward `toward` (or away from it), which stays where it is in the picture.
    void zoom(float scroll_steps, const glm::vec3& toward);
    // What lies at `ndc` (-1..1 across and up the picture) at the depth of the target.
    glm::vec3 point_at(const glm::vec2& ndc, float aspect) const;
    // Moves the camera along its current view direction until `bounds` fits the view.
    void frame(const Bounds& bounds, float aspect);
    // Sets the viewing direction for a named view. Does nothing for ViewPreset::Current.
    void set_direction(ViewPreset preset);

private:
    glm::mat3 axes() const;  // right, up and forward of the picture, in the world
};

}  // namespace shapeword::detail
