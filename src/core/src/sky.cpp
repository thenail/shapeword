#include "shapeword/core/sky.hpp"

#include <algorithm>
#include <cmath>

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

namespace shapeword {
namespace {

constexpr float kPi = glm::pi<float>();

float luminance(const glm::vec3& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

}  // namespace

glm::vec3 daylight_sky(const glm::vec3& sun_direction, const glm::vec3& sun_color, const glm::vec3& direction) {
    const glm::vec3 sun = glm::length(sun_direction) > 0.0f ? glm::normalize(sun_direction) : glm::vec3(0, 0, 1);
    const glm::vec3 dir = glm::length(direction) > 0.0f ? glm::normalize(direction) : glm::vec3(0, 0, 1);
    const float elevation = std::clamp(sun.z, -1.0f, 1.0f);
    const float day = glm::smoothstep(-0.12f, 0.06f, elevation);  // 0 at night
    const float low = 1.0f - glm::smoothstep(0.03f, 0.40f, elevation);  // 1 at sunrise and sunset

    const glm::vec3 zenith = glm::mix(glm::vec3(0.10f, 0.22f, 0.55f), glm::vec3(0.09f, 0.12f, 0.30f), low);
    const glm::vec3 horizon = glm::mix(glm::vec3(0.50f, 0.60f, 0.75f), glm::vec3(0.85f, 0.50f, 0.32f), low);
    const glm::vec3 warm(1.0f, 0.42f, 0.12f);
    const glm::vec3 tint = glm::mix(glm::vec3(1.0f), sun_color, 0.5f);
    const float toward_sun = std::max(glm::dot(dir, sun), 0.0f);

    const float up = std::max(dir.z, 0.0f);
    const float gradient = std::pow(1.0f - up, 3.0f);
    glm::vec3 sky = glm::mix(zenith, horizon, gradient);
    // A low sun lights the horizon around it orange.
    sky += warm * (0.9f * low * std::pow(toward_sun, 3.0f) * std::pow(1.0f - up, 4.0f));
    // A glow around the sun, brighter close in.
    sky += tint * (0.9f * std::pow(toward_sun, 96.0f) + 0.22f * std::pow(toward_sun, 10.0f)) * glm::mix(glm::vec3(1.0f), warm * 1.6f, low);
    if (dir.z < 0.0f) {  // the ground: dim, lit by the sky, fading into the horizon haze
        const glm::vec3 ground = glm::vec3(0.16f, 0.15f, 0.13f) * glm::mix(glm::vec3(1.0f), horizon * 1.4f, 0.4f);
        sky = glm::mix(horizon, ground, glm::smoothstep(0.0f, 0.08f, -dir.z));
    }
    const glm::vec3 night = glm::vec3(0.008f, 0.012f, 0.03f) * (dir.z >= 0.0f ? 1.0f : 0.4f);
    return glm::mix(night, sky, day);
}

glm::vec3 dusk_sky(const glm::vec3& sun_direction, const glm::vec3& direction) {
    const glm::vec3 sun = glm::length(sun_direction) > 0.0f ? glm::normalize(sun_direction) : glm::vec3(1, 0, 0);
    const glm::vec3 dir = glm::length(direction) > 0.0f ? glm::normalize(direction) : glm::vec3(0, 0, 1);
    const auto level = [](const glm::vec3& v) { return glm::vec2(v.x, v.y) / std::max(std::hypot(v.x, v.y), 1e-4f); };
    const float toward = 0.5f + 0.5f * glm::dot(level(sun), level(dir));  // 1 on the sun's side, 0 across from it
    const float near = std::pow(toward, 1.4f);
    const float up = std::max(dir.z, 0.0f);
    // Three bands that melt into each other: at the horizon, some 15 degrees up, and overhead.
    const glm::vec3 low = glm::mix(glm::vec3(0.55f, 0.19f, 0.15f), glm::vec3(1.05f, 0.34f, 0.06f), near);
    const glm::vec3 middle = glm::mix(glm::vec3(0.26f, 0.12f, 0.24f), glm::vec3(0.55f, 0.22f, 0.16f), near);
    const glm::vec3 high(0.045f, 0.065f, 0.17f);
    glm::vec3 sky = glm::mix(low, middle, glm::smoothstep(0.0f, 0.26f, up));
    sky = glm::mix(sky, high, glm::smoothstep(0.12f, 0.85f, up));
    sky += glm::vec3(1.0f, 0.45f, 0.14f) * (0.9f * std::pow(std::max(glm::dot(dir, sun), 0.0f), 40.0f));
    if (dir.z < 0.0f) sky = glm::mix(low, glm::vec3(0.045f, 0.04f, 0.045f), glm::smoothstep(0.0f, 0.06f, -dir.z));
    const glm::vec3 night = glm::vec3(0.008f, 0.012f, 0.03f) * (dir.z >= 0.0f ? 1.0f : 0.4f);
    return glm::mix(night, sky, glm::smoothstep(-0.25f, -0.02f, sun.z));
}

glm::vec3 studio_sky(const glm::vec3& dir) {
    const glm::vec3 floor_color(0.16f, 0.155f, 0.15f), horizon(0.85f), sky(0.55f, 0.60f, 0.68f);
    const float blur = 0.15f;
    return dir.z < 0.0f ? glm::mix(horizon, floor_color, glm::smoothstep(0.0f, blur, -dir.z))
                        : glm::mix(horizon, sky, glm::smoothstep(0.0f, blur, dir.z));
}

glm::vec2 panorama_uv(const glm::vec3& direction, float rotation) {
    const float length = glm::length(direction);
    const glm::vec3 d = length > 0.0f ? direction / length : glm::vec3(0, 0, 1);
    float u = 0.5f - (std::atan2(d.y, d.x) - rotation) / (2.0f * kPi);
    u -= std::floor(u);
    const float v = std::acos(std::clamp(d.z, -1.0f, 1.0f)) / kPi;
    return {u, v};
}

glm::vec3 panorama_direction(const glm::vec2& uv, float rotation) {
    const float phi = (0.5f - uv.x) * 2.0f * kPi + rotation;
    const float theta = uv.y * kPi;
    const float s = std::sin(theta);
    return {s * std::cos(phi), s * std::sin(phi), std::cos(theta)};
}

glm::vec3 sample_panorama(const SkyImage& image, const glm::vec2& uv) {
    if (image.width <= 0 || image.height <= 0) return glm::vec3(0.0f);
    const float x = uv.x * static_cast<float>(image.width) - 0.5f;
    const float y = std::clamp(uv.y * static_cast<float>(image.height) - 0.5f, 0.0f, static_cast<float>(image.height - 1));
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    const long w = image.width, h = image.height;
    const auto texel = [&](long px, long py) {
        px = ((px % w) + w) % w;
        py = std::clamp(py, 0L, h - 1);
        const float* p = &image.rgb[(static_cast<std::size_t>(py) * static_cast<std::size_t>(w) + static_cast<std::size_t>(px)) * 3];
        return glm::vec3(p[0], p[1], p[2]);
    };
    const long x0 = static_cast<long>(fx), y0 = static_cast<long>(fy);
    return glm::mix(glm::mix(texel(x0, y0), texel(x0 + 1, y0), tx), glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), tx), ty);
}

std::shared_ptr<const SkyImage> sky_panorama(const Environment& environment, int bake_width) {
    switch (environment.sky) {
        case SkyMode::Studio: return nullptr;
        case SkyMode::Image: return environment.sky_image;
        case SkyMode::Sky:
        case SkyMode::Dusk: break;
    }
    auto image = std::make_shared<SkyImage>();
    image->width = std::max(bake_width, 8);
    image->height = image->width / 2;
    const bool dusk = environment.sky == SkyMode::Dusk;
    image->source = dusk ? "dusk sky" : "daylight sky";
    image->rgb.resize(static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) * 3);
    for (int y = 0; y < image->height; ++y) {
        for (int x = 0; x < image->width; ++x) {
            const glm::vec2 uv((static_cast<float>(x) + 0.5f) / static_cast<float>(image->width),
                               (static_cast<float>(y) + 0.5f) / static_cast<float>(image->height));
            const glm::vec3 direction = panorama_direction(uv, 0.0f);
            const glm::vec3 c = dusk ? dusk_sky(environment.sun_direction, direction) : daylight_sky(environment.sun_direction, environment.sun_color, direction);
            float* p = &image->rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image->width) + static_cast<std::size_t>(x)) * 3];
            p[0] = c.r;
            p[1] = c.g;
            p[2] = c.b;
        }
    }
    return image;
}

std::optional<glm::vec3> panorama_sun(const SkyImage& image, float rotation) {
    if (image.width <= 0 || image.height <= 0) return std::nullopt;
    // Average blocks so a sun a few pixels wide and a large bright cloud compare fairly.
    const int block = std::max(1, image.width / 256);
    const int bw = std::max(1, image.width / block), bh = std::max(1, image.height / block);
    double total = 0.0, total_weight = 0.0;
    float best = 0.0f;
    int best_x = 0, best_y = 0;
    for (int by = 0; by < bh; ++by) {
        const float theta = (static_cast<float>(by) + 0.5f) / static_cast<float>(bh) * kPi;
        const float weight = std::sin(theta);
        for (int bx = 0; bx < bw; ++bx) {
            float sum = 0.0f;
            for (int y = by * block; y < std::min((by + 1) * block, image.height); ++y) {
                for (int x = bx * block; x < std::min((bx + 1) * block, image.width); ++x) {
                    const float* p = &image.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 3];
                    sum += luminance({p[0], p[1], p[2]});
                }
            }
            const float average = sum / static_cast<float>(block * block);
            total += static_cast<double>(average * weight);
            total_weight += static_cast<double>(weight);
            if (average > best) {
                best = average;
                best_x = bx;
                best_y = by;
            }
        }
    }
    const double mean = total / std::max(total_weight, 1e-9);
    if (!(static_cast<double>(best) > 12.0 * mean && best > 1.0f)) return std::nullopt;
    const glm::vec2 uv((static_cast<float>(best_x) + 0.5f) / static_cast<float>(bw), (static_cast<float>(best_y) + 0.5f) / static_cast<float>(bh));
    return panorama_direction(uv, rotation);
}

}  // namespace shapeword
