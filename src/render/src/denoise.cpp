#include "denoise.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

namespace shapeword::render::detail {
namespace {

constexpr int kIterations = 5;          // filter footprint grows 1, 2, 4, 8, 16 pixels
constexpr float kNormalPower = 32.0f;   // how strongly a change of facing stops the blur
constexpr float kDepthPerPixel = 0.03f; // relative depth change tolerated per pixel of distance
constexpr float kAlbedoSigma2 = 0.02f;  // squared surface-color difference that halves the weight (about)
// In standard deviations of the noise. Wide, as path-tracing noise has long tails: rare bright paths
// left out by a narrow test stay as soft blotches on walls and darken the image.
constexpr float kLuminanceSigma = 8.0f;
constexpr float kMinAlbedo = 0.02f;
constexpr float kKernel[3] = {3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 16.0f};  // B3 spline, by |offset|

float luminance(const glm::vec3& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

}  // namespace

std::vector<glm::vec3> denoise(const DenoiseInput& in) {
    const int w = in.width, h = in.height;
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    if (w <= 0 || h <= 0 || in.color.size() != n) return in.color;
    const auto at = [w](int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x); };

    // Filter lighting, not surface color: divide the albedo out, so textures and patterns stay sharp.
    std::vector<glm::vec3> albedo(n), light(n);
    std::vector<float> variance(n);
    for (std::size_t i = 0; i < n; ++i) {
        albedo[i] = glm::max(in.albedo[i], glm::vec3(kMinAlbedo));
        light[i] = in.color[i] / albedo[i];
        const float a = std::max(luminance(albedo[i]), kMinAlbedo);
        variance[i] = in.variance[i] / (a * a);
    }

    // With few samples a pixel cannot tell its own noise: estimate it from its neighbors instead.
    if (in.samples < 4) {
        std::vector<float> spatial(n);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float sum = 0.0f, sum2 = 0.0f, count = 0.0f;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int qx = x + dx, qy = y + dy;
                        if (qx < 0 || qy < 0 || qx >= w || qy >= h) continue;
                        const float l = luminance(light[at(qx, qy)]);
                        sum += l;
                        sum2 += l * l;
                        count += 1.0f;
                    }
                }
                const float mean = sum / count;
                spatial[at(x, y)] = std::max(variance[at(x, y)], sum2 / count - mean * mean);
            }
        }
        variance.swap(spatial);
    }

    std::vector<glm::vec3> next_light(n);
    std::vector<float> next_variance(n), blurred(n);
    for (int iteration = 0; iteration < kIterations; ++iteration) {
        const int step = 1 << iteration;
        // A slightly smoothed noise estimate steers the luminance test, as one pixel's is itself noisy.
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                float sum = 0.0f, weights = 0.0f;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int qx = x + dx, qy = y + dy;
                        if (qx < 0 || qy < 0 || qx >= w || qy >= h) continue;
                        const float k = (dx == 0 ? 0.5f : 0.25f) * (dy == 0 ? 0.5f : 0.25f);
                        sum += k * variance[at(qx, qy)];
                        weights += k;
                    }
                }
                blurred[at(x, y)] = sum / weights;
            }
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t p = at(x, y);
                const glm::vec3& np = in.normal[p];
                const bool sky_p = glm::dot(np, np) < 0.25f;
                const float zp = in.depth[p];
                const float lp = luminance(light[p]);
                const float noise = kLuminanceSigma * std::sqrt(std::max(blurred[p], 0.0f)) + 1e-6f;
                glm::vec3 sum(0.0f);
                float weights = 0.0f, variance_sum = 0.0f;
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int qx = x + dx * step, qy = y + dy * step;
                        if (qx < 0 || qy < 0 || qx >= w || qy >= h) continue;
                        const std::size_t q = at(qx, qy);
                        float weight = kKernel[std::abs(dx)] * kKernel[std::abs(dy)];
                        if (q != p) {
                            const glm::vec3& nq = in.normal[q];
                            const bool sky_q = glm::dot(nq, nq) < 0.25f;
                            if (sky_p != sky_q) continue;
                            if (!sky_p) {
                                weight *= std::pow(std::max(glm::dot(np, nq), 0.0f), kNormalPower);
                                const float pixels = static_cast<float>(step) * std::sqrt(static_cast<float>(dx * dx + dy * dy));
                                const float relative = std::abs(zp - in.depth[q]) / std::max(zp, 1e-4f);
                                weight *= std::exp(-relative / (kDepthPerPixel * pixels));
                            }
                            const glm::vec3 da = in.albedo[p] - in.albedo[q];
                            weight *= std::exp(-glm::dot(da, da) / kAlbedoSigma2);
                            weight *= std::exp(-std::abs(lp - luminance(light[q])) / noise);
                        }
                        if (!(weight > 0.0f)) continue;
                        sum += weight * light[q];
                        weights += weight;
                        variance_sum += weight * weight * variance[q];
                    }
                }
                next_light[p] = sum / weights;
                next_variance[p] = variance_sum / (weights * weights);
            }
        }
        light.swap(next_light);
        variance.swap(next_variance);
    }

    std::vector<glm::vec3> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = light[i] * albedo[i];
    return out;
}

}  // namespace shapeword::render::detail
