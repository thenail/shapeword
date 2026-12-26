#include "shapeword/core/exposure.hpp"

#include <algorithm>
#include <cmath>

#include "shapeword/core/display.hpp"

namespace shapeword {

std::optional<std::string> exposure_warning(const std::uint8_t* rgb, std::size_t pixels) {
    if (rgb == nullptr || pixels == 0) return std::nullopt;
    std::size_t white = 0, black = 0;
    for (std::size_t i = 0; i < pixels; ++i) {
        const std::uint8_t brightest = std::max({rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2]});
        if (brightest >= 254) ++white;
        if (brightest <= 12) ++black;
    }
    const auto percent = [&](std::size_t n) {
        return std::to_string(static_cast<int>(std::lround(100.0 * static_cast<double>(n) / static_cast<double>(pixels))));
    };
    // A well lit picture can have bright highlights and a bright floor near a softbox (a fifth to
    // a third of it, more in the viewer than in renders); past half it is lost detail.
    if (white * 100 > pixels * 50) {
        return percent(white) + "% of the picture is pure white (overexposed), so shapes and shadows there are lost: "
               "set_environment view_transform \"agx\" so bright surfaces keep their shading, or exposure -1 (each "
               "step halves the light); or lower what lights it: ambient (1 alone lights white surfaces fully), "
               "sun_strength, the lights' power (a light at 2-3 m needs only tens of watts) or emission_strength. "
               "Ignore this if a plain white background is intended";
    }
    if (black * 100 > pixels * 60) {
        return percent(black) + "% of the picture is nearly black (underexposed): raise set_environment exposure "
               "(+1 doubles the light), the lights' power or ambient, or add a light, unless a dark night scene is "
               "intended";
    }
    return std::nullopt;
}

float metered_exposure(const std::vector<glm::vec3>& linear, ViewTransform view, float middle) {
    std::vector<float> light;
    for (const glm::vec3& c : linear) light.push_back(0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b);
    if (light.empty()) return 0.0f;
    const auto half = light.begin() + static_cast<std::ptrdiff_t>(light.size() / 2);
    std::nth_element(light.begin(), half, light.end());
    if (!(*half > 1e-7f)) return 0.0f;
    float low = -6.0f, high = 8.0f;
    for (int k = 0; k < 30; ++k) {
        const float exposure = 0.5f * (low + high);
        (display_color(glm::vec3(*half), view, exposure).g < middle ? low : high) = exposure;
    }
    return 0.5f * (low + high);
}

std::vector<std::string> light_faults(const std::uint8_t* rgb, std::size_t pixels) {
    std::vector<std::string> faults;
    if (rgb == nullptr || pixels == 0) return faults;
    // The thresholds were set on pictures judged side by side: the ones called dim or murky, and the ones preferred.
    std::vector<float> light(pixels), red(pixels), blue(pixels);  // brightness as seen; color as how far it leans to red and to blue
    for (std::size_t i = 0; i < pixels; ++i) {
        const float r = static_cast<float>(rgb[3 * i]) / 255.0f, g = static_cast<float>(rgb[3 * i + 1]) / 255.0f, b = static_cast<float>(rgb[3 * i + 2]) / 255.0f;
        const float mean = (r + g + b) / 3.0f + 0.03f;  // near black no color counts for much
        light[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        red[i] = (r - g) / mean;
        blue[i] = (b - 0.5f * (r + g)) / mean;
    }
    const auto at = [&](std::vector<float> values, double share) {
        const std::size_t k = std::min(pixels - 1, static_cast<std::size_t>(share * static_cast<double>(pixels)));
        std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(k), values.end());
        return values[k];
    };
    const auto percent = [](float share) { return std::to_string(static_cast<int>(std::lround(100.0f * share))) + "%"; };
    const float middle = at(light, 0.5), bright = at(light, 0.99);
    if (middle < 0.31f) faults.push_back("dim: half of the picture is darker than " + percent(middle) + " of white");
    if (bright < 0.55f) faults.push_back("flat: almost nothing in the picture is brighter than " + percent(bright) + " of white, so it has no highlight");
    const float to_red = at(red, 0.5), to_blue = at(blue, 0.5);
    std::size_t alike = 0;
    for (std::size_t i = 0; i < pixels; ++i) {
        if (std::hypot(red[i] - to_red, blue[i] - to_blue) < 0.15f) ++alike;
    }
    const float share = static_cast<float>(alike) / static_cast<float>(pixels);
    if (share >= 0.5f && std::hypot(to_red, to_blue) >= 0.3f) {
        faults.push_back("one color: " + percent(share) + " of the picture has the same tint. Light from another side in another color, or things in other colors, set it off");
    }
    return faults;
}

}  // namespace shapeword
