#pragma once

// A trained filter for the grain of path-traced pictures: the U-Net of Intel Open Image Denoise, with its published
// weights (third_party/oidn-weights) kept in the program and run by our own code on the processor. It leaves smooth
// walls and sharp edges where the wavelet filter (denoise.hpp) leaves blotches at few samples.

#include <vector>

#include <glm/vec3.hpp>

#include "denoise.hpp"

namespace shapeword::render::detail {

// Nothing if this build has no weights (the small one for browsers).
std::vector<glm::vec3> denoise_with_network(const DenoiseInput& input);

}  // namespace shapeword::render::detail
