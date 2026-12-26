#pragma once

// Whether a finished picture is badly exposed: mostly blown out to white, or mostly black. Lights
// that feel right in one program can be far too strong or weak in a given scene, and a model that
// only reads numbers cannot tell; the picture itself can.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

// `rgb` holds `pixels` 8-bit sRGB triples. A warning naming the problem and the fix, if any.
std::optional<std::string> exposure_warning(const std::uint8_t* rgb, std::size_t pixels);

// Lesser faults, for a critical look at a picture that is about to be final: dim, without anything
// bright in it, or nearly all in one color. Each may be meant.
std::vector<std::string> light_faults(const std::uint8_t* rgb, std::size_t pixels);

// The exposure (Environment::exposure) at which the middle of the picture's brightnesses shows as `middle` (0..1, as
// seen), from its light before any exposure. -6 to 8; 0 for a picture without light.
float metered_exposure(const std::vector<glm::vec3>& linear, ViewTransform view, float middle);

}  // namespace shapeword
