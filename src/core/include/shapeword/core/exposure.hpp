#pragma once

// Whether a finished picture is badly exposed: mostly blown out to white, or mostly black. Lights
// that feel right in one program can be far too strong or weak in a given scene, and a model that
// only reads numbers cannot tell; the picture itself can.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace shapeword {

// `rgb` holds `pixels` 8-bit sRGB triples. A warning naming the problem and the fix, if any.
std::optional<std::string> exposure_warning(const std::uint8_t* rgb, std::size_t pixels);

// Lesser faults, for a critical look at a picture that is about to be final: dim, without anything
// bright in it, or nearly all in one color. Each may be meant.
std::vector<std::string> light_faults(const std::uint8_t* rgb, std::size_t pixels);

}  // namespace shapeword
