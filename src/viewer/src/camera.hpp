#pragma once

#include <glm/mat4x4.hpp>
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

    void orbit(float dx_pixels, float dy_pixels);
    void pan(float dx_pixels, float dy_pixels, float viewport_height_pixels);
    void zoom(float scroll_steps);
    // Moves the camera along its current view direction until `bounds` fits the view.
    void frame(const Bounds& bounds, float aspect);
    // Sets the viewing direction for a named view. Does nothing for ViewPreset::Current.
    void set_direction(ViewPreset preset);
};

}  // namespace shapeword::detail
