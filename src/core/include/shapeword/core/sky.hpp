#pragma once

#include <memory>
#include <optional>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

// The procedural daylight sky (radiance, before the environment's strength) seen along `direction`,
// for a sun toward `sun_direction`: deep blue overhead and pale at the horizon at noon, warm and
// orange around a low sun, dark blue at night, a soft glow around the sun and a dim ground below.
// The sun's own disk is not included: the sun is a light of its own.
glm::vec3 daylight_sky(const glm::vec3& sun_direction, const glm::vec3& sun_color, const glm::vec3& direction);

// The sky while the sun sets, dimmer than by day so that lamps show against it: orange low on the side of the sun,
// pink and violet across from it, deep blue overhead, and dark once the sun is well below the horizon.
glm::vec3 dusk_sky(const glm::vec3& sun_direction, const glm::vec3& direction);

// The soft grey photo studio around the scene (radiance, before the environment's strength).
glm::vec3 studio_sky(const glm::vec3& direction);

// The environment's surroundings as a panorama: its picture for SkyMode::Image, the daylight sky
// or dusk baked `bake_width` pixels wide for SkyMode::Sky and Dusk, null for the studio (or a missing picture).
std::shared_ptr<const SkyImage> sky_panorama(const Environment& environment, int bake_width = 512);

// Where a direction lands in a panorama (u across, v down, both 0..1) and back. `rotation` is in
// radians about Z and turns the panorama counterclockwise seen from above.
glm::vec2 panorama_uv(const glm::vec3& direction, float rotation);
glm::vec3 panorama_direction(const glm::vec2& uv, float rotation);

// Bilinear lookup, wrapping around horizontally.
glm::vec3 sample_panorama(const SkyImage& image, const glm::vec2& uv);

// The direction of a sun in the picture: the brightest spot, when it is far brighter than the rest.
std::optional<glm::vec3> panorama_sun(const SkyImage& image, float rotation);

}  // namespace shapeword
