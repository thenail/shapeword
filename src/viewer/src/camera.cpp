#include "camera.hpp"

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace shapeword::detail {
namespace {

const glm::vec3 kWorldUp(0.0f, 0.0f, 1.0f);
constexpr float kOrbitSpeed = 0.008f;  // radians per pixel
constexpr float kMaxPitch = 1.55f;     // just under 90 degrees
constexpr float kZoomFactor = 0.88f;   // per scroll step
constexpr float kHalfPi = 1.5707963f;
constexpr float kFill = 0.85f;  // framed content fills this share of the view

}  // namespace

glm::vec3 OrbitCamera::eye() const {
    const float cp = std::cos(pitch);
    return target + distance * glm::vec3(cp * std::cos(yaw), cp * std::sin(yaw), std::sin(pitch));
}

glm::mat4 OrbitCamera::view() const {
    return glm::lookAt(eye(), target, kWorldUp);
}

glm::mat4 OrbitCamera::projection(float aspect) const {
    const float near_plane = std::max(distance * 0.01f, 0.001f);
    const float far_plane = distance * 200.0f;
    return glm::perspective(fov_y, aspect, near_plane, far_plane);
}

glm::mat3 OrbitCamera::axes() const {
    const float cp = std::cos(pitch);
    const glm::vec3 forward = -glm::vec3(cp * std::cos(yaw), cp * std::sin(yaw), std::sin(pitch));
    const glm::vec3 right = glm::normalize(glm::cross(forward, kWorldUp));
    return {right, glm::cross(right, forward), forward};
}

void OrbitCamera::orbit(float dx_pixels, float dy_pixels, const glm::vec3& pivot) {
    const glm::vec3 from_pivot = (target - pivot) * axes();  // as the picture has it
    yaw -= dx_pixels * kOrbitSpeed;
    pitch = std::clamp(pitch + dy_pixels * kOrbitSpeed, -kMaxPitch, kMaxPitch);
    target = pivot + axes() * from_pivot;
}

void OrbitCamera::pan(float dx_pixels, float dy_pixels, float viewport_height_pixels) {
    const glm::vec3 forward = glm::normalize(target - eye());
    const glm::vec3 right = glm::normalize(glm::cross(forward, kWorldUp));
    const glm::vec3 up = glm::cross(right, forward);
    const float world_per_pixel =
        2.0f * distance * std::tan(fov_y * 0.5f) / std::max(viewport_height_pixels, 1.0f);
    target += (-dx_pixels * right + dy_pixels * up) * world_per_pixel;
}

void OrbitCamera::zoom(float scroll_steps, const glm::vec3& toward) {
    const float before = distance;
    distance = std::clamp(distance * std::pow(kZoomFactor, scroll_steps), 0.01f, 10000.0f);
    // Target and eye both come closer to the point by the same share, so it is seen in the same direction.
    target = toward + (target - toward) * (distance / before);
}

glm::vec3 OrbitCamera::point_at(const glm::vec2& ndc, float aspect) const {
    const glm::vec3 forward = glm::normalize(target - eye());
    const glm::vec3 right = glm::normalize(glm::cross(forward, kWorldUp));
    const glm::vec3 up = glm::cross(right, forward);
    const float half_height = distance * std::tan(fov_y * 0.5f);
    return target + right * (ndc.x * half_height * aspect) + up * (ndc.y * half_height);
}

void OrbitCamera::frame(const Bounds& bounds, float aspect) {
    if (bounds.empty) {
        target = glm::vec3(0.0f);
        distance = 12.0f;
        return;
    }
    target = bounds.center();
    const glm::vec3 forward = glm::normalize(target - eye());
    const glm::vec3 right = glm::normalize(glm::cross(forward, kWorldUp));
    const glm::vec3 up = glm::cross(right, forward);
    const float tan_y = std::tan(fov_y * 0.5f) * kFill;
    const float tan_x = std::tan(fov_y * 0.5f) * aspect * kFill;

    // Each corner at depth (distance + along) must satisfy |x| <= depth * tan_x and |y| <= depth * tan_y.
    float needed = 0.1f;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 p((corner & 1) ? bounds.max.x : bounds.min.x, (corner & 2) ? bounds.max.y : bounds.min.y,
                          (corner & 4) ? bounds.max.z : bounds.min.z);
        const glm::vec3 offset = p - target;
        const float along = glm::dot(offset, forward);
        needed = std::max({needed, std::abs(glm::dot(offset, right)) / tan_x - along,
                           std::abs(glm::dot(offset, up)) / tan_y - along, -along * 1.5f});
    }
    distance = needed;
}

void OrbitCamera::set_direction(ViewPreset preset) {
    switch (preset) {
        case ViewPreset::Current: return;
        case ViewPreset::Perspective: yaw = -0.785f; pitch = 0.49f; return;
        case ViewPreset::Front: yaw = -kHalfPi; pitch = 0.0f; return;  // from -Y
        case ViewPreset::Back: yaw = kHalfPi; pitch = 0.0f; return;
        case ViewPreset::Right: yaw = 0.0f; pitch = 0.0f; return;  // from +X
        case ViewPreset::Left: yaw = 2.0f * kHalfPi; pitch = 0.0f; return;
        case ViewPreset::Top: yaw = -kHalfPi; pitch = kMaxPitch; return;
        case ViewPreset::Bottom: yaw = -kHalfPi; pitch = -kMaxPitch; return;
    }
}

}  // namespace shapeword::detail
