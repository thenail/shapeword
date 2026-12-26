#include "bloom.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <glm/common.hpp>

namespace shapeword::render::detail {
namespace {

// One pass of a sliding average over 2 * radius + 1 pixels (the ends by the part they cover) along rows of `count`
// pixels that lie `step` apart. Beyond the picture there is no light.
void average(const std::vector<glm::vec3>& from, std::vector<glm::vec3>& to, std::size_t start, std::size_t step, int count, float radius) {
    const int whole = static_cast<int>(radius);
    const float part = radius - static_cast<float>(whole), weight = 1.0f / (2.0f * radius + 1.0f);
    const auto at = [&](int k) { return k >= 0 && k < count ? from[start + static_cast<std::size_t>(k) * step] : glm::vec3(0.0f); };
    glm::vec3 sum(0.0f);
    for (int k = -whole; k <= whole; ++k) sum += at(k);
    for (int k = 0; k < count; ++k) {
        to[start + static_cast<std::size_t>(k) * step] = glm::max(sum + part * (at(k - whole - 1) + at(k + whole + 1)), glm::vec3(0.0f)) * weight;
        sum += at(k + whole + 1) - at(k - whole);
    }
}

}  // namespace

void add_bloom(std::vector<glm::vec3>& light, int width, int height, float amount, float exposure) {
    if (!(amount > 0.0f) || light.empty()) return;
    const float scale = std::exp2(exposure);
    std::vector<glm::vec3> excess(light.size(), glm::vec3(0.0f));
    bool any = false;
    for (std::size_t i = 0; i < light.size(); ++i) {
        const glm::vec3 c = light[i] * scale;
        const float m = std::max({c.r, c.g, c.b});
        if (!(m > 1.0f) || !std::isfinite(m)) continue;
        excess[i] = c * ((std::min(m, 50.0f) - 1.0f) / m);
        any = true;
    }
    if (!any) return;
    std::vector<glm::vec3> spread(light.size()), other(light.size());
    for (const float share : {0.004f, 0.012f, 0.04f}) {
        // Three averages in a row are close to a bell curve of this width.
        const float sigma = share * static_cast<float>(height);
        const float radius = 0.5f * (std::sqrt(4.0f * sigma * sigma + 1.0f) - 1.0f);
        spread = excess;
        for (int pass = 0; pass < 3; ++pass) {
            for (int y = 0; y < height; ++y) average(spread, other, static_cast<std::size_t>(y) * static_cast<std::size_t>(width), 1, width, radius);
            for (int x = 0; x < width; ++x) average(other, spread, static_cast<std::size_t>(x), static_cast<std::size_t>(width), height, radius);
        }
        for (std::size_t i = 0; i < light.size(); ++i) light[i] += spread[i] * (amount / (3.0f * scale));
    }
}

}  // namespace shapeword::render::detail
