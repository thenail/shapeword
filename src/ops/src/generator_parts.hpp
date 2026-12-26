#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/core/scene.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/ops/primitives.hpp"

// The simple shapes and surfaces that the generators of trees, rocks and furniture share.
namespace shapeword::ops::parts {

// sRGB 0xRRGGBB to linear RGB.
inline glm::vec3 srgb(std::uint32_t hex) {
    auto channel = [](std::uint32_t v) {
        const float c = static_cast<float>(v & 0xffu) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return {channel(hex >> 16), channel(hex >> 8), channel(hex)};
}

inline void require(bool condition, const std::string& message) {
    if (!condition) throw std::invalid_argument(message);
}

inline Mesh moved(const Mesh& mesh, const glm::vec3& offset) {
    return transformed(mesh, glm::translate(glm::mat4(1.0f), offset));
}

inline Mesh scaled(const Mesh& mesh, const glm::vec3& factor) {
    return transformed(mesh, glm::scale(glm::mat4(1.0f), factor));
}

// A box from its size and the middle of its bottom face, with edges rounded by up to `bevel`.
inline Mesh block(const glm::vec3& size, const glm::vec3& bottom_center, float bevel = 0.0f) {
    const float limit = 0.45f * std::min({size.x, size.y, size.z});
    return moved(make_box(size, std::min(bevel, limit), 2), bottom_center + glm::vec3(0.0f, 0.0f, size.z * 0.5f));
}

// A cylinder standing on `bottom_center`.
inline Mesh post(float radius, float height, const glm::vec3& bottom_center, int segments = 16) {
    return moved(make_cylinder(radius, height, segments), bottom_center + glm::vec3(0.0f, 0.0f, height * 0.5f));
}

inline Material matte(const glm::vec3& color, float roughness) {
    Material m;
    m.base_color = color;
    m.roughness = roughness;
    return m;
}

// A surface with a soft mottled look (bark, leaves, stone, fabric).
inline Material mottled(const glm::vec3& color, float roughness, float darker, float scale, float bump) {
    Material m = matte(color, roughness);
    m.pattern = Pattern::Noise;
    m.pattern_color = color * darker;
    m.pattern_scale = scale;
    m.bump = std::min(bump, 0.1f);
    return m;
}

inline Material wood(const std::optional<glm::vec3>& color) {
    const glm::vec3 c = color.value_or(srgb(0xa0703c));
    Material m = matte(c, 0.55f);
    m.pattern = Pattern::Timber;
    m.pattern_color = c * 0.55f;
    m.pattern_scale = 0.6f;
    m.bump = 0.0008f;
    return m;
}

inline Material metal(const std::optional<glm::vec3>& color) {
    Material m = matte(color.value_or(srgb(0x2b2b2b)), 0.35f);
    m.metallic = 1.0f;
    return m;
}

inline Material fabric(const glm::vec3& color) {
    Material m = matte(color, 0.95f);  // a fine weave
    m.pattern = Pattern::Checker;
    m.pattern_color = color * 0.72f;
    m.pattern_scale = 0.006f;
    m.bump = 0.0004f;
    return m;
}

}  // namespace shapeword::ops::parts
