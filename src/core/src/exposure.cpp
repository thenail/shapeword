#include "shapeword/core/exposure.hpp"

#include <algorithm>
#include <cmath>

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

}  // namespace shapeword
