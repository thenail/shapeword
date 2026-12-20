#include "shapeword/core/display.hpp"

#include <algorithm>
#include <cmath>

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/mat3x3.hpp>

namespace shapeword {
namespace {

glm::vec3 agx_contrast(const glm::vec3& x) {
    const glm::vec3 x2 = x * x;
    const glm::vec3 x4 = x2 * x2;
    return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f;
}

glm::vec3 agx(const glm::vec3& linear) {
    // Column-major, as in the GLSL original.
    const glm::mat3 inset(0.842479062253094f, 0.0423282422610123f, 0.0423756549057051f,
                          0.0784335999999992f, 0.878468636469772f, 0.0784336f,
                          0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f);
    const glm::mat3 outset(1.19687900512017f, -0.0528968517574562f, -0.0529716355144438f,
                           -0.0980208811401368f, 1.15190312990417f, -0.0980434501171241f,
                           -0.0990297440797205f, -0.0989611768448433f, 1.15107367264116f);
    constexpr float kMinEv = -12.47393f, kMaxEv = 4.026069f;
    glm::vec3 v = inset * glm::max(linear, glm::vec3(0.0f));
    v = glm::clamp(glm::log2(glm::max(v, glm::vec3(1e-10f))), kMinEv, kMaxEv);
    v = (v - kMinEv) / (kMaxEv - kMinEv);
    v = agx_contrast(v);
    // Back from AgX's own primaries; the result is already display encoded (gamma 2.2).
    return glm::clamp(outset * v, 0.0f, 1.0f);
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
