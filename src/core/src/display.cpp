#include "shapeword/core/display.hpp"

#include <algorithm>
#include <cmath>

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/mat3x3.hpp>

namespace shapeword {
namespace {

// AgX as Blender 5.2 shows it, fitted to what Blender's own view transform makes of 8,000 colors
// (grey ramps from 2^-12 to 2^6, random colors at every brightness, pure primaries): within 1/255 on
// average and 2/255 on greys. Into a working space a little less pure than sRGB, then the log2 of
// the light from 2^lo to 2^hi through a smooth S-curve (24 cubic pieces, monotone), back out and
// sRGB encoded.
constexpr float kAgxLow = -9.91276492f, kAgxHigh = 6.42143743f;
constexpr float kAgxCurve[25] = {0.0f, 0.000451442771f, 0.00101966101f, 0.00205095757f, 0.00382309027f, 0.00688625462f, 0.0120907272f, 0.0213420717f, 0.0370281361f, 0.0646197486f, 0.109576798f, 0.18239106f, 0.277367813f, 0.383398711f, 0.490630588f, 0.594380098f, 0.688697096f, 0.773843191f, 0.847963525f, 0.912692091f, 0.966906974f, 1.0f, 1.0f, 1.0f, 1.0f};
constexpr float kAgxSlope[25] = {0.0108346265f, 0.0120754493f, 0.0175853783f, 0.0312918647f, 0.0538870757f, 0.0925564872f, 0.159874857f, 0.279324326f, 0.480029992f, 0.820704308f, 1.33418477f, 1.97836449f, 2.40479691f, 2.55907214f, 2.53108691f, 2.37140765f, 2.14793331f, 1.9020376f, 1.65856366f, 1.41616945f, 0.986376361f, 0.0f, 0.0f, 0.0f, 0.0f};

float agx_curve(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    const int i = std::min(static_cast<int>(t * 24.0f), 23);
    const float u = t * 24.0f - static_cast<float>(i), h = 1.0f / 24.0f;
    const float u2 = u * u, u3 = u2 * u;
    return (2 * u3 - 3 * u2 + 1) * kAgxCurve[i] + (u3 - 2 * u2 + u) * h * kAgxSlope[i] + (-2 * u3 + 3 * u2) * kAgxCurve[i + 1] +
           (u3 - u2) * h * kAgxSlope[i + 1];
}

glm::vec3 agx(const glm::vec3& linear) {
    // Column-major.
    const glm::mat3 inset(0.563553776f, 0.123769018f, 0.0995482763f, 0.336513108f, 0.745311637f, 0.202470397f, 0.0999331166f, 0.130919345f, 0.697981326f);
    const glm::mat3 outset(1.86561433f, -0.238820934f, -0.207399091f, -0.71420136f, 1.31650122f, -0.312021572f, -0.151412965f, -0.0776802905f, 1.51942066f);
    glm::vec3 v = inset * glm::max(linear, glm::vec3(0.0f));
    v = glm::clamp(glm::log2(glm::max(v, glm::vec3(1e-10f))), kAgxLow, kAgxHigh);
    v = (v - kAgxLow) / (kAgxHigh - kAgxLow);
    v = glm::clamp(outset * glm::vec3(agx_curve(v.x), agx_curve(v.y), agx_curve(v.z)), 0.0f, 1.0f);
    const auto encode = [](float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; };
    return {encode(v.x), encode(v.y), encode(v.z)};
}

}  // namespace

glm::vec3 display_color(const glm::vec3& linear, ViewTransform view, float exposure) {
    const glm::vec3 c = linear * std::exp2(exposure);
    if (view == ViewTransform::AgX) return agx(c);
    // The sRGB curve itself, as colors are read with it: a hex color shown unlit comes back as
    // the same hex.
    const glm::vec3 clipped = glm::clamp(c, 0.0f, 1.0f);
    const auto encode = [](float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; };
    return {encode(clipped.r), encode(clipped.g), encode(clipped.b)};
}

}  // namespace shapeword
