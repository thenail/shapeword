#pragma once

// Removes the grain left in a path-traced image while keeping edges: an edge-aware a-trous wavelet
// filter guided by each pixel's surface color, normal, depth and measured noise.

#include <vector>

#include <glm/vec3.hpp>

namespace shapeword::render::detail {

struct DenoiseInput {
    int width = 0;
    int height = 0;
    int samples = 1;                // per pixel
    int threads = 1;                // to work with
    std::vector<glm::vec3> color;   // linear light, the average of the samples
    std::vector<float> variance;    // of each pixel's average luminance
    std::vector<glm::vec3> albedo;  // surface color of the first rough surface seen
    std::vector<glm::vec3> normal;  // its normal (zero where the ray met the sky)
    std::vector<float> depth;       // its distance along the ray
};

std::vector<glm::vec3> denoise(const DenoiseInput& input);

}  // namespace shapeword::render::detail
