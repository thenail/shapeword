#include "denoise.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <thread>

#include <glm/common.hpp>
#include <glm/geometric.hpp>

namespace shapeword::render::detail {
namespace {

// Pixels between the neighbors compared at each pass: wider and wider, then two close ones that smooth what the
// gaps between far neighbors left uneven.
constexpr int kSteps[] = {1, 2, 4, 8, 16, 2, 1};
constexpr int kNormalSquarings = 5;     // how strongly a change of facing stops the blur: its cosine to the power 32
constexpr float kDepthPerPixel = 0.03f; // relative depth change tolerated per pixel of distance
constexpr float kAlbedoSigma2 = 0.02f;  // squared surface-color difference that halves the weight (about)
// How different the light of two pixels may be, in standard deviations of the noise. The light around each is
// compared strictly, its own more loosely: one pixel among noise with long tails looks dark and certain until a rare
// bright path finds it, and judged by itself it would leave out the bright ones. Walls then turn blotchy and too dark.
constexpr float kAroundSigma = 2.0f;
constexpr float kOwnSigma = 10.0f;
constexpr float kMinAlbedo = 0.02f;
// A pixel that finds less than this share of its close neighbors alike lies on an edge, and shows a bit of each side.
constexpr float kEdgeSupport = 0.35f;
constexpr float kEdgeMisfit = 0.03f;    // squared difference at which a mix of the two sides no longer explains it
// How far off that mix may be: a share of the difference between the sides, larger the worse the mix explains the
// pixel, and of its own brightness. A pixel with less noise than that knows better, and keeps the more of its own light.
constexpr float kMixErrorOfDifference = 0.1f;
constexpr float kMixErrorOfMisfit = 3.0f;
constexpr float kMixErrorOfLight = 0.1f;
// Pixels close to an edge pixel that look like it tell its light too: how far away, how unlike they may be, how much
// of them it takes (one just like it counts 1), and how far off they may be, as a share of their brightness.
constexpr int kAlikeReach = 4;
constexpr float kAlikeSpread = 0.03f;
constexpr float kAlikeFewest = 0.7f;
constexpr float kAlikeError = 0.3f;
constexpr float kKernel[3] = {3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 16.0f};  // B3 spline, by |offset|

float luminance(const glm::vec3& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

// Runs `row` for every row of the picture, on several threads. Rows only write their own pixels.
template <typename Row>
void for_rows(const DenoiseInput& in, const Row& row) {
    std::atomic<int> next{0};
    const auto work = [&] {
        for (int y = next++; y < in.height; y = next++) row(y);
    };
    std::vector<std::thread> pool;
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)  // a page without threads has just the one: starting one throws
    for (int i = 1; i < std::min(in.threads, in.height); ++i) pool.emplace_back(work);
#endif
    work();
    for (std::thread& t : pool) t.join();
}

// Whether two pixels close to each other show the same flat or gently curved surface.
bool same_surface(const DenoiseInput& in, std::size_t p, std::size_t q) {
    const glm::vec3 da = in.albedo[p] - in.albedo[q];
    return glm::dot(in.normal[p], in.normal[q]) > 0.95f && glm::dot(da, da) < 0.01f &&
           std::abs(in.depth[p] - in.depth[q]) < 0.1f * in.depth[p];
}

// One of the surfaces around an edge pixel: the means of the neighbors that show it.
struct Side {
    glm::vec3 normal{0.0f}, albedo{0.0f}, light{0.0f};
    float count = 0.0f;
};

// The light of the pixels around an edge pixel that look like it: along a wire, a seam, a row of leaves. Pixels on
// surfaces give their filtered light, others on edges their own.
struct Alike {
    glm::vec3 light{0.0f};
    float variance = 0.0f;
    float weight = 0.0f;
};

Alike light_alike(const DenoiseInput& in, const std::vector<glm::vec3>& light, const std::vector<float>& support, const std::vector<glm::vec3>& own,
                  const std::vector<float>& noise, int x, int y) {
    const std::size_t p = static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(x);
    Alike like;
    for (int qy = std::max(y - kAlikeReach, 0); qy <= std::min(y + kAlikeReach, in.height - 1); ++qy) {
        for (int qx = std::max(x - kAlikeReach, 0); qx <= std::min(x + kAlikeReach, in.width - 1); ++qx) {
            const std::size_t q = static_cast<std::size_t>(qy) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(qx);
            if (q == p) continue;
            const glm::vec3 dn = in.normal[p] - in.normal[q], da = in.albedo[p] - in.albedo[q];
            const float dz = (in.depth[p] - in.depth[q]) / std::max(in.depth[p], 1e-4f);
            const float w = std::exp(-(glm::dot(dn, dn) + glm::dot(da, da) + dz * dz) / kAlikeSpread);
            if (w < 0.01f) continue;
            const bool filtered = support[q] >= kEdgeSupport;
            like.light += w * (filtered ? light[q] : own[q]);
            like.variance += w * w * (filtered ? 0.0f : noise[q]);
            like.weight += w;
        }
    }
    if (like.weight > 0.0f) {
        like.light /= like.weight;
        like.variance /= like.weight * like.weight;
    }
    return like;
}

// The light of a pixel on an edge. Two sides are mixed from the filtered light on either, in the proportion its normal
// and surface color tell. Where no two sides explain it (a thing thinner than a pixel, a corner of three) pixels that
// look like it do. Its `own` light counts the more, the less `noise` (variance) that has.
glm::vec3 edge_light(const DenoiseInput& in, const std::vector<glm::vec3>& light, const std::vector<float>& support, int x, int y,
                     const glm::vec3& own, float noise, const std::vector<glm::vec3>& raw, const std::vector<float>& raw_noise) {
    const std::size_t p = static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(x);
    Side sides[4];
    int found = 0;
    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            const int qx = x + dx, qy = y + dy;
            if (qx < 0 || qy < 0 || qx >= in.width || qy >= in.height) continue;
            const std::size_t q = static_cast<std::size_t>(qy) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(qx);
            if (support[q] < kEdgeSupport) continue;
            int s = 0;
            for (; s < found; ++s) {
                const glm::vec3 dn = sides[s].normal / sides[s].count - in.normal[q], da = sides[s].albedo / sides[s].count - in.albedo[q];
                if (glm::dot(dn, dn) + glm::dot(da, da) < 0.02f) break;
            }
            if (s == 4) continue;
            if (s == found) ++found;
            sides[s].normal += in.normal[q];
            sides[s].albedo += in.albedo[q];
            sides[s].light += light[q];
            sides[s].count += 1.0f;
        }
    }
    for (int s = 0; s < found; ++s) {
        sides[s].normal /= sides[s].count;
        sides[s].albedo /= sides[s].count;
        sides[s].light /= sides[s].count;
    }
    float best = kEdgeMisfit, difference = 0.0f;
    glm::vec3 result = own;
    for (int a = 0; a < found; ++a) {
        for (int b = a; b < found; ++b) {
            const int steps = a == b ? 0 : 16;
            for (int k = 0; k <= steps; ++k) {
                const float share = steps == 0 ? 0.0f : static_cast<float>(k) / static_cast<float>(steps);
                glm::vec3 normal = glm::mix(sides[a].normal, sides[b].normal, share);
                const float length = glm::length(normal);
                if (length > 1e-4f) normal /= length;
                const glm::vec3 albedo = glm::mix(sides[a].albedo, sides[b].albedo, share);
                const glm::vec3 dn = normal - in.normal[p], da = albedo - in.albedo[p];
                const float misfit = glm::dot(dn, dn) + glm::dot(da, da);
                if (misfit >= best) continue;
                best = misfit;
                difference = std::abs(luminance(sides[a].light) - luminance(sides[b].light));
                // With the least color that light was divided by: a side without color (the sky through glass) has light too.
                const glm::vec3 color = glm::mix(glm::max(sides[a].albedo, glm::vec3(kMinAlbedo)) * sides[a].light,
                                                 glm::max(sides[b].albedo, glm::vec3(kMinAlbedo)) * sides[b].light, share);
                result = color / glm::max(albedo, glm::vec3(kMinAlbedo));
            }
        }
    }
    // Three estimates, each counting the more, the smaller its likely error: the mix, similar pixels, and its own light.
    glm::vec3 sum = own / (noise + 1e-12f);
    float sure = 1.0f / (noise + 1e-12f);
    if (best < kEdgeMisfit) {
        const float error = (kMixErrorOfDifference + kMixErrorOfMisfit * std::sqrt(best)) * difference + kMixErrorOfLight * luminance(result);
        const float s = 1.0f / (error * error + 1e-12f);
        sum += result * s;
        sure += s;
    }
    const Alike like = light_alike(in, light, support, raw, raw_noise, x, y);
    if (like.weight >= kAlikeFewest) {
        const float error = kAlikeError * luminance(like.light);
        const float s = 1.0f / (error * error + like.variance + 1e-12f);
        sum += like.light * s;
        sure += s;
    }
    return sum / sure;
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

    // The light around each pixel and how noisy that is, over the same surface close by. Neighbors share one estimate
    // of their noise too, as a pixel's own is as uncertain as its light.
    std::vector<float> around(n), around_variance(n), shared_variance(n);
    for_rows(in, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t p = at(x, y);
            float sum = 0.0f, noise = 0.0f, count = 0.0f;
            for (int qy = std::max(y - 2, 0); qy <= std::min(y + 2, h - 1); ++qy) {
                for (int qx = std::max(x - 2, 0); qx <= std::min(x + 2, w - 1); ++qx) {
                    const std::size_t q = at(qx, qy);
                    if (q != p && !same_surface(in, p, q)) continue;
                    sum += luminance(light[q]);
                    noise += variance[q];
                    count += 1.0f;
                }
            }
            around[p] = sum / count;
            around_variance[p] = noise / (count * count);
            shared_variance[p] = noise / count;
        }
    });
    // What edge pixels are mended with at the end: their own light, and the noise of all pixels around.
    const std::vector<glm::vec3> own_light = light;
    std::vector<float> close_variance(n);
    for_rows(in, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float sum = 0.0f, count = 0.0f;
            for (int qy = std::max(y - 1, 0); qy <= std::min(y + 1, h - 1); ++qy) {
                for (int qx = std::max(x - 1, 0); qx <= std::min(x + 1, w - 1); ++qx, count += 1.0f) sum += variance[at(qx, qy)];
            }
            close_variance[at(x, y)] = sum / count;
        }
    });
    const std::vector<float> own_variance = variance;
    variance.swap(shared_variance);

    std::vector<glm::vec3> next_light(n);
    std::vector<float> next_variance(n), blurred(n), support(n, 0.0f);
    for (std::size_t pass = 0; pass < std::size(kSteps); ++pass) {
        const int step = kSteps[pass];
        // A slightly smoothed noise estimate steers the luminance test, as one pixel's is itself noisy.
        for_rows(in, [&](int y) {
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
        });
        for_rows(in, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const std::size_t p = at(x, y);
                const glm::vec3& np = in.normal[p];
                const bool sky_p = glm::dot(np, np) < 0.25f;
                const float zp = in.depth[p];
                const float lp = luminance(light[p]);
                const float own_noise = kOwnSigma * std::sqrt(std::max(blurred[p], 0.0f)) + 1e-6f;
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
                            float unlike = 0.0f;  // as an exponent
                            if (!sky_p) {
                                float facing = std::max(glm::dot(np, nq), 0.0f);
                                for (int k = 0; k < kNormalSquarings; ++k) facing *= facing;
                                if (!(facing > 0.0f)) continue;
                                weight *= facing;
                                const float pixels = static_cast<float>(step) * std::sqrt(static_cast<float>(dx * dx + dy * dy));
                                unlike += std::abs(zp - in.depth[q]) / (std::max(zp, 1e-4f) * kDepthPerPixel * pixels);
                            }
                            const glm::vec3 da = in.albedo[p] - in.albedo[q];
                            unlike += glm::dot(da, da) / kAlbedoSigma2;
                            if (pass == 0) support[p] += weight * std::exp(-unlike) / (1.0f - kKernel[0] * kKernel[0]);
                            unlike += std::abs(around[p] - around[q]) / (kAroundSigma * std::sqrt(around_variance[p] + around_variance[q]) + 1e-6f);
                            weight *= std::exp(-unlike - std::abs(lp - luminance(light[q])) / own_noise);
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
        });
        light.swap(next_light);
        variance.swap(next_variance);
    }

    for_rows(in, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t p = at(x, y);
            next_light[p] = light[p];
            if (support[p] >= kEdgeSupport) continue;
            // A rare bright path raises a pixel's own noise far above that around it.
            const float noise = std::max(close_variance[p], own_variance[p]);
            next_light[p] = edge_light(in, light, support, x, y, own_light[p], noise, own_light, close_variance);
        }
    });
    light.swap(next_light);

    std::vector<glm::vec3> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = light[i] * albedo[i];
    return out;
}

}  // namespace shapeword::render::detail
