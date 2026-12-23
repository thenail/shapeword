// The viewer's orbit camera: scrolling goes toward what is under the cursor, which stays there.

#include <glm/glm.hpp>

#include "camera.hpp"
#include "check.hpp"

using namespace shapeword;

namespace {

glm::vec2 seen_at(const detail::OrbitCamera& camera, const glm::vec3& point, float aspect) {
    const glm::vec4 clip = camera.projection(aspect) * camera.view() * glm::vec4(point, 1.0f);
    return glm::vec2(clip) / clip.w;
}

}  // namespace

void run_camera_tests() {
    constexpr float kAspect = 1.6f;
    detail::OrbitCamera start;
    start.target = {1.0f, -2.0f, 0.5f};

    // The point at a place in the picture is seen at that place.
    const glm::vec2 cursor(0.6f, -0.4f);
    const glm::vec3 beside = start.point_at(cursor, kAspect);
    CHECK(glm::length(seen_at(start, beside, kAspect) - cursor) < 1e-3f);
    CHECK(glm::length(start.point_at({0.0f, 0.0f}, kAspect) - start.target) < 1e-4f);

    // Zooming in and out keeps it there, also when it is a surface in front of or behind the target.
    const glm::vec3 nearer = start.eye() + (beside - start.eye()) * 0.4f;
    const glm::vec3 farther = start.eye() + (beside - start.eye()) * 2.5f;
    for (const glm::vec3& point : {beside, nearer, farther}) {
        for (const float steps : {1.0f, 8.0f, -5.0f}) {
            detail::OrbitCamera camera = start;
            camera.zoom(steps, point);
            CHECK((camera.distance < start.distance) == (steps > 0.0f));
            CHECK((glm::distance(camera.eye(), point) < glm::distance(start.eye(), point)) == (steps > 0.0f));
            CHECK(glm::length(seen_at(camera, point, kAspect) - cursor) < 1e-2f);
            CHECK(camera.yaw == start.yaw && camera.pitch == start.pitch);
        }
    }

    // Toward the target it is a plain zoom.
    detail::OrbitCamera plain = start;
    plain.zoom(3.0f, plain.target);
    CHECK(glm::length(plain.target - start.target) < 1e-5f);

    // At the closest it stops, and does not slide on.
    detail::OrbitCamera close = start;
    close.zoom(1000.0f, beside);
    const glm::vec3 stopped = close.target;
    close.zoom(5.0f, beside);
    CHECK(glm::length(close.target - stopped) < 1e-5f);
}
