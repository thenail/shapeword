#include "shapeword/render/path_tracer.hpp"

#include <algorithm>
#include <cstring>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include "bloom.hpp"
#include "denoise.hpp"
#include "network.hpp"
#include "oidn.hpp"
#include "gpu.hpp"
#include "shapeword/core/job.hpp"
#include "shapeword/core/cores.hpp"
#include "shapeword/ops/bvh.hpp"
#include "shapeword/ops/deform.hpp"
#include "shapeword/ops/material_graph.hpp"
#include "shapeword/ops/pattern.hpp"
#include "shapeword/ops/tangents.hpp"
#include "shapeword/core/display.hpp"
#include "shapeword/core/sky.hpp"

namespace shapeword::render {
namespace {

using ops::Ray;

// With motion blur: the slice of the shutter time the sample this thread traces belongs to. Each
// thread traces one sample at a time, so every ray of a path sees the scene at one moment.
thread_local std::uint32_t t_slice = ops::kEverySlice;

// The moment of the shutter time sample k is taken at: spread by the bit-reversed sample number, so
// the first few samples already cover the whole shutter time (adaptive sampling stops smooth parts
// of the picture after a few).
std::size_t moment_of(int k, std::size_t moments) {
    std::uint32_t bits = static_cast<std::uint32_t>(k);
    bits = (bits << 16) | (bits >> 16);
    bits = ((bits & 0x00ff00ffu) << 8) | ((bits & 0xff00ff00u) >> 8);
    bits = ((bits & 0x0f0f0f0fu) << 4) | ((bits & 0xf0f0f0f0u) >> 4);
    bits = ((bits & 0x33333333u) << 2) | ((bits & 0xccccccccu) >> 2);
    bits = ((bits & 0x55555555u) << 1) | ((bits & 0xaaaaaaaau) >> 1);
    const double fraction = static_cast<double>(bits) / 4294967296.0;
    return std::min(moments - 1, static_cast<std::size_t>(fraction * static_cast<double>(moments)));
}

constexpr float kPi = glm::pi<float>();
// Light units match the viewer's: it shows a sun of strength S as 0.2 S of plain diffuse light,
// which a Lambert surface gets from an irradiance of 0.2 pi S.
constexpr float kLightScale = 0.2f * kPi;
constexpr float kSunAngle = 0.026f;      // radians across the sun's disk: soft shadow edges (1.5 degrees)
constexpr float kLampRadius = 0.1f;      // meters, Blender's default lamp radius
constexpr float kMinAlpha = 0.002f;      // GGX alpha floor: mirror-like but not a delta
constexpr int kAdaptiveBlock = 8;          // pixels across a block that stops sampling together
constexpr float kAdaptiveNoise = 0.05f;   // noise left (relative to brightness) at which a block stops
constexpr int kGlassBounces = 12;         // glass surfaces a path may cross besides its max_bounces
constexpr float kShadowWorth = 0.01f;    // light (white = 1) below which a shadow ray is traced only now and then
constexpr float kRegularAlpha = 0.09f;   // after a rough bounce glossy surfaces are at least this rough (roughness 0.3): no caustic fireflies
constexpr float kSmoothAlpha = 0.01f;    // below this a surface counts as a mirror for the denoiser
constexpr int kMaxGlassLayers = 8;       // glass surfaces a shadow ray may pass through
constexpr int kMaxNestedGlass = 4;       // glass objects inside one another a path keeps track of
constexpr float kInfinity = std::numeric_limits<float>::max();
constexpr int kTile = 16;
constexpr int kSkyGridWidth = 2048;  // the panorama is importance-sampled on a grid at most this size
constexpr int kSkyGridHeight = 1024;
constexpr int kSmoothSkyGridWidth = 256;  // and for the daylight sky

// ---- random numbers ----
// A pixel's samples draw their first numbers (the spot in the pixel, the point on the lens, the
// first light and bounce) from a shuffled, Owen-scrambled Sobol sequence (Burley 2020), in pairs:
// spread evenly over the samples taken so far, so soft shadows, depth of field and edges smooth
// out faster than with independent numbers. Later numbers come from PCG32. Everything is seeded per
// pixel and sample, so images do not depend on threads.

std::uint32_t reverse_bits(std::uint32_t x) {
    x = ((x >> 1) & 0x55555555u) | ((x & 0x55555555u) << 1);
    x = ((x >> 2) & 0x33333333u) | ((x & 0x33333333u) << 2);
    x = ((x >> 4) & 0x0F0F0F0Fu) | ((x & 0x0F0F0F0Fu) << 4);
    x = ((x >> 8) & 0x00FF00FFu) | ((x & 0x00FF00FFu) << 8);
    return (x >> 16) | (x << 16);
}

// Laine and Karras' hash, which scrambles the higher bits by the lower ones only.
std::uint32_t laine_karras(std::uint32_t x, std::uint32_t seed) {
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return x;
}

std::uint32_t owen_scramble(std::uint32_t x, std::uint32_t seed) {
    return reverse_bits(laine_karras(reverse_bits(x), seed));
}

std::uint32_t hash32(std::uint32_t a, std::uint32_t b) {
    std::uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    return h ^ (h >> 16);
}

// The first two dimensions of the Sobol sequence.
std::uint32_t sobol0(std::uint32_t i) { return reverse_bits(i); }
std::uint32_t sobol1(std::uint32_t i) {
    std::uint32_t r = 0, v = 0x80000000u;
    for (; i != 0; i >>= 1, v ^= v >> 1) {
        if (i & 1u) r ^= v;
    }
    return r;
}

constexpr int kSobolNumbers = 24;  // per sample, before PCG takes over

struct Random {
    std::uint64_t state;
    std::uint32_t pixel_seed = 0, sample_index = 0;
    int drawn = kSobolNumbers;  // numbers drawn this sample; past kSobolNumbers: PCG only
    float second = 0.0f;        // the other half of the current Sobol pair
    explicit Random(std::uint64_t seed) : state(seed * 6364136223846793005ull + 1442695040888963407ull) { next(); }
    // For sample `index` of a pixel: Sobol first.
    Random(std::uint64_t seed, std::uint32_t pixel, std::uint32_t index) : Random(seed) {
        pixel_seed = hash32(pixel, 0x5eed1234u);
        sample_index = index;
        drawn = 0;
    }
    std::uint32_t next() {
        const std::uint64_t old = state;
        state = old * 6364136223846793005ull + 1442695040888963407ull;
        const auto xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
        const auto rot = static_cast<std::uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
    }
    float uniform() {
        if (drawn >= kSobolNumbers) return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f);
        const int k = drawn++;
        if (k & 1) return second;
        // A new pair: each pair shuffles the order of the samples differently, so pairs do not line up.
        const std::uint32_t pair = static_cast<std::uint32_t>(k >> 1);
        const std::uint32_t seed = hash32(pixel_seed, pair);
        const std::uint32_t index = owen_scramble(sample_index, seed);
        const std::uint32_t a = owen_scramble(sobol0(index), hash32(seed, 1u)), b = owen_scramble(sobol1(index), hash32(seed, 2u));
        second = static_cast<float>(b >> 8) * (1.0f / 16777216.0f);
        return static_cast<float>(a >> 8) * (1.0f / 16777216.0f);
    }
};

// x to the fifth, for Schlick's Fresnel: a few multiplications instead of std::pow.
inline float pow5(float x) {
    const float x2 = x * x;
    return x2 * x2 * x;
}

std::uint64_t mix_seed(std::uint64_t a, std::uint64_t b) {
    std::uint64_t z = a * 0x9E3779B97F4A7C15ull + b + 0x632BE59BD9B4E019ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

float luminance(const glm::vec3& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

// An orthonormal frame around a unit normal.
void frame(const glm::vec3& n, glm::vec3& t, glm::vec3& b) {
    const float sign = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (sign + n.z);
    const float c = n.x * n.y * a;
    t = glm::vec3(1.0f + sign * n.x * n.x * a, sign * c, -sign * n.x);
    b = glm::vec3(c, sign + n.y * n.y * a, -n.y);
}

// A GGX microfacet normal around n.
glm::vec3 sample_ggx(const glm::vec3& n, float alpha, float u1, float u2) {
    glm::vec3 t, b;
    frame(n, t, b);
    const float a2 = alpha * alpha;
    const float cos_theta = std::sqrt((1.0f - u2) / (1.0f + (a2 - 1.0f) * u2));
    const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    const float phi = 2.0f * kPi * u1;
    return t * (sin_theta * std::cos(phi)) + b * (sin_theta * std::sin(phi)) + n * cos_theta;
}

float ggx_d(float nh, float alpha) {
    const float a2 = alpha * alpha;
    const float d = nh * nh * (a2 - 1.0f) + 1.0f;
    return a2 / (kPi * d * d);
}

float smith_g1(float x, float alpha) {
    const float a2 = alpha * alpha;
    x = std::abs(x);
    return 2.0f * x / (x + std::sqrt(a2 + (1.0f - a2) * x * x));
}

// How much of the light arriving from `cos_v` a white GGX surface of roughness `alpha` reflects
// with a single bounce off its microfacets: the rest bounces between them before it leaves, which
// a single-scatter model loses, so rough metals come out too dark. A table over cos_v and
// sqrt(alpha), integrated once with a fixed set of directions.
float ggx_albedo(float cos_v, float alpha) {
    constexpr int kSize = 32, kDirections = 512;
    static const std::vector<float> table = [] {
        std::vector<float> t(static_cast<std::size_t>(kSize * kSize));
        const glm::vec3 n(0.0f, 0.0f, 1.0f);
        for (int j = 0; j < kSize; ++j) {
            const float r = (static_cast<float>(j) + 0.5f) / kSize;
            const float a = std::max(r * r, kMinAlpha);
            for (int i = 0; i < kSize; ++i) {
                const float nv = (static_cast<float>(i) + 0.5f) / kSize;
                const glm::vec3 wo(std::sqrt(1.0f - nv * nv), 0.0f, nv);
                double sum = 0.0;
                for (int k = 0; k < kDirections; ++k) {
                    // Hammersley points; the half-vector drawn from D, so weight = G * vh / (nv * nh).
                    const float u1 = (static_cast<float>(k) + 0.5f) / kDirections;
                    const float u2 = static_cast<float>(reverse_bits(static_cast<std::uint32_t>(k))) * (1.0f / 4294967296.0f);
                    const glm::vec3 h = sample_ggx(n, a, u2, u1);
                    const float vh = glm::dot(wo, h);
                    if (vh <= 0.0f) continue;
                    const glm::vec3 wi = 2.0f * vh * h - wo;
                    if (wi.z <= 0.0f) continue;
                    sum += smith_g1(wi.z, a) * smith_g1(nv, a) * vh / (nv * std::max(h.z, 1e-6f));
                }
                t[static_cast<std::size_t>(j * kSize + i)] = static_cast<float>(std::min(sum / kDirections, 1.0));
            }
        }
        return t;
    }();
    const float x = std::clamp(cos_v * kSize - 0.5f, 0.0f, kSize - 1.0f), y = std::clamp(std::sqrt(alpha) * kSize - 0.5f, 0.0f, kSize - 1.0f);
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), x1 = std::min(x0 + 1, kSize - 1), y1 = std::min(y0 + 1, kSize - 1);
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
    const auto at = [&](int i, int j) { return table[static_cast<std::size_t>(j * kSize + i)]; };
    const float e = (at(x0, y0) * (1.0f - fx) + at(x1, y0) * fx) * (1.0f - fy) + (at(x0, y1) * (1.0f - fx) + at(x1, y1) * fx) * fy;
    return std::max(e, 0.05f);
}

// Fresnel reflectance of a dielectric; `eta` is the ratio of the indices (incident / transmitted).
float fresnel_dielectric(float cos_i, float eta) {
    const float sin2_t = eta * eta * (1.0f - cos_i * cos_i);
    if (sin2_t >= 1.0f) return 1.0f;  // total internal reflection
    const float cos_t = std::sqrt(1.0f - sin2_t);
    const float rs = (eta * cos_i - cos_t) / (eta * cos_i + cos_t);
    const float rp = (cos_i - eta * cos_t) / (cos_i + eta * cos_t);
    return 0.5f * (rs * rs + rp * rp);
}

// What one bounce off rough glass (reflected or refracted through a GGX microfacet, chosen by
// Fresnel, as sample_glass does) keeps of white light arriving from `cos_v`, entering (`front`) or
// leaving glass of index `ior`. Like ggx_albedo for metals: dividing by it gives back what bounces
// between the microfacets, so frosted glass neither darkens nor glows. A table over cos_v,
// sqrt(alpha) and ior (1-3), integrated once with a fixed set of directions.
float glass_albedo(float cos_v, float alpha, float ior, bool front) {
    constexpr int kSize = 24, kIors = 12, kDirections = 256;
    constexpr float kMinIor = 1.0f, kMaxIor = 3.0f;
    static const std::vector<float> table = [] {
        std::vector<float> t(static_cast<std::size_t>(2 * kIors * kSize * kSize));
        const glm::vec3 n(0.0f, 0.0f, 1.0f);
        for (int side = 0; side < 2; ++side) {
            for (int k = 0; k < kIors; ++k) {
                const float index = kMinIor + (kMaxIor - kMinIor) * static_cast<float>(k) / (kIors - 1);
                const float eta = side == 0 ? 1.0f / index : index;
                for (int j = 0; j < kSize; ++j) {
                    const float r = (static_cast<float>(j) + 0.5f) / kSize;
                    const float a = std::max(r * r, kMinAlpha);
                    for (int i = 0; i < kSize; ++i) {
                        const float nv = (static_cast<float>(i) + 0.5f) / kSize;
                        const glm::vec3 wo(std::sqrt(1.0f - nv * nv), 0.0f, nv);
                        double sum = 0.0;
                        for (int d = 0; d < kDirections; ++d) {
                            const float u1 = (static_cast<float>(d) + 0.5f) / kDirections;
                            const float u2 = static_cast<float>(reverse_bits(static_cast<std::uint32_t>(d))) * (1.0f / 4294967296.0f);
                            const glm::vec3 m = sample_ggx(n, a, u2, u1);
                            const float cos_o = glm::dot(wo, m);
                            if (cos_o <= 0.0f) continue;
                            const float f = fresnel_dielectric(cos_o, eta);
                            const float scale = smith_g1(nv, a) * cos_o / (nv * std::max(m.z, 1e-6f));
                            const glm::vec3 reflected = 2.0f * cos_o * m - wo;
                            if (reflected.z > 0.0f) sum += f * scale * smith_g1(reflected.z, a);
                            const float k2 = 1.0f - eta * eta * (1.0f - cos_o * cos_o);
                            if (k2 > 0.0f) {
                                const glm::vec3 refracted = glm::normalize(-eta * wo + (eta * cos_o - std::sqrt(k2)) * m);
                                if (refracted.z < 0.0f) sum += (1.0f - f) * scale * smith_g1(refracted.z, a);
                            }
                        }
                        t[static_cast<std::size_t>(((side * kIors + k) * kSize + j) * kSize + i)] = static_cast<float>(sum / kDirections);
                    }
                }
            }
        }
        return t;
    }();
    const float x = std::clamp(cos_v * kSize - 0.5f, 0.0f, kSize - 1.0f), y = std::clamp(std::sqrt(alpha) * kSize - 0.5f, 0.0f, kSize - 1.0f);
    const float z = std::clamp((ior - kMinIor) / (kMaxIor - kMinIor) * (kIors - 1), 0.0f, kIors - 1.0f);
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y), z0 = static_cast<int>(z);
    const int x1 = std::min(x0 + 1, kSize - 1), y1 = std::min(y0 + 1, kSize - 1), z1 = std::min(z0 + 1, kIors - 1);
    const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0), fz = z - static_cast<float>(z0);
    const int side = front ? 0 : 1;
    const auto at = [&](int i, int j, int k) { return table[static_cast<std::size_t>(((side * kIors + k) * kSize + j) * kSize + i)]; };
    const auto plane = [&](int k) {
        return (at(x0, y0, k) * (1.0f - fx) + at(x1, y0, k) * fx) * (1.0f - fy) + (at(x0, y1, k) * (1.0f - fx) + at(x1, y1, k) * fx) * fy;
    };
    return std::max(plane(z0) * (1.0f - fz) + plane(z1) * fz, 0.05f);
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

const std::array<float, 256>& srgb_table() {
    static const std::array<float, 256> table = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) t[static_cast<std::size_t>(i)] = srgb_to_linear(static_cast<float>(i) / 255.0f);
        return t;
    }();
    return table;
}

// Bilinear lookup in an sRGB image, returning linear color. glTF convention: v = 0 is the top row.
// Bilinear lookup of a picture: colors decoded from sRGB, or with `data` the bytes as they are (0..1),
// for maps that hold numbers rather than colors.
// A texel index wrapped into 0..size-1: 0 repeats, 1 clamps to the edge, 2 mirrors every other repeat.
inline long wrap_texel(long p, long size, int wrap) {
    if (wrap == 1) return std::clamp(p, 0L, size - 1);
    if (wrap == 2) {
        const long m = ((p % (2 * size)) + 2 * size) % (2 * size);
        return m < size ? m : 2 * size - 1 - m;
    }
    return ((p % size) + size) % size;
}

glm::vec4 sample_picture(const Image& image, glm::vec2 uv, int clamp, bool data) {
    const auto& table = srgb_table();
    const float x = uv.x * static_cast<float>(image.width) - 0.5f;
    const float y = uv.y * static_cast<float>(image.height) - 0.5f;
    if (!std::isfinite(x) || !std::isfinite(y)) return glm::vec4(0.0f);
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    const auto texel = [&](long px, long py) {
        px = wrap_texel(px, image.width, clamp);
        py = wrap_texel(py, image.height, clamp);
        const std::uint8_t* p = &image.rgba[(static_cast<std::size_t>(py) * static_cast<std::size_t>(image.width) +
                                             static_cast<std::size_t>(px)) * 4];
        if (data) return glm::vec4(p[0], p[1], p[2], p[3]) * (1.0f / 255.0f);
        return glm::vec4(table[p[0]], table[p[1]], table[p[2]], static_cast<float>(p[3]) * (1.0f / 255.0f));
    };
    const long x0 = static_cast<long>(std::clamp(fx, -1e9f, 1e9f)), y0 = static_cast<long>(std::clamp(fy, -1e9f, 1e9f));
    return glm::mix(glm::mix(texel(x0, y0), texel(x0 + 1, y0), tx), glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), tx), ty);
}

inline std::uint32_t mix32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

inline std::uint32_t bits_of(float f) {
    std::uint32_t b;
    std::memcpy(&b, &f, sizeof b);
    return b;
}

// A number for each ray, to decide by chance which see-through (blend) surfaces it meets: rays from
// different paths and samples start or point differently, so their choices are independent.
inline std::uint32_t ray_seed(const glm::vec3& origin, const glm::vec3& direction) {
    std::uint32_t h = mix32(bits_of(direction.z));
    for (float f : {direction.y, direction.x, origin.z, origin.y, origin.x}) h = mix32(h ^ bits_of(f));
    return h;
}

// The average brightness of a color picture (linear), for weighing glowing surfaces as lights.
float mean_luminance(const Image& image) {
    const auto& table = srgb_table();
    double sum = 0.0;
    const std::size_t n = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t* p = &image.rgba[4 * i];
        sum += 0.2126 * table[p[0]] + 0.7152 * table[p[1]] + 0.0722 * table[p[2]];
    }
    return n > 0 ? static_cast<float>(sum / static_cast<double>(n)) : 0.0f;
}

glm::vec3 sample_image(const Image& image, glm::vec2 uv, int clamp) {
    const auto& table = srgb_table();
    const float x = uv.x * static_cast<float>(image.width) - 0.5f;
    const float y = uv.y * static_cast<float>(image.height) - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    const auto texel = [&](long px, long py) {
        px = wrap_texel(px, image.width, clamp);
        py = wrap_texel(py, image.height, clamp);
        const std::uint8_t* p = &image.rgba[(static_cast<std::size_t>(py) * static_cast<std::size_t>(image.width) +
                                             static_cast<std::size_t>(px)) * 4];
        return glm::vec3(table[p[0]], table[p[1]], table[p[2]]);
    };
    const long x0 = static_cast<long>(fx), y0 = static_cast<long>(fy);
    return glm::mix(glm::mix(texel(x0, y0), texel(x0 + 1, y0), tx), glm::mix(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), tx), ty);
}

// A shading normal tilted so far (by a normal map) that mirror reflections would point into the
// surface is turned back just enough that they graze it instead, as Cycles does
// (ensure_valid_specular_reflection): no black rims where bumps face away from the viewer.
glm::vec3 valid_reflection(const glm::vec3& ng, const glm::vec3& wo, const glm::vec3& n) {
    const glm::vec3 r = 2.0f * glm::dot(n, wo) * n - wo;
    const float iz = glm::dot(wo, ng);
    const float threshold = std::min(0.9f * iz, 0.01f);
    if (glm::dot(ng, r) >= threshold) return n;
    glm::vec3 x = n - glm::dot(n, ng) * ng;
    const float lx = glm::length(x);
    if (!(lx > 1e-9f)) return n;
    x /= lx;
    const float ix = glm::dot(wo, x);
    const float a = ix * ix + iz * iz;
    const float b = 2.0f * (a + iz * threshold);
    const float c = (threshold + iz) * (threshold + iz);
    const float root = std::sqrt(std::max(b * b - 4.0f * a * c, 0.0f));
    const float nz2 = ix < 0.0f ? 0.25f * (b + root) / a : 0.25f * (b - root) / a;
    if (!(a > 0.0f) || !std::isfinite(nz2)) return n;
    const float nx = std::sqrt(std::max(1.0f - nz2, 0.0f)), nz = std::sqrt(std::max(nz2, 0.0f));
    return glm::normalize(nx * x + nz * ng);
}

// ---- the scene, prepared for tracing ----

struct SurfaceObject {
    const Object* object = nullptr;
    const Mesh* mesh = nullptr;
    glm::mat3 normal_matrix{1.0f};
    glm::mat3 linear{1.0f};  // the world matrix without its translation
    glm::vec3 scale{1.0f};  // the object's own scale: patterns and images are laid out in its sized frame
    glm::vec3 offset{0.0f};  // the world matrix's translation
    enum class Look { Plain, Pattern, Image, Graph } look = Look::Plain;
    const MaterialGraph* graph = nullptr;  // a node material
    bool swap_xy = false;
    Pattern pattern = Pattern::None;  // as shown on its shape (ops::shown_pattern)
    const std::vector<glm::vec3>* piece_sizes = nullptr;  // timber on several pieces: the size of each vertex's
    int single_turn = 0;  // timber on one piece
    // How the pattern is turned on a triangle (ops::pattern_uv).
    int turn(std::uint32_t triangle) const {
        if (pattern != Pattern::Timber) return swap_xy ? 1 : 0;
        if (piece_sizes == nullptr) return single_turn;
        return ops::timber_turn((*piece_sizes)[mesh->indices[3 * static_cast<std::size_t>(triangle)]] * scale);
    }
    ImageMapping mapping = ImageMapping::Tile;
    int wrap = 0;  // see wrap_texel
    Bounds sized_bounds;
    bool textured = false;   // an image or a map is laid on it: texture coordinates are needed
    float aspect = 1.0f;     // height / width of the first picture, for tile and fit
    const std::vector<glm::vec4>* tangents = nullptr;  // MikkTSpace frames per corner, for a normal map on UVs
    std::uint8_t second = 0;  // the material's maps that read the mesh's second set of uvs (Material::MapBit)
    glm::vec3 emission{0.0f};  // radiance, already times its strength
    float emission_mean = 1.0f;  // the emission map's average, for weighing it as a light
    bool see_through = false;    // has cut-out or see-through parts: rays test its alpha
    std::uint32_t slice = ops::kEverySlice;  // a moving thing's copy for one slice of the shutter time
};

// The glowing triangles a ray of one time slice can find: every still one and those of its slice.
struct EmitterTable {
    std::vector<std::uint32_t> emitters;  // into Tracer::emitters_
    std::vector<float> cdf;
    float total = 0.0f;
};

bool same_mesh(const std::shared_ptr<const Mesh>& a, const std::shared_ptr<const Mesh>& b) {
    if (a == b) return true;
    if (!a || !b || a->positions.size() != b->positions.size() || a->indices != b->indices) return false;
    return a->positions == b->positions;
}

// An open shade around a point lamp, as found by Tracer::add_shade: the space inside it, round about an axis through
// the lamp, from `low` to `high` along it. The bulb lights the inside from so close that a ray from the room, which
// seldom finds its way in, would bring back far too much light: blotches on every wall. What bounces out of the shade
// is a lamp of its own in each opening instead, and rays from the room take no light from the bulb in there.
struct Shade {
    static constexpr int kRadii = 8;
    glm::vec3 center, axis;
    float low = 0.0f, high = 0.0f;
    std::array<float, kRadii> radii{};  // of the inside, evenly spaced from `low` to `high`

    float radius(float height) const {
        const float at = std::clamp((height - low) / std::max(high - low, 1e-6f), 0.0f, 1.0f) * static_cast<float>(kRadii - 1);
        const int k = std::min(static_cast<int>(at), kRadii - 2);
        return glm::mix(radii[static_cast<std::size_t>(k)], radii[static_cast<std::size_t>(k) + 1], at - static_cast<float>(k));
    }
    bool holds(const glm::vec3& point) const {
        const glm::vec3 d = point - center;
        const float height = glm::dot(d, axis);
        if (height < low || height > high) return false;
        const float r = radius(height) * 1.005f + 0.0015f;  // with the inner surface, without the outer
        const glm::vec3 across = d - axis * height;
        return glm::dot(across, across) < r * r;
    }
};

struct Lamp {
    glm::vec3 position;
    glm::vec3 axis;       // spot direction
    glm::vec3 intensity;  // radiant intensity, in this renderer's units
    bool spot = false;
    float cos_outer = -2.0f, cos_inner = -1.0f;
    int shade = -1;       // the shade around it, or -1
};

// A glowing rectangle shining from one side (Blender's area light). It is not a solid: rays pass
// through it, and the camera does not see it, as with the other lamps.
struct AreaLamp {
    glm::vec3 center;
    glm::vec3 half_x, half_y;  // from the center to the middle of the sides
    glm::vec3 normal;          // the side it shines from
    float area = 1.0f;
    glm::vec3 radiance;        // in this renderer's units
    bool opening = false;      // the light that bounces out of a lamp shade: only for rays from the room
};

// An area lamp as seen from one point, for choosing points on it by the solid angle they cover
// (Urena, Fajardo and King 2013, "An area-preserving parametrization for spherical rectangles"):
// every sample then brings about the same light, so a large softbox close to a wall is not
// noisy. Far or tiny lamps, whose solid angle a float cannot hold well, are sampled by area.
struct LampView {
    bool by_angle = false;
    float solid_angle = 0.0f;
    glm::vec3 origin, x, y, z;
    float x0, x1, y0, y1, z0, b0, b1, k;
};

LampView view_lamp(const AreaLamp& a, const glm::vec3& from) {
    LampView v;
    const float width = 2.0f * glm::length(a.half_x), height = 2.0f * glm::length(a.half_y);
    if (!(width > 0.0f && height > 0.0f)) return v;
    v.origin = from;
    v.x = a.half_x / (0.5f * width);
    v.y = a.half_y - v.x * glm::dot(a.half_y, v.x);
    if (glm::dot(v.y, v.y) <= 1e-12f) return v;
    v.y = glm::normalize(v.y);
    v.z = glm::cross(v.x, v.y);
    const glm::vec3 d = a.center - a.half_x - a.half_y - from;  // to a corner
    v.z0 = glm::dot(d, v.z);
    if (v.z0 > 0.0f) {
        v.z = -v.z;
        v.z0 = -v.z0;
    }
    if (v.z0 > -1e-5f) return v;  // in the lamp's plane
    v.x0 = glm::dot(d, v.x);
    v.y0 = glm::dot(d, v.y);
    v.x1 = v.x0 + width;
    v.y1 = v.y0 + height;
    const glm::vec3 v00(v.x0, v.y0, v.z0), v01(v.x0, v.y1, v.z0), v10(v.x1, v.y0, v.z0), v11(v.x1, v.y1, v.z0);
    const glm::vec3 n0 = glm::normalize(glm::cross(v00, v10)), n1 = glm::normalize(glm::cross(v10, v11));
    const glm::vec3 n2 = glm::normalize(glm::cross(v11, v01)), n3 = glm::normalize(glm::cross(v01, v00));
    const auto angle = [](const glm::vec3& p, const glm::vec3& q) { return std::acos(std::clamp(-glm::dot(p, q), -1.0f, 1.0f)); };
    const float g0 = angle(n0, n1), g1 = angle(n1, n2), g2 = angle(n2, n3), g3 = angle(n3, n0);
    v.b0 = n0.z;
    v.b1 = n2.z;
    v.k = 2.0f * kPi - g2 - g3;
    v.solid_angle = g0 + g1 - v.k;
    v.by_angle = v.solid_angle > 1e-3f && std::isfinite(v.solid_angle);
    return v;
}

// A point on the lamp, every solid angle as likely as any other (needs v.by_angle).
glm::vec3 sample_lamp_view(const LampView& v, float u1, float u2) {
    const float au = u1 * v.solid_angle + v.k;
    const float fu = (std::cos(au) * v.b0 - v.b1) / std::sin(au);
    float cu = (fu > 0.0f ? 1.0f : -1.0f) / std::sqrt(fu * fu + v.b0 * v.b0);
    cu = std::clamp(cu, -0.99999f, 0.99999f);
    const float xu = std::clamp(-(cu * v.z0) / std::sqrt(1.0f - cu * cu), v.x0, v.x1);
    const float d = std::sqrt(xu * xu + v.z0 * v.z0);
    const float h0 = v.y0 / std::sqrt(d * d + v.y0 * v.y0), h1 = v.y1 / std::sqrt(d * d + v.y1 * v.y1);
    const float hv = h0 + u2 * (h1 - h0), hv2 = hv * hv;
    const float yv = hv2 < 1.0f - 1e-6f ? std::clamp(hv * d / std::sqrt(1.0f - hv2), v.y0, v.y1) : v.y1;
    return v.origin + v.x * xu + v.y * yv + v.z * v.z0;
}

// The inside of a volume object (smoke, a cloud, murky water), prepared for tracing.
struct VolumeObject {
    glm::mat4 to_sized{1.0f};            // world -> the object's sized frame (meters along its own axes)
    glm::vec3 center{0.0f}, half{1.0f};  // of its sized bounds: with noise it thins toward the sides
    float density = 0.0f;                // per meter, at its thickest
    glm::vec3 albedo{1.0f};              // the share of the light it scatters
    float g = 0.0f;                      // Henyey-Greenstein anisotropy
    float noise = 0.0f, noise_size = 1.0f;
    glm::vec3 emission{0.0f};            // radiance added per meter, at full density
    bool flipped = false;                // a mirroring placement turns its triangles inside out
    std::uint32_t slice = ops::kEverySlice;  // a moving one's copy for one slice of the shutter time
};

// A stretch of a ray inside one medium: the fog (-1) or a volume (its index).
struct Span {
    float t0, t1;
    int medium;
};

struct Surface {
    glm::vec3 position;
    glm::vec3 geometric_normal;  // facing the incoming ray
    glm::vec3 normal;            // shading normal, same side
    bool front = true;           // the ray arrived from the outside (the side the triangle faces)
    glm::vec3 albedo;
    float alpha;                 // GGX roughness squared
    float metallic;
    float transmission;
    float ior;
    glm::vec3 emission;
    std::uint32_t instance;  // the object, as an index into the tracer's objects
    std::uint32_t triangle;  // in its mesh
    bool medium = false;     // a point in the fog or a volume, which scatters light by its phase function
    float phase_g = 0.0f;    // there: the Henyey-Greenstein anisotropy (0 even, > 0 forward)
    float subsurface = 0.0f;         // share of the diffuse light that walks inside first
    float subsurface_radius = 0.05f;
    float diffuse_scale = 1.0f;      // 0: only the glossy layer on top (the rest goes inside)
    bool lambert = false;            // a plain matte surface of albedo 1: where walked light comes out
    // Where shadow rays start: the hit lifted toward the round surface the smooth normals describe
    // (Hanika 2021), so a smooth-shaded ball or cylinder made of flat triangles does not show their
    // facets as a jagged edge where light turns to shadow.
    glm::vec3 lifted{0.0f};
    bool has_lifted = false;
};

// The Henyey-Greenstein phase function (also its pdf), per steradian: light turned by an angle whose
// cosine is `cos_theta` (1: straight on). g = 0 scatters evenly, g > 0 mostly forward.
inline float henyey_greenstein(float cos_theta, float g) {
    const float d = 1.0f + g * g - 2.0f * g * cos_theta;
    return (1.0f - g * g) / (4.0f * kPi * d * std::sqrt(std::max(d, 1e-12f)));
}

// Light arriving from `wi` counts at this point: in front of a surface, anywhere in fog. On a
// smooth-shaded surface "in front" follows the smooth normal, so the lit side of a ball made of
// flat triangles ends in a smooth line, not along the facets (its shadow rays start from the
// lifted point, which clears the neighboring facets).
inline bool faces(const Surface& s, const glm::vec3& wi) {
    return s.medium || glm::dot(wi, s.geometric_normal) > 0.0f || (s.has_lifted && glm::dot(wi, s.normal) > 0.0f);
}

// The cosine factor of light arriving from `wi` (none in fog).
inline float cosine(const Surface& s, const glm::vec3& wi) {
    return s.medium ? 1.0f : glm::dot(s.normal, wi);
}

// What the denoiser is told about the first surface that is not a mirror or glass.
struct Feature {
    glm::vec3 albedo{0.0f};
    glm::vec3 normal{0.0f};
    float depth = 0.0f;
    bool set = false;
    // Glass reflected the path before the surface was found. Glass picks reflection or refraction
    // at random, so such samples would mix two different surfaces into a pixel's features in
    // random shares, and the denoiser would take the noise for edges: they count only where no
    // sample of the pixel went through.
    bool reflected = false;
};

class Tracer {
public:
    // `slices`: with motion blur, the scene at each slice of the shutter time (the same objects in
    // the same order). What moves between them is placed once per slice; the rest once, from `scene`.
    Tracer(const Scene& scene, const RenderSettings& settings, const std::vector<Scene>& slices = {}) : environment_(scene.environment()) {
        const std::vector<glm::mat4> world = scene.world_matrices();
        std::vector<std::vector<glm::mat4>> slice_world;
        for (const Scene& s : slices) slice_world.push_back(s.world_matrices());
        std::vector<ops::Instance> instances;
        for (std::size_t i = 0; i < scene.objects().size(); ++i) {
            const Object& o = scene.objects()[i];
            if (o.type == ObjectType::Light && o.visible) add_lamp(o, world[i]);
            const std::shared_ptr<const Mesh>& mesh = o.shown_mesh();
            if (o.type != ObjectType::Mesh || !o.visible || !mesh || mesh->indices.size() < 3) continue;
            triangles_ += mesh->indices.size() / 3;
            bool moving = false;
            for (std::size_t j = 0; j < slices.size() && !moving; ++j) {
                const Object& then = slices[j].objects()[i];
                moving = slice_world[j][i] != world[i] || !same_mesh(then.shown_mesh(), mesh) || !then.visible;
            }
            if (!moving) {
                add_object(o, world[i], ops::kEverySlice, instances);
                continue;
            }
            ++moving_;
            for (std::size_t j = 0; j < slices.size(); ++j) {
                const Object& then = slices[j].objects()[i];
                const std::shared_ptr<const Mesh>& shape = then.shown_mesh();
                if (!then.visible || !shape || shape->indices.size() < 3) continue;
                add_object(then, slice_world[j][i], static_cast<std::uint32_t>(j), instances);
            }
        }
        build(scene, settings, std::move(instances), std::max<std::size_t>(slices.size(), 1));
    }

    std::size_t moving() const { return moving_; }

private:
    // A volume's inside goes with the media; its surface is drawn only when it is glass.
    void add_object(const Object& o, const glm::mat4& placement, std::uint32_t slice, std::vector<ops::Instance>& instances) {
        if (o.material.is_volume()) add_volume(o, placement, slice);
        if (!o.material.volume_only()) add_surface(o, placement, slice, instances);
    }

    void add_volume(const Object& o, const glm::mat4& placement, std::uint32_t slice) {
        const glm::mat3 linear(placement);
        if (!(std::abs(glm::determinant(linear)) > 1e-12f)) return;  // flat: holds nothing
        const std::shared_ptr<const Mesh>& mesh = o.shown_mesh();
        const Material& m = o.material;
        VolumeObject v;
        glm::mat4 sized(1.0f);
        for (int k = 0; k < 3; ++k) sized[k][k] = o.transform.scale[k];
        v.to_sized = sized * glm::inverse(placement);
        const Bounds b = mesh->bounds();
        v.center = b.center() * o.transform.scale;
        v.half = glm::max(0.5f * b.size() * glm::abs(o.transform.scale), glm::vec3(1e-6f));
        v.density = m.volume_density;
        v.albedo = glm::clamp(m.base_color, 0.0f, 1.0f);
        v.g = std::clamp(m.volume_anisotropy, -0.95f, 0.95f);
        v.noise = std::clamp(m.volume_noise, 0.0f, 1.0f);
        v.noise_size = std::max(m.volume_noise_size, 0.01f);
        if (m.emits()) v.emission = m.emission * m.emission_strength;
        v.flipped = glm::determinant(linear) < 0.0f;
        v.slice = slice;
        volumes_.push_back(v);
        volume_triangles_.push_back(static_cast<std::uint32_t>(mesh->indices.size() / 3));
        volume_instances_.push_back({mesh, placement, slice});
    }

    void add_surface(const Object& o, const glm::mat4& placement, std::uint32_t slice, std::vector<ops::Instance>& instances) {
        const std::shared_ptr<const Mesh>& mesh = o.shown_mesh();
        {
            SurfaceObject s;
            s.slice = slice;
            s.object = &o;
            s.mesh = mesh.get();
            s.normal_matrix = glm::transpose(glm::inverse(glm::mat3(placement)));
            s.linear = glm::mat3(placement);
            s.offset = glm::vec3(placement[3]);
            s.scale = o.transform.scale;
            const Bounds local = mesh->bounds();
            s.sized_bounds.expand(local.min * s.scale);
            s.sized_bounds.expand(local.max * s.scale);
            const Material& m = o.material;
            if (m.image || m.has_maps()) {
                s.textured = true;
                s.mapping = m.image_mapping == ImageMapping::UV && mesh->uvs.size() != mesh->positions.size() ? ImageMapping::Fit : m.image_mapping;
                s.wrap = s.mapping == ImageMapping::Fit ? 1 : s.mapping == ImageMapping::UV ? static_cast<int>(m.image_wrap) : 0;
                const Image* first = m.first_picture();
                s.aspect = static_cast<float>(first->height) / static_cast<float>(std::max(first->width, 1));
                if (s.mapping == ImageMapping::UV && mesh->uvs2.size() == mesh->positions.size()) s.second = m.second_uv_maps;
                if (m.normal_map && s.mapping == ImageMapping::UV && (s.second & Material::kNormalMap) == 0) {
                    auto it = tangents_.find(mesh.get());
                    if (it == tangents_.end()) it = tangents_.emplace(mesh.get(), ops::shared_mikk_tangents(*mesh)).first;
                    if (it->second->size() == mesh->indices.size()) s.tangents = it->second.get();
                }
                if (m.emission_map && m.emission_map->width > 0) {
                    auto it = emission_means_.find(m.emission_map.get());
                    if (it == emission_means_.end()) it = emission_means_.emplace(m.emission_map.get(), mean_luminance(*m.emission_map)).first;
                    s.emission_mean = it->second;
                }
            }
            if (m.alpha_mode != AlphaMode::Opaque) {
                bool picture = false;
                if (m.image && m.image->width > 0 && s.textured) {
                    auto it = transparent_.find(m.image.get());
                    if (it == transparent_.end()) it = transparent_.emplace(m.image.get(), m.image->has_transparency()).first;
                    picture = it->second;
                }
                s.see_through = m.alpha_mode == AlphaMode::Mask ? picture || m.opacity < m.alpha_cutoff : picture || m.opacity < 1.0f;
                see_through_ = see_through_ || s.see_through;
            }
            if (m.graph) {
                s.look = SurfaceObject::Look::Graph;
                s.graph = m.graph.get();
                s.swap_xy = ops::graph_swap_xy(*m.graph, local.size() * glm::abs(s.scale));
                if (m.graph->alpha >= 0 && m.alpha_mode != AlphaMode::Opaque && !s.see_through) {
                    s.see_through = true;
                    see_through_ = true;
                }
                if (m.graph->emission >= 0 && m.emits()) s.emission_mean = graph_emission_mean(s, *mesh);
            } else if (m.image) {
                s.look = SurfaceObject::Look::Image;
            } else if (m.pattern != Pattern::None) {
                s.look = SurfaceObject::Look::Pattern;
                s.pattern = m.pattern;
                if (m.pattern == Pattern::Timber) {
                    auto it = parts_.find(mesh.get());
                    if (it == parts_.end()) it = parts_.emplace(mesh.get(), ops::mesh_parts(*mesh)).first;
                    s.pattern = ops::shown_pattern(m.pattern, it->second, s.scale);
                    if (!it->second.of_vertex.empty()) s.piece_sizes = &it->second.of_vertex;
                    s.single_turn = ops::timber_turn(local.size() * s.scale);
                }
                const glm::vec3 extent = local.size() * glm::abs(s.scale);
                s.swap_xy = s.pattern == Pattern::Wood && extent.x > extent.y;
            }
            if (o.material.emits()) s.emission = o.material.emission * o.material.emission_strength;
            // See-through (blend) surfaces dim shadows by exactly their share, as glass does.
            has_glass_ = has_glass_ || o.material.transmission > 0.0f || (s.see_through && o.material.alpha_mode == AlphaMode::Blend);
            objects_.push_back(s);
            instances.push_back({mesh, placement, slice});
        }
    }

    void build(const Scene& scene, const RenderSettings& settings, std::vector<ops::Instance> instances, std::size_t slice_count) {
        if (has_glass_) {
            // Shadow rays test the opaque surfaces first, any hit at all being enough, and only then
            // step through the glass: much cheaper than finding every surface in turn.
            std::vector<ops::Instance> opaque, glass;
            for (std::size_t i = 0; i < objects_.size(); ++i) {
                const Material& m = objects_[i].object->material;
                if (m.transmission > 0.0f || (objects_[i].see_through && m.alpha_mode == AlphaMode::Blend)) {
                    glass.push_back(instances[i]);
                    glass_object_.push_back(static_cast<std::uint32_t>(i));
                } else {
                    opaque.push_back(instances[i]);
                    opaque_object_.push_back(static_cast<std::uint32_t>(i));
                }
            }
            if (!opaque.empty()) opaque_bvh_ = std::make_unique<ops::InstancedBvh>(std::move(opaque));
            glass_bvh_ = std::make_unique<ops::InstancedBvh>(std::move(glass));
        }
        bvh_ = std::make_unique<ops::InstancedBvh>(std::move(instances));

        // Fog fills the box around everything shown and every lamp.
        if (environment_.fog > 0.0f) {
            Bounds box = scene.world_bounds();
            for (const Lamp& l : lamps_) box.expand(l.position);
            for (const AreaLamp& a : area_lamps_) box.expand(a.center);
            if (!box.empty) {
                fog_ = environment_.fog;
                fog_albedo_ = glm::clamp(environment_.fog_color, 0.0f, 1.0f);
                fog_min_ = box.min;
                fog_max_ = box.max;
                fog_height_ = std::max(environment_.fog_height, 0.0f);
                fog_g_ = std::clamp(environment_.fog_anisotropy, -0.95f, 0.95f);
            }
        }
        if (!volume_instances_.empty()) volume_bvh_ = std::make_unique<ops::InstancedBvh>(std::move(volume_instances_));
        has_media_ = fog_ > 0.0f || volume_bvh_ != nullptr;

        // Glowing triangles are lights too: pick one in proportion to the light it gives off.
        emitter_first_.assign(objects_.size(), -1);
        tables_.assign(slice_count, EmitterTable{});
        for (std::uint32_t i = 0; i < objects_.size(); ++i) {
            if (objects_[i].emission == glm::vec3(0.0f)) continue;
            const auto count = static_cast<std::uint32_t>(objects_[i].mesh->indices.size() / 3);
            emitter_first_[i] = static_cast<int>(emitter_slot_.size());
            for (std::uint32_t t = 0; t < count; ++t) {
                const std::array<glm::vec3, 3> c = bvh_->corners(i, t);
                const float area = 0.5f * glm::length(glm::cross(c[1] - c[0], c[2] - c[0]));
                const float power = luminance(objects_[i].emission) * objects_[i].emission_mean * area;
                if (!(power > 0.0f)) {
                    emitter_slot_.push_back(-1);
                    continue;
                }
                emitter_slot_.push_back(static_cast<int>(emitters_.size()));
                for (std::size_t k = 0; k < tables_.size(); ++k) {
                    if (objects_[i].slice != ops::kEverySlice && objects_[i].slice != k) continue;
                    EmitterTable& table = tables_[k];
                    table.emitters.push_back(static_cast<std::uint32_t>(emitters_.size()));
                    table.total += power;
                    table.cdf.push_back(table.total);
                }
                emitters_.push_back({i, t, area, power, c});
            }
        }

        for (Lamp& lamp : lamps_) add_shade(lamp);

        max_bounces_ = std::clamp(settings.max_bounces, 0, 32);
        clamp_ = std::max(settings.clamp, 0.0f);
        if (environment_.sun_strength > 0.0f && glm::length(environment_.sun_direction) > 0.0f) {
            sun_direction_ = glm::normalize(environment_.sun_direction);
            sun_irradiance_ = environment_.sun_color * (environment_.sun_strength * kLightScale);
        }
        background_ = environment_.background;
        panorama_ = sky_panorama(environment_, 1024);
        if (panorama_ && environment_.sky == SkyMode::Image) sky_rotation_ = glm::radians(environment_.sky_rotation);
        if (panorama_ && environment_.ambient > 0.0f) build_sky_sampling();
    }

public:
    std::size_t triangles() const { return triangles_; }

    // Why the GPU cannot render this scene yet ("" when it can): what trace.comp does not do.
    std::string gpu_blocker() const {
        // What moves is stored once for every moment of the shutter time.
        std::size_t copies = 0;
        for (const SurfaceObject& so : objects_) copies += so.slice != ops::kEverySlice ? so.mesh->indices.size() / 3 : 0;
        if (copies > kMaxMovingTriangles) {
            return "moving meshes this detailed (" + std::to_string(copies / 1000000) + " million triangles over the " + std::to_string(tables_.size()) + " moments of the motion blur)";
        }
        if (volume_crossings() > kMaxCrossings) return "volumes this folded (a ray crosses their surfaces more than " + std::to_string(kMaxCrossings) + " times)";
        for (const SurfaceObject& so : objects_) {
            const std::string on = " (on '" + so.object->name + "')";
            if (so.mesh->normals.size() != so.mesh->positions.size()) return "meshes without normals" + on;
        }
        return "";
    }

    // How often a ray crosses the volumes' surfaces, with room to spare: the most of many trial rays,
    // through all of them and through each. The card keeps a list this long for every ray.
    static constexpr std::uint32_t kMaxCrossings = 63;
    static constexpr std::size_t kMaxMovingTriangles = 8'000'000;  // several GB while the scene is made ready
    std::uint32_t volume_crossings() const {
        if (!volume_bvh_) return 0;
        Random random(0x5eedull);
        std::size_t most = 2;
        const auto shoot = [&](const Bounds& box, int rays, std::uint32_t slice) {
            const auto point = [&] {
                const float x = random.uniform(), y = random.uniform(), z = random.uniform();
                return box.min + glm::vec3(x, y, z) * box.size();
            };
            for (int k = 0; k < rays; ++k) {
                const glm::vec3 a = point(), b = point();
                if (!(glm::length(b - a) > 0.0f)) continue;
                const glm::vec3 direction = glm::normalize(b - a), origin = a - direction * (2.0f * glm::length(box.size()));
                std::vector<Crossing> crossings;
                const CrossingContext context{this, &crossings, origin, direction};
                const ops::InstanceFilter record{record_crossing, &context};
                ops::InstanceHit hit;
                (void)volume_bvh_->intersect({origin, direction, kInfinity}, hit, slice, &record);
                most = std::max(most, crossings.size());
            }
        };
        // With motion blur a ray sees one moment: what stands still, and what moves as it is then.
        const bool moving = std::any_of(volumes_.begin(), volumes_.end(), [](const VolumeObject& v) { return v.slice != ops::kEverySlice; });
        const std::size_t slices = moving ? tables_.size() : 1;
        std::vector<Bounds> all(slices);
        for (std::uint32_t i = 0; i < volumes_.size(); ++i) {
            Bounds one;
            for (std::uint32_t t = 0; t < volume_triangles_[i]; ++t) {
                for (const glm::vec3& c : volume_bvh_->corners(i, t)) one.expand(c);
            }
            if (one.empty) continue;
            const std::uint32_t slice = volumes_[i].slice;
            for (std::size_t k = 0; k < slices; ++k) {
                if (slice != ops::kEverySlice && slice != k) continue;
                all[k].expand(one.min);
                all[k].expand(one.max);
            }
            if (i < 64) shoot(one, 256, slice != ops::kEverySlice ? slice : moving ? 0u : ops::kEverySlice);
        }
        for (std::size_t k = 0; k < slices; ++k) {
            if (!all[k].empty) shoot(all[k], slices > 1 ? 1024 : 4096, moving ? static_cast<std::uint32_t>(k) : ops::kEverySlice);
        }
        return static_cast<std::uint32_t>(most + most / 4 + 2);
    }

    // The scene as trace.comp reads it (the camera is filled in by render()).
    detail::GpuScene gpu_scene() const {
        detail::GpuScene g;
        const auto bits = [](float f) {
            std::uint32_t u;
            std::memcpy(&u, &f, sizeof u);
            return u;
        };
        const auto rec = [&](const glm::vec3& v, float w) { return glm::uvec4(bits(v.x), bits(v.y), bits(v.z), bits(w)); };
        const auto rec_u = [&](const glm::vec3& v, std::uint32_t w) { return glm::uvec4(bits(v.x), bits(v.y), bits(v.z), w); };
        std::vector<std::uint32_t> first_triangle(objects_.size(), 0);
        for (std::uint32_t i = 0; i < objects_.size(); ++i) {
            const SurfaceObject& so = objects_[i];
            const Mesh& mesh = *so.mesh;
            const Material& m = so.object->material;
            first_triangle[i] = static_cast<std::uint32_t>(g.triangles.size());
            // A node material that reads more than the box projection, and pictures, get the corners as
            // the mesh has them: their places in the object's frame and their texture coordinates; for
            // the maps that need them the second set of those, and the normal map's tangents (world).
            const bool corners = so.textured || (so.look == SurfaceObject::Look::Graph && !ops::graph_tiles(*so.graph));
            const bool has_uvs = mesh.uvs.size() == mesh.positions.size();
            if (corners && g.data.empty()) g.data.emplace_back(0u);  // record 0 means none
            // The same thing at the moment before: its corners are there already, unless its tangents turned with it.
            const SurfaceObject* before = i > 0 ? &objects_[i - 1] : nullptr;
            const bool same_corners = corners && so.slice != ops::kEverySlice && before != nullptr && before->slice != ops::kEverySlice && before->mesh == so.mesh &&
                                      before->object->id == so.object->id && before->scale == so.scale && before->second == so.second && so.tangents == nullptr && before->tangents == nullptr;
            const auto count = static_cast<std::uint32_t>(mesh.indices.size() / 3);
            for (std::uint32_t t = 0; t < count; ++t) {
                detail::GpuTriangle tri;
                const std::array<glm::vec3, 3> c = bvh_->corners(i, t);
                for (int k = 0; k < 3; ++k) {
                    tri.corner[k] = c[static_cast<std::size_t>(k)];
                    tri.normal[k] = so.normal_matrix * mesh.normals[mesh.indices[3 * static_cast<std::size_t>(t) + static_cast<std::size_t>(k)]];
                }
                if (same_corners) {
                    tri.corners = g.triangles[first_triangle[i - 1] + t].corners;
                } else if (corners) {
                    tri.corners = static_cast<std::uint32_t>(g.data.size());
                    glm::vec3 v(0.0f);
                    for (int k = 0; k < 3; ++k) {
                        const std::uint32_t index = mesh.indices[3 * static_cast<std::size_t>(t) + static_cast<std::size_t>(k)];
                        const glm::vec2 uv = has_uvs ? mesh.uvs[index] : glm::vec2(0.0f);
                        g.data.push_back(rec(mesh.positions[index] * so.scale, uv.x));
                        v[k] = uv.y;
                    }
                    g.data.push_back(rec(v, static_cast<float>(so.turn(t))));
                    const std::size_t first = 3 * static_cast<std::size_t>(t);
                    if (so.second != 0) {
                        const glm::vec2 a = mesh.uvs2[mesh.indices[first]], b = mesh.uvs2[mesh.indices[first + 1]], c2 = mesh.uvs2[mesh.indices[first + 2]];
                        g.data.push_back(rec(glm::vec3(a, b.x), b.y));
                        g.data.push_back(rec(glm::vec3(c2, 0.0f), 0.0f));
                    }
                    if (so.tangents != nullptr) {
                        for (std::size_t k = 0; k < 3; ++k) {
                            const glm::vec4& tangent = (*so.tangents)[first + k];
                            g.data.push_back(rec(so.linear * glm::vec3(tangent), tangent.w));
                        }
                    }
                }
                if (!corners && so.pattern == Pattern::Timber) tri.corners = static_cast<std::uint32_t>(so.turn(t));  // no record needed for that alone
                tri.object = i;
                tri.moment = so.slice == ops::kEverySlice ? detail::kEveryMoment : so.slice;
                tri.glass = m.transmission > 0.0f || (so.see_through && m.alpha_mode == AlphaMode::Blend);
                tri.number = t;
                tri.emitter = emitter_first_[i] >= 0 ? emitter_slot_[static_cast<std::size_t>(emitter_first_[i]) + t] : -1;
                g.triangles.push_back(tri);
            }
        }
        // The node materials' programs, once each: two records a step, then the color ramps' stops.
        struct Program {
            std::uint32_t steps, stops;
        };
        std::unordered_map<const MaterialGraph*, Program> programs;
        for (const SurfaceObject& so : objects_) {
            if (so.look != SurfaceObject::Look::Graph || programs.contains(so.graph)) continue;
            Program program{static_cast<std::uint32_t>(g.data.size()), 0u};
            for (const MaterialGraph::Step& s : so.graph->steps) {
                const auto pair = [](std::uint16_t low, std::uint16_t high) { return static_cast<std::uint32_t>(low) | static_cast<std::uint32_t>(high) << 16; };
                g.data.emplace_back(pair(s.op, s.out), pair(s.in[0], s.in[1]), pair(s.in[2], s.in[3]), pair(s.in[4], s.in[5]));
                if (s.op == static_cast<std::uint16_t>(ops::GraphOp::Constant)) {
                    g.data.push_back(rec(glm::vec3(s.value[0], s.value[1], s.value[2]), 0.0f));
                } else {
                    g.data.emplace_back(static_cast<std::uint32_t>(s.mode[0]), static_cast<std::uint32_t>(s.mode[1]), 0u, 0u);
                }
            }
            program.stops = static_cast<std::uint32_t>(g.data.size());
            for (const glm::vec4& stop : so.graph->data) g.data.push_back(rec(glm::vec3(stop), stop.w));
            programs.emplace(so.graph, program);
            g.graph_registers = std::max<std::uint32_t>(g.graph_registers, so.graph->registers);
        }
        // The pictures, once each, and what every textured object lays on (see trace.comp).
        std::unordered_map<const Image*, std::uint32_t> first_texel;
        std::vector<std::uint32_t> pictures(objects_.size(), 0u);
        for (std::size_t i = 0; i < objects_.size(); ++i) {
            const SurfaceObject& so = objects_[i];
            if (!so.textured) continue;
            g.pictures = true;
            const Material& m = so.object->material;
            const bool image = so.look == SurfaceObject::Look::Image || (so.look == SurfaceObject::Look::Graph && so.graph->base_color < 0);
            // A picture under a node material that has a color of its own still gives the alpha.
            const bool alpha_only = !image && so.see_through && so.look == SurfaceObject::Look::Graph && so.graph->alpha < 0;
            const Image* const maps[5] = {image || alpha_only ? m.image.get() : nullptr, m.normal_strength > 0.0f ? m.normal_map.get() : nullptr, m.roughness_map.get(),
                                          m.metallic_map.get(), so.emission != glm::vec3(0.0f) ? m.emission_map.get() : nullptr};
            pictures[i] = static_cast<std::uint32_t>(g.data.size());  // never 0: the corners come first
            const std::uint32_t flags = (so.second != 0 ? 1u : 0u) | (so.tangents != nullptr ? 2u : 0u) | (m.normal_map ? 4u : 0u) | (alpha_only ? 8u : 0u);
            g.data.emplace_back(static_cast<std::uint32_t>(so.mapping), static_cast<std::uint32_t>(so.wrap), static_cast<std::uint32_t>(so.second), flags);
            g.data.push_back(rec(glm::vec3(std::max(m.image_scale, 0.001f), so.aspect, m.normal_strength), 0.0f));
            g.data.push_back(rec(m.image_tint, 0.0f));
            g.data.push_back(rec(so.sized_bounds.min, 0.0f));
            g.data.push_back(rec(so.sized_bounds.max, 0.0f));
            for (const Image* map : maps) {
                if (map == nullptr || map->width <= 0 || map->height <= 0) {
                    g.data.emplace_back(0u);
                    continue;
                }
                const auto [it, added] = first_texel.emplace(map, static_cast<std::uint32_t>(g.texels.size()));
                if (added) {
                    const std::size_t count = static_cast<std::size_t>(map->width) * static_cast<std::size_t>(map->height);
                    g.texels.resize(g.texels.size() + count);
                    std::memcpy(g.texels.data() + it->second, map->rgba.data(), 4 * count);
                }
                g.data.emplace_back(it->second, static_cast<std::uint32_t>(map->width), static_cast<std::uint32_t>(map->height), 1u);
            }
        }
        detail::GpuParams& p = g.params;
        p.offsets0.x = static_cast<std::uint32_t>(g.data.size());
        for (std::size_t i = 0; i < objects_.size(); ++i) {
            const SurfaceObject& so = objects_[i];
            const Material& m = so.object->material;
            g.data.push_back(rec(m.base_color, std::clamp(m.roughness, 0.0f, 1.0f)));
            g.data.push_back(rec(so.emission, std::clamp(m.metallic, 0.0f, 1.0f)));
            // See-through surfaces: 1 cut out below the cutoff, 2 blend; their opacity is with the pattern.
            const std::uint32_t see_through = !so.see_through ? 0u : m.alpha_mode == AlphaMode::Mask ? 1u : 2u;
            g.data.emplace_back(bits(std::clamp(m.transmission, 0.0f, 1.0f)), bits(std::clamp(m.ior, 1.0f, 3.0f)), see_through, bits(m.alpha_cutoff));
            if (so.see_through) g.cutouts = std::max(g.cutouts, so.graph != nullptr && so.graph->alpha >= 0 ? 2u : 1u);
            // The pattern, and the frames it is laid out in (the CPU reads them from the mesh): world to
            // sized (local times scale), a world normal to the sized frame, and sized to world directions.
            const bool patterned = so.look == SurfaceObject::Look::Pattern;
            g.data.push_back(rec_u(m.pattern_color, patterned ? static_cast<std::uint32_t>(so.pattern) : so.graph != nullptr ? 255u : 0u));
            g.data.push_back(rec(glm::vec3(std::max(m.pattern_scale, 0.001f), m.bump, so.pattern != Pattern::Timber ? (so.swap_xy ? 1.0f : 0.0f) : pictures[i] != 0u ? 4.0f : 3.0f), std::clamp(m.opacity, 0.0f, 1.0f)));
            const glm::mat3 inverse_linear = glm::inverse(so.linear);
            const glm::vec3 inv_scale = 1.0f / so.scale;
            // Row r of each matrix, as (x, y, z) and the translation in w for the first.
            for (int r = 0; r < 3; ++r) {
                const glm::vec3 row = so.scale[r] * glm::vec3(inverse_linear[0][r], inverse_linear[1][r], inverse_linear[2][r]);
                g.data.push_back(rec(row, -glm::dot(row, so.offset)));
            }
            // The rows' last places: subsurface scattering's share and mean free path.
            const bool subsurface = m.subsurface > 0.0f && m.transmission <= 0.0f;
            g.subsurface = g.subsurface || subsurface;
            const glm::vec3 inside(subsurface ? std::min(m.subsurface, 1.0f) : 0.0f, std::max(m.subsurface_radius, 1e-4f), 0.0f);
            for (int r = 0; r < 3; ++r) g.data.push_back(rec(inv_scale[r] * so.linear[r], inside[r]));  // (scale^-1 L^T) row r = column r of L
            for (int r = 0; r < 3; ++r) {
                g.data.push_back(rec(glm::vec3(so.linear[0][r], so.linear[1][r], so.linear[2][r]) * inv_scale, 0.0f));
            }
            // The node material: its program, and the registers its outputs read (255: none).
            if (so.graph != nullptr) {
                const MaterialGraph& graph = *so.graph;
                const Program& program = programs.at(&graph);
                const auto reg = [](int r) { return r >= 0 ? static_cast<std::uint32_t>(r) : 255u; };
                g.data.emplace_back(program.steps, static_cast<std::uint32_t>(graph.steps.size()), program.stops, static_cast<std::uint32_t>(graph.coordinates));
                g.data.emplace_back(reg(graph.base_color) | reg(graph.roughness) << 8 | reg(graph.metallic) << 16, reg(graph.height) | reg(graph.emission) << 8 | reg(graph.alpha) << 16,
                                    bits(std::max(graph.scale, 1e-4f)), pictures[i]);
            } else {
                g.data.emplace_back(0u);
                g.data.emplace_back(0u, 0u, 0u, pictures[i]);
            }
        }
        p.offsets0.y = static_cast<std::uint32_t>(g.data.size());
        for (const Emitter& e : emitters_) {
            g.data.push_back(rec(e.corners[0], e.area));
            g.data.push_back(rec(e.corners[1], e.power));
            g.emitter_triangle_slots.push_back(static_cast<std::uint32_t>(g.data.size()));
            g.data.push_back(rec_u(e.corners[2], first_triangle[e.instance] + e.triangle));
        }
        // The glowing triangles there are at each moment: the running total of their light, and which.
        g.moments.assign(tables_.size(), detail::GpuMoment{});
        for (std::size_t k = 0; k < tables_.size(); ++k) {
            const EmitterTable& table = tables_[k];
            detail::GpuMoment& moment = g.moments[k];
            moment.emitters = static_cast<std::uint32_t>(table.emitters.size());
            moment.emitter_total = table.total;
            if (k > 0 && table.emitters == tables_[k - 1].emitters) {
                moment.first_cdf = g.moments[k - 1].first_cdf;
                continue;
            }
            moment.first_cdf = static_cast<std::uint32_t>(g.data.size());
            for (std::size_t j = 0; j < table.cdf.size(); ++j) g.data.emplace_back(bits(table.cdf[j]), table.emitters[j], 0u, 0u);
        }
        p.offsets0.w = static_cast<std::uint32_t>(g.data.size());
        for (const Lamp& l : lamps_) {
            g.data.push_back(rec(l.position, l.spot ? 1.0f : l.shade >= 0 ? static_cast<float>(l.shade + 2) : 0.0f));
            g.data.push_back(rec(l.axis, l.cos_outer));
            g.data.push_back(rec(l.intensity, l.cos_inner));
        }
        p.offsets1.x = static_cast<std::uint32_t>(g.data.size());
        for (const AreaLamp& a : area_lamps_) {
            g.data.push_back(rec(a.center, a.area));
            g.data.push_back(rec(a.half_x, 0.0f));
            g.data.push_back(rec(a.half_y, 0.0f));
            g.data.push_back(rec(a.normal, a.opening ? 1.0f : 0.0f));
            g.data.push_back(rec(a.radiance, 0.0f));
        }
        for (const Shade& shade : shades_) {  // right behind the area lamps
            g.data.push_back(rec(shade.center, shade.low));
            g.data.push_back(rec(shade.axis, shade.high));
            for (std::size_t k = 0; k < shade.radii.size(); k += 4) {
                g.data.push_back(rec(glm::vec3(shade.radii[k], shade.radii[k + 1], shade.radii[k + 2]), shade.radii[k + 3]));
            }
        }
        p.offsets1.y = static_cast<std::uint32_t>(g.data.size());
        if (sky_total_ > 0.0f) {
            for (const SkyAlias& a : sky_alias_) g.data.emplace_back(bits(a.keep), a.alias, bits(a.weight), bits(a.alias_weight));
        }
        p.offsets1.z = static_cast<std::uint32_t>(g.data.size());
        if (panorama_) {
            for (std::size_t i = 0; i + 2 < panorama_->rgb.size(); i += 3) {
                g.data.push_back(rec(glm::vec3(panorama_->rgb[i], panorama_->rgb[i + 1], panorama_->rgb[i + 2]), 0.0f));
            }
        }
        // The tables of light kept by rough metal and rough glass, read at their grid points.
        const auto pack = [&](const std::vector<float>& values) {
            for (std::size_t i = 0; i < values.size(); i += 4) {
                glm::uvec4 r(0u);
                for (std::size_t k = 0; k < 4 && i + k < values.size(); ++k) r[static_cast<int>(k)] = bits(values[i + k]);
                g.data.push_back(r);
            }
        };
        p.offsets1.w = static_cast<std::uint32_t>(g.data.size());
        {
            std::vector<float> values;
            for (int j = 0; j < 32; ++j) {
                const float r = (static_cast<float>(j) + 0.5f) / 32.0f;
                for (int i = 0; i < 32; ++i) values.push_back(ggx_albedo((static_cast<float>(i) + 0.5f) / 32.0f, r * r));
            }
            pack(values);
        }
        p.offsets2.x = static_cast<std::uint32_t>(g.data.size());
        {
            std::vector<float> values;
            for (int side = 0; side < 2; ++side) {
                for (int k = 0; k < 12; ++k) {
                    const float ior = 1.0f + 2.0f * static_cast<float>(k) / 11.0f;
                    for (int j = 0; j < 24; ++j) {
                        const float r = (static_cast<float>(j) + 0.5f) / 24.0f;
                        for (int i = 0; i < 24; ++i) values.push_back(glass_albedo((static_cast<float>(i) + 0.5f) / 24.0f, r * r, ior, side == 0));
                    }
                }
            }
            pack(values);
        }

        // The fog and the volumes, and the volumes' surfaces.
        p.offsets2.z = static_cast<std::uint32_t>(g.data.size());
        if (has_media_) {
            g.media = fog_ > 0.0f ? 1u : 0u;
            g.data.push_back(rec(fog_albedo_, fog_));
            g.data.push_back(rec(fog_min_, fog_height_));
            g.data.push_back(rec(fog_max_, fog_g_));
            for (std::uint32_t i = 0; i < volumes_.size(); ++i) {
                const VolumeObject& v = volumes_[i];
                g.media |= v.noise > 0.0f ? 6u : 2u;
                for (int r = 0; r < 3; ++r) g.data.push_back(rec(glm::vec3(v.to_sized[0][r], v.to_sized[1][r], v.to_sized[2][r]), v.to_sized[3][r]));
                g.data.push_back(rec(v.center, v.density));
                g.data.push_back(rec(v.half, v.g));
                g.data.push_back(rec(v.albedo, v.noise));
                g.data.push_back(rec(v.emission, v.noise_size));
                for (std::uint32_t t = 0; t < volume_triangles_[i]; ++t) {
                    detail::GpuTriangle tri;
                    const std::array<glm::vec3, 3> c = volume_bvh_->corners(i, t);
                    tri.corner[0] = c[0];
                    tri.corner[1] = c[v.flipped ? 2 : 1];
                    tri.corner[2] = c[v.flipped ? 1 : 2];
                    tri.object = i;
                    tri.moment = v.slice == ops::kEverySlice ? detail::kEveryMoment : v.slice;
                    g.volume_triangles.push_back(tri);
                }
            }
            g.crossings = volume_crossings();
        }

        p.clip.z = clamp_;
        p.clip.w = environment_.ambient;
        const bool sun = sun_irradiance_.r + sun_irradiance_.g + sun_irradiance_.b > 0.0f;
        p.sun_dir = glm::vec4(sun_direction_, sun ? 1.0f : 0.0f);
        p.sun_irr = glm::vec4(sun_irradiance_, sky_rotation_);
        p.background = glm::vec4(background_, environment_.show_sky ? 1.0f : 0.0f);
        p.totals = glm::vec4(sky_total_, 0.0f, environment_.shadows ? 1.0f : 0.0f, 0.0f);
        p.size.w = static_cast<std::uint32_t>(max_bounces_);
        p.counts = glm::uvec4(static_cast<std::uint32_t>(lamps_.size()), static_cast<std::uint32_t>(area_lamps_.size()), static_cast<std::uint32_t>(shades_.size()), has_glass_ ? 1u : 0u);
        if (panorama_) p.sky_info = glm::uvec4(1u, static_cast<std::uint32_t>(panorama_->width), static_cast<std::uint32_t>(panorama_->height),
                                               static_cast<std::uint32_t>(sky_w_));
        p.sky_info2 = glm::uvec4(static_cast<std::uint32_t>(sky_h_), static_cast<std::uint32_t>(sky_alias_.size()), 0u, 0u);
        return g;
    }

    const EmitterTable& table() const { return tables_[t_slice == ops::kEverySlice || t_slice >= tables_.size() ? 0 : t_slice]; }

    // How far along `ray` the first surface is, if there is one.
    std::optional<float> first_hit(const Ray& ray) const {
        ops::InstanceHit hit;
        const FilterContext context{this, nullptr, ray_seed(ray.origin, ray.direction)};
        if (!bvh_->intersect(ray, hit, t_slice, filter(context))) return std::nullopt;
        return hit.t;
    }

    // Light arriving along a camera ray; `feature` describes the first surface that is neither a
    // mirror nor glass, for the denoiser. `blend_chance` (0-1), spread evenly over a pixel's samples,
    // decides which see-through surfaces the camera ray meets, so a pixel sees each surface for its
    // exact share of the samples instead of a random one: far less grain.
    //
    // `branch` says what the first two glass surfaces do that the camera sees straight through: both
    // let the path on (Through), the first reflects it, or the second does. The three together are the
    // pixel, each weighed by the Fresnel share it stands for, so that a pane's reflection is not left to
    // chance: picking one at random gave windows a grain that stayed along every edge behind them.
    enum class Branch { Random, Through, FirstReflects, SecondReflects };
    glm::vec3 trace(Ray ray, Random& random, Feature& feature, float blend_chance = -1.0f, Branch branch = Branch::Random,
                    int* panes = nullptr) const {
        glm::vec3 radiance(0.0f), throughput(1.0f);
        int pane = 0;  // glass surfaces met straight from the camera
        // A path that stands for a reflection counts from there on: what came before is in Through.
        bool counts = branch == Branch::Random || branch == Branch::Through;
        bool only_through_glass = true;  // so far the path went only straight through glass: shows the background
        bool diffuse_seen = false;       // a rough bounce happened: clamp what follows
        bool specular_before = true;     // the last bounce was a mirror or glass (no light sampling there)
        float last_pdf = 0.0f;
        float distance = 0.0f;
        // Glass has its own allowance on top of max_bounces: light through a bottle of perfume
        // crosses eight surfaces, and cutting it short there turns glass dark and grainy.
        int bounces = 0, glass_surfaces = 0;
        bool camera_ray = true;
        bool lamps_visible = false;  // the last bounce was glass or a mirror
        // Light sampling looks straight through glass (see visibility()). A ray that bounced off a
        // surface and then only passed through glass finds light that sampling there already
        // counted, so the two are weighed as if the glass were not there, and lamps it runs into
        // are skipped: counting both made everything behind or under glass too bright.
        bool light_sampled = false, lamps_sampled = false;  // sky, glowing surfaces and area lamps; round lamps
        bool glazed = false;         // the ray left the gloss of a smooth surface that is no metal
        glm::vec3 lamp_share(1.0f);  // of a round lamp met by the ray, what the last surface has not already got by sampling
        bool after_fog = false;  // the ray left a point in the fog
        bool in_room = false;    // scattered outside of every lamp shade: see Shade
        glm::vec3 sampled_from(0.0f);  // where that surface is
        int glass_since_sampled = 0;
        // Nested glass: the glass objects the path is inside, the one it entered last (the one it is
        // in now) last. A liquid modelled a little into the wall of its glass then meets one surface
        // where they touch, glass to wine, as in a real glass: the glass's own inner surface, met
        // while already in the wine, is no surface at all there.
        struct Inside {
            std::uint32_t instance;
            float ior;
            glm::vec3 color;
        };
        std::array<Inside, kMaxNestedGlass> inside{};
        int inside_count = 0;
        const auto inside_index = [&](std::uint32_t instance) {
            for (int k = inside_count - 1; k >= 0; --k) {
                if (inside[static_cast<std::size_t>(k)].instance == instance) return k;
            }
            return -1;
        };
        const auto leave = [&](int k) {
            for (int j = k; j + 1 < inside_count; ++j) inside[static_cast<std::size_t>(j)] = inside[static_cast<std::size_t>(j + 1)];
            --inside_count;
        };
        for (;;) {
            ops::InstanceHit hit;
            const FilterContext context{this, nullptr, ray_seed(ray.origin, ray.direction), camera_ray ? blend_chance : -1.0f};
            bool found = bvh_->intersect(ray, hit, t_slice, filter(context));
            // Fog and volumes: the ray may scatter on its way, at a distance that grows rarer the
            // thinner they are. Each medium picks where it would scatter; the nearest one does.
            float scatter_at = -1.0f;
            int scatter_medium = -1;
            if (has_media_) {
                thread_local std::vector<Span> spans;
                media_spans(ray.origin, ray.direction, found ? hit.t : kInfinity, spans);
                if (!spans.empty()) {
                    // Lamps light the media along the whole stretch: sampled where it passes them.
                    radiance += limit(throughput * media_lamp_light(ray, spans, random), diffuse_seen);
                    for (const Span& span : spans) {
                        const float t = span_sample(span, ray.origin, ray.direction, random);
                        if (t >= 0.0f && (scatter_at < 0.0f || t < scatter_at)) {
                            scatter_at = t;
                            scatter_medium = span.medium;
                        }
                    }
                    if (scatter_at >= 0.0f) {
                        // The denoiser still learns about the surface behind the fog, the same for
                        // every sample, so it can smooth the fog's grain.
                        if (!feature.set && found) {
                            const Surface behind = surface(ray, hit, -ray.direction);
                            if (behind.transmission <= 0.0f && (behind.alpha >= kSmoothAlpha || behind.metallic < 0.5f)) {
                                feature.albedo = behind.albedo;
                                feature.normal = behind.normal;
                                feature.depth = distance + hit.t;
                                feature.set = true;
                            }
                        } else if (!feature.set) {
                            feature.albedo = glm::vec3(1.0f);
                            feature.depth = 1e6f;
                            feature.set = true;
                        }
                        found = false;
                    }
                }
            }
            // Lamps are found by sampling them, except from glass and in the gloss of mirror-smooth surfaces,
            // which cannot sample a tiny light: there the ray itself may run into a lamp's sphere and show
            // its highlight. The camera does not see lamps, as in Blender.
            const float segment_end = scatter_at >= 0.0f ? scatter_at : (found ? hit.t : kInfinity);
            if (lamps_visible && !camera_ray && !lamps_sampled && !lamps_.empty()) {
                if (const glm::vec3 lamp = lamp_seen(ray, segment_end); lamp.r + lamp.g + lamp.b > 0.0f) {
                    radiance += limit(throughput * lamp * lamp_share, diffuse_seen || glazed);  // tiny lights in a glaze would sparkle
                    break;
                }
            }
            // Area lamps are sampled from every surface but glass and also found by bounced rays; the two are
            // weighed against each other so glossy highlights of a softbox come out clean.
            // The camera does not see them, as in Blender.
            if (!camera_ray && !after_fog && !area_lamps_.empty()) {
                const float end = segment_end;
                for (const AreaLamp& a : area_lamps_) {
                    float t = 0.0f;
                    if (a.opening && !in_room) continue;  // seen in a mirror, say: the shade itself is there
                    if (!area_hit(a, ray, end, t)) continue;
                    float weight = 1.0f;
                    if (!specular_before || light_sampled) {  // light sampling could have found it too
                        const glm::vec3 point = ray.origin + ray.direction * t;
                        const glm::vec3 from = specular_before ? sampled_from : ray.origin;
                        const glm::vec3 to = point - from;
                        const float d2 = glm::dot(to, to);
                        const float cos_l = d2 > 0.0f ? -glm::dot(to, a.normal) / std::sqrt(d2) : 0.0f;
                        if (cos_l > 0.0f) {
                            const LampView view = view_lamp(a, from);
                            const float light_pdf = view.by_angle ? 1.0f / view.solid_angle : d2 / (cos_l * a.area);
                            weight = last_pdf * last_pdf / (last_pdf * last_pdf + light_pdf * light_pdf);
                        }
                    }
                    radiance += limit(throughput * a.radiance * weight, diffuse_seen);
                }
            }
            camera_ray = false;
            if (scatter_at >= 0.0f) {
                // Scattered by the fog or a volume: light reaching this point, then on in a new
                // direction. A glowing volume adds its light here: on average its glow along the ray.
                Surface f{};
                f.medium = true;
                f.position = ray.origin + ray.direction * scatter_at;
                f.phase_g = scatter_medium < 0 ? fog_g_ : volumes_[static_cast<std::size_t>(scatter_medium)].g;
                distance += scatter_at;
                if (scatter_medium >= 0) {
                    const VolumeObject& v = volumes_[static_cast<std::size_t>(scatter_medium)];
                    if (v.emission != glm::vec3(0.0f)) radiance += limit(throughput * v.emission / v.density, diffuse_seen);
                }
                throughput *= scatter_medium < 0 ? fog_albedo_ : volumes_[static_cast<std::size_t>(scatter_medium)].albedo;
                if (throughput.r + throughput.g + throughput.b <= 0.0f) break;  // all absorbed (soot, ink)
                radiance += limit(throughput * direct_light(f, -ray.direction, random, throughput, false, true), diffuse_seen);  // lamps: above
                if (bounces++ >= max_bounces_) break;
                const glm::vec3 wi = sample_phase(ray.direction, f.phase_g, random.uniform(), random.uniform());
                only_through_glass = false;
                specular_before = false;
                lamps_visible = false;
                light_sampled = true;
                lamps_sampled = true;
                after_fog = true;  // lamps seen from fog were counted along the stretch
                in_room = true;
                sampled_from = f.position;
                glass_since_sampled = 0;
                last_pdf = henyey_greenstein(glm::dot(wi, ray.direction), f.phase_g);
                diffuse_seen = true;
                if (bounces >= 3) {
                    const float survive = std::min(0.95f, std::max({throughput.r, throughput.g, throughput.b}));
                    if (random.uniform() >= survive) break;
                    throughput /= survive;
                }
                ray = {f.position, wi, kInfinity};
                continue;
            }
            if (!found) {
                glm::vec3 sky;
                if (only_through_glass) {  // the camera sees the background, or the sky when it is shown
                    sky = environment_.show_sky ? surroundings(ray.direction) : background_;
                } else {
                    sky = surroundings(ray.direction);
                    if (sky_total_ > 0.0f && (!specular_before || light_sampled)) {  // sky sampling could have found it too
                        const float light_pdf = sky_pdf(ray.direction);
                        sky *= last_pdf * last_pdf / (last_pdf * last_pdf + light_pdf * light_pdf);
                    }
                }
                radiance += limit(throughput * sky, diffuse_seen);
                if (!feature.set) {
                    feature.albedo = glm::clamp(sky, 0.0f, 1.0f);
                    feature.depth = 1e6f;
                    feature.set = true;
                }
                break;
            }
            after_fog = false;
            glm::vec3 wo = -ray.direction;
            Surface s = surface(ray, hit, wo);
            distance += hit.t;
            if (s.transmission > 0.0f && !s.front && inside_count > 1) {
                // Leaving glass the path is no longer in: what was entered since fills it here.
                const int k = inside_index(s.instance);
                if (k >= 0 && k != inside_count - 1) {
                    leave(k);
                    if (++glass_surfaces > max_bounces_ + kGlassBounces) break;
                    ray = {offset(s, ray.direction), ray.direction, kInfinity};
                    continue;
                }
            }

            if (s.emission.r + s.emission.g + s.emission.b > 0.0f) {
                float weight = 1.0f;
                if (!specular_before || light_sampled) {  // light sampling could have found it too: weigh the two
                    const float light_pdf = emitter_pdf(s.instance, s.triangle, specular_before ? sampled_from : ray.origin, s.position);
                    weight = last_pdf * last_pdf / (last_pdf * last_pdf + light_pdf * light_pdf);
                }
                radiance += limit(throughput * s.emission * weight, diffuse_seen);
            }

            // After a rough bounce, glossy surfaces and glass count as a little rough (Cycles' filter
            // glossy): light found through a mirror or glass from a matte wall is otherwise a firefly.
            if (diffuse_seen) s.alpha = std::max(s.alpha, kRegularAlpha);
            const bool glass = s.transmission > 0.0f && random.uniform() < s.transmission;
            if (!feature.set && !glass && (s.alpha >= kSmoothAlpha || s.metallic < 0.5f)) {
                feature.albedo = s.albedo;
                feature.normal = s.normal;
                feature.depth = distance;
                feature.set = true;
            }
            if (!glass && s.subsurface > 0.0f && random.uniform() < s.subsurface) {
                // Subsurface: the glossy layer on top reflects its share (Fresnel); the rest enters,
                // wanders inside and comes out somewhere else, where it leaves as from a matte surface.
                const float nv = std::max(glm::dot(s.normal, wo), 0.0f);
                const float reflect = 0.04f + 0.96f * pow5(1.0f - nv);
                if (random.uniform() < reflect) {
                    s.diffuse_scale = 0.0f;
                    throughput /= reflect;
                } else {
                    Surface out;
                    if (!subsurface_walk(s, wo, random, throughput, out)) break;
                    s = out;
                    wo = s.normal;
                }
            }
            if (!glass) radiance += limit(throughput * direct_light(s, wo, random, throughput, true, in_room), diffuse_seen);
            if (glass ? ++glass_surfaces > max_bounces_ + kGlassBounces : bounces++ >= max_bounces_) break;

            glm::vec3 wi, weight;
            if (glass) {
                bool refracted = false;
                // The indices on the two sides: the glass the path is in, or air, and the one it enters.
                const bool entering = s.front;
                const int k = inside_index(s.instance);
                const Inside* other = nullptr;  // glass on the other side of the surface, if any
                if (entering && inside_count > 0) other = &inside[static_cast<std::size_t>(inside_count - 1)];
                if (!entering && k >= 0 && k == inside_count - 1 && k > 0) other = &inside[static_cast<std::size_t>(k - 1)];
                const glm::vec3 own_color = s.albedo;
                const float own_ior = s.ior;
                if (other != nullptr) {
                    const float eta = entering ? other->ior / s.ior : s.ior / other->ior;  // incident / transmitted
                    s.front = eta <= 1.0f;
                    s.ior = s.front ? 1.0f / eta : eta;
                    // Each side tints the light by its own color once per surface crossed.
                    s.albedo = glm::clamp(s.albedo, 0.0f, 1.0f) * glm::clamp(other->color, 0.0f, 1.0f);
                }
                int choice = -1;  // by chance
                if (branch != Branch::Random && only_through_glass && pane < 2) {
                    ++pane;
                    if (panes != nullptr) *panes = pane;
                    choice = (branch == Branch::FirstReflects && pane == 1) || (branch == Branch::SecondReflects && pane == 2) ? 1 : 0;
                    if (choice == 1) {
                        radiance = glm::vec3(0.0f);
                        counts = true;
                    }
                }
                if (!sample_glass(s, wo, random, wi, weight, refracted, choice)) break;
                if (refracted) {
                    if (entering && k < 0 && inside_count < kMaxNestedGlass) {
                        inside[static_cast<std::size_t>(inside_count++)] = {s.instance, own_ior, own_color};
                    } else if (!entering && k >= 0) {
                        leave(k);
                    }
                }
                if (!refracted && !feature.set) feature.reflected = true;
                only_through_glass = only_through_glass && refracted && s.alpha < kSmoothAlpha;
                // Sampling sees neither reflections nor past kMaxGlassLayers surfaces.
                if (!refracted || ++glass_since_sampled > kMaxGlassLayers) {
                    light_sampled = lamps_sampled = false;
                    lamp_share = glm::vec3(1.0f);
                }
                specular_before = true;
                lamps_visible = true;
            } else {
                float pdf = 0.0f;
                if (!sample_bsdf(s, wo, random, wi, weight, pdf)) break;
                only_through_glass = false;
                specular_before = false;
                lamps_visible = s.alpha < kSmoothAlpha;  // a mirror: round lamps are found by the reflected ray
                if (lamps_visible) lamp_share = gloss_share(s, wo, wi);
                // A glaze sends light on as a mirror does or, from its own color, as a matte wall does.
                const bool mirrored = lamps_visible && luminance(lamp_share) > 0.5f;
                light_sampled = true;
                lamps_sampled = !lamps_visible;
                in_room = in_room || (lamps_sampled && !in_shade(s.position));
                sampled_from = s.position;
                glass_since_sampled = 0;
                last_pdf = pdf;
                diffuse_seen = diffuse_seen || !mirrored;
                glazed = glazed || (mirrored && s.metallic < 0.5f);
            }
            throughput *= weight;
            if (bounces >= 3) {  // Russian roulette: end dim paths early, without bias (not inside clear glass)
                const float survive = std::min(0.95f, std::max({throughput.r, throughput.g, throughput.b}));
                if (random.uniform() >= survive) break;
                throughput /= survive;
            }
            ray = {offset(s, wi), wi, kInfinity};
        }
        return counts ? radiance : glm::vec3(0.0f);
    }

private:
    struct Emitter {
        std::uint32_t instance;
        std::uint32_t triangle;
        float area;
        float power;
        std::array<glm::vec3, 3> corners;  // in the world
    };

    // The light arriving from far away along a direction: the studio, the sky or the picture.
    glm::vec3 surroundings(const glm::vec3& direction) const {
        if (environment_.ambient <= 0.0f) return glm::vec3(0.0f);
        if (!panorama_) return studio_sky(direction) * environment_.ambient;
        return sample_panorama(*panorama_, panorama_uv(direction, sky_rotation_)) * environment_.ambient;
    }

    // A grid over the panorama with each cell's share of its light (times the solid angle it covers),
    // so bright parts such as a sun are sampled often: marginal over rows, conditional per row. The
    // share is the cell's average of the blended lookups (sample_panorama blends neighboring
    // pixels), so the sampling follows the light closely and a small sun gives little noise.
    void build_sky_sampling() {
        const SkyImage& image = *panorama_;
        if (image.width <= 0 || image.height <= 0) return;
        const int w = image.width, h = image.height;
        // Luminance blurred as bilinear lookups spread it: 3/4 to the pixel, 1/8 to each side.
        std::vector<float> lum(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)), across(lum.size());
        for (std::size_t i = 0; i < lum.size(); ++i) lum[i] = luminance({image.rgb[i * 3], image.rgb[i * 3 + 1], image.rgb[i * 3 + 2]});
        const auto at = [w](int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x); };
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                across[at(x, y)] = 0.75f * lum[at(x, y)] + 0.125f * (lum[at((x + w - 1) % w, y)] + lum[at((x + 1) % w, y)]);
            }
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                lum[at(x, y)] = 0.75f * across[at(x, y)] + 0.125f * (across[at(x, std::max(y - 1, 0))] + across[at(x, std::min(y + 1, h - 1))]);
            }
        }
        // The daylight sky changes slowly (its sun is a light of its own): a coarse grid samples it
        // as well and stays in the processor's cache. Pictures may hold a small bright sun.
        const bool smooth = environment_.sky == SkyMode::Sky || environment_.sky == SkyMode::Dusk;
        sky_w_ = std::min(w, smooth ? kSmoothSkyGridWidth : kSkyGridWidth);
        sky_h_ = std::min(h, smooth ? kSmoothSkyGridWidth / 2 : kSkyGridHeight);
        sky_cells_.assign(static_cast<std::size_t>(sky_w_) * static_cast<std::size_t>(sky_h_), 0.0f);
        float total = 0.0f;
        for (int cy = 0; cy < sky_h_; ++cy) {
            const int y0 = cy * h / sky_h_, y1 = std::max(y0 + 1, (cy + 1) * h / sky_h_);
            const float sin_theta = std::sin((static_cast<float>(cy) + 0.5f) / static_cast<float>(sky_h_) * kPi);
            for (int cx = 0; cx < sky_w_; ++cx) {
                const int x0 = cx * w / sky_w_, x1 = std::max(x0 + 1, (cx + 1) * w / sky_w_);
                float sum = 0.0f;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) sum += lum[at(x, y)];
                }
                const float weight = (sum / static_cast<float>((y1 - y0) * (x1 - x0)) + 1e-4f) * sin_theta;
                const std::size_t cell = static_cast<std::size_t>(cy) * static_cast<std::size_t>(sky_w_) + static_cast<std::size_t>(cx);
                sky_cells_[cell] = weight;
                total += weight;
            }
        }
        if (!(total > 0.0f) || !std::isfinite(total)) return;
        sky_total_ = total;
        // An alias table (Vose): a cell is picked in one step, with one memory read, instead of
        // two searches through tables of megabytes. Each slot keeps its own cell with probability
        // `keep` and otherwise gives its alias; both chances add up to each cell's share.
        const std::size_t n = sky_cells_.size();
        sky_alias_.assign(n, {});
        std::vector<double> scaled(n);
        std::vector<std::uint32_t> small, large;
        for (std::size_t i = 0; i < n; ++i) {
            scaled[i] = static_cast<double>(sky_cells_[i]) * static_cast<double>(n) / static_cast<double>(total);
            (scaled[i] < 1.0 ? small : large).push_back(static_cast<std::uint32_t>(i));
        }
        while (!small.empty() && !large.empty()) {
            const std::uint32_t l = small.back(), g = large.back();
            small.pop_back();
            sky_alias_[l].keep = static_cast<float>(scaled[l]);
            sky_alias_[l].alias = g;
            scaled[g] -= 1.0 - scaled[l];
            if (scaled[g] < 1.0) {
                large.pop_back();
                small.push_back(g);
            }
        }
        for (const std::uint32_t i : large) sky_alias_[i] = {1.0f, i, 0.0f, 0.0f};
        for (const std::uint32_t i : small) sky_alias_[i] = {1.0f, i, 0.0f, 0.0f};  // rounding leftovers
        for (std::size_t i = 0; i < n; ++i) {
            sky_alias_[i].weight = sky_cells_[i];
            sky_alias_[i].alias_weight = sky_cells_[sky_alias_[i].alias];
        }
    }

    // Probability density, per solid angle, of sky sampling choosing `direction`.
    float sky_pdf(const glm::vec3& direction) const {
        const glm::vec2 uv = panorama_uv(direction, sky_rotation_);
        const int cx = std::clamp(static_cast<int>(uv.x * static_cast<float>(sky_w_)), 0, sky_w_ - 1);
        const int cy = std::clamp(static_cast<int>(uv.y * static_cast<float>(sky_h_)), 0, sky_h_ - 1);
        const float sin_theta = std::sin(uv.y * kPi);
        if (sin_theta <= 1e-6f) return 0.0f;
        const float p = sky_cells_[static_cast<std::size_t>(cy) * static_cast<std::size_t>(sky_w_) + static_cast<std::size_t>(cx)] / sky_total_;
        return p * static_cast<float>(sky_w_ * sky_h_) / (2.0f * kPi * kPi * sin_theta);
    }

    // A direction toward the sky chosen by its brightness, its density `p` and the light from there.
    glm::vec3 sample_sky(Random& random, float& p, glm::vec3& light) const {
        const auto slot = static_cast<std::size_t>((static_cast<std::uint64_t>(random.next()) * sky_alias_.size()) >> 32);
        const SkyAlias& a = sky_alias_[slot];
        const bool keep = random.uniform() < a.keep;
        const std::size_t cell = keep ? slot : a.alias;
        const float weight = keep ? a.weight : a.alias_weight;
        const auto cx = static_cast<int>(cell % static_cast<std::size_t>(sky_w_)), cy = static_cast<int>(cell / static_cast<std::size_t>(sky_w_));
        const glm::vec2 uv((static_cast<float>(cx) + random.uniform()) / static_cast<float>(sky_w_),
                           (static_cast<float>(cy) + random.uniform()) / static_cast<float>(sky_h_));
        const glm::vec3 direction = panorama_direction(uv, sky_rotation_);
        const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - direction.z * direction.z));
        p = sin_theta > 1e-6f ? weight / sky_total_ * static_cast<float>(sky_w_ * sky_h_) / (2.0f * kPi * kPi * sin_theta) : 0.0f;
        light = environment_.ambient > 0.0f ? sample_panorama(*panorama_, uv) * environment_.ambient : glm::vec3(0.0f);
        return direction;
    }

    glm::vec3 limit(const glm::vec3& light, bool clamp) const {
        if (!clamp || clamp_ <= 0.0f) return light;
        const float l = luminance(light);
        return l > clamp_ ? light * (clamp_ / l) : light;
    }

    void add_lamp(const Object& o, const glm::mat4& world) {
        const Light& l = o.light;
        if (l.type == LightType::Area) {
            AreaLamp a;
            a.center = glm::vec3(world[3]);
            a.half_x = glm::vec3(world[0]) * (0.5f * l.size_x);
            a.half_y = glm::vec3(world[1]) * (0.5f * l.size_y);
            const glm::vec3 across = glm::cross(a.half_x, a.half_y);
            a.area = 4.0f * glm::length(across);
            const glm::vec3 axis = glm::vec3(world * glm::vec4(0, 0, -1, 0));
            a.normal = glm::length(axis) > 0.0f ? glm::normalize(axis) : glm::vec3(0, 0, -1);
            // Its power spread evenly over the rectangle and over the half it faces, as Blender's.
            if (a.area > 1e-12f && l.power > 0.0f) {
                a.radiance = l.color * (l.power * kLightScale / (kPi * a.area));
                area_lamps_.push_back(a);
            }
            return;
        }
        Lamp lamp;
        lamp.position = glm::vec3(world[3]);
        const glm::vec3 axis = glm::vec3(world * glm::vec4(0, 0, -1, 0));
        lamp.axis = glm::length(axis) > 0.0f ? glm::normalize(axis) : glm::vec3(0, 0, -1);
        lamp.intensity = l.color * (l.power * kLightScale / (4.0f * kPi));
        lamp.spot = l.type == LightType::Spot;
        if (lamp.spot) {
            const float outer = glm::radians(std::clamp(l.spot_size, 1.0f, 180.0f) * 0.5f);
            // The edge softens over blend of the cosines inside the cone, as in Blender.
            lamp.cos_outer = std::cos(outer);
            lamp.cos_inner = std::max(lamp.cos_outer + (1.0f - lamp.cos_outer) * std::clamp(l.spot_blend, 0.0f, 1.0f), lamp.cos_outer + 1e-4f);
        }
        if (l.power > 0.0f) lamps_.push_back(lamp);
    }

    bool in_shade(const glm::vec3& point) const {
        for (const Shade& shade : shades_) {
            if (shade.holds(point)) return true;
        }
        return false;
    }

    // Looks for an open shade around a point lamp and, if there is one, puts lamps in its openings that shine with the
    // light that bounces out of it. A shade closes the lamp in all the way around, close by, and ends in a rim.
    void add_shade(Lamp& lamp) {
        constexpr int kAround = 16;
        constexpr float kReach = 0.6f;       // meters from the lamp to its shade, at most
        constexpr float kWall = 0.85f;       // share of the directions around that must meet it
        constexpr float kRim = 1.25f;        // the next hit this much farther away: past the rim
        constexpr int kPhotons = 4096;
        if (lamp.spot) return;
        const auto nearest = [&](const Ray& ray, ops::InstanceHit& hit) {
            const FilterContext context{this, nullptr, ray_seed(ray.origin, ray.direction)};
            if (!bvh_->intersect(ray, hit, ops::kEverySlice, filter(context))) return false;
            const SurfaceObject& o = objects_[hit.instance];
            return o.slice == ops::kEverySlice && o.object->material.transmission <= 0.0f;
        };
        for (const glm::vec3& axis : {glm::vec3(0.0f, 0.0f, 1.0f), -lamp.axis}) {
            glm::vec3 side, front;
            frame(axis, side, front);
            // The typical distance of what is around at an elevation, in degrees; nothing where it is open.
            const auto wall_at = [&](int elevation) {
                const float up = glm::radians(static_cast<float>(elevation));
                std::vector<float> distances;
                for (int k = 0; k < kAround; ++k) {
                    const float turn = 2.0f * kPi * (static_cast<float>(k) + 0.37f) / static_cast<float>(kAround);
                    const Ray ray{lamp.position, axis * std::sin(up) + (side * std::cos(turn) + front * std::sin(turn)) * std::cos(up), kReach};
                    ops::InstanceHit hit;
                    if (nearest(ray, hit)) distances.push_back(hit.t);
                }
                if (static_cast<float>(distances.size()) < kWall * static_cast<float>(kAround)) return -1.0f;
                std::nth_element(distances.begin(), distances.begin() + static_cast<std::ptrdiff_t>(distances.size() / 2), distances.end());
                return distances[distances.size() / 2];
            };
            const float level = wall_at(0);
            if (level < 0.0f) continue;
            std::vector<glm::vec2> profile{{0.0f, level}};  // height, radius
            bool open[2] = {false, false};                  // below, above
            for (const int way : {-1, 1}) {
                float last = level;
                for (int e = 1; e < 90; ++e) {
                    const float d = wall_at(way * e);
                    if (d < 0.0f || d > last * kRim) {
                        open[way > 0 ? 1 : 0] = true;
                        break;
                    }
                    last = d;
                    const float up = glm::radians(static_cast<float>(way * e));
                    profile.push_back({d * std::sin(up), d * std::cos(up)});
                }
            }
            if (!open[0] && !open[1]) continue;  // closed in: a box, a niche with a door
            std::sort(profile.begin(), profile.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x < b.x; });
            Shade shade;
            shade.center = lamp.position;
            shade.axis = axis;
            shade.low = profile.front().x;
            shade.high = profile.back().x;
            if (!(shade.high - shade.low > 0.02f)) continue;
            for (int k = 0; k < Shade::kRadii; ++k) {
                const float height = glm::mix(shade.low, shade.high, static_cast<float>(k) / static_cast<float>(Shade::kRadii - 1));
                auto next = std::lower_bound(profile.begin(), profile.end(), height, [](const glm::vec2& a, float h) { return a.x < h; });
                if (next == profile.begin()) ++next;
                if (next == profile.end()) --next;
                const glm::vec2 a = *(next - 1), b = *next;
                shade.radii[static_cast<std::size_t>(k)] = b.x > a.x ? glm::mix(a.y, b.y, std::clamp((height - a.x) / (b.x - a.x), 0.0f, 1.0f)) : b.y;
            }

            // Light from the bulb, followed until it leaves: what bounced at least once goes to the opening it leaves by.
            Random random(0x5badeull);
            glm::vec3 leaving[2] = {glm::vec3(0.0f), glm::vec3(0.0f)};
            for (int k = 0; k < kPhotons; ++k) {
                glm::vec3 start;
                do {
                    start = glm::vec3(random.uniform(), random.uniform(), random.uniform()) * 2.0f - 1.0f;
                } while (glm::dot(start, start) > 1.0f);
                const float z = 1.0f - 2.0f * random.uniform(), turn = 2.0f * kPi * random.uniform(), flat = std::sqrt(std::max(0.0f, 1.0f - z * z));
                Ray ray{lamp.position + start * kLampRadius, glm::vec3(flat * std::cos(turn), flat * std::sin(turn), z), kInfinity};
                if (!shade.holds(ray.origin)) continue;
                glm::vec3 share(1.0f);
                for (int bounce = 0; bounce < 64; ++bounce) {
                    ops::InstanceHit hit;
                    const bool found = nearest(ray, hit);
                    if (!found || !shade.holds(ray.origin + ray.direction * hit.t)) {
                        if (bounce > 0) leaving[glm::dot(ray.direction, axis) > 0.0f ? 1 : 0] += share;
                        break;
                    }
                    // Closer than its radius a lamp shines no brighter, as in direct_light.
                    if (bounce == 0) share *= std::min(1.0f, hit.t * hit.t / (kLampRadius * kLampRadius));
                    const glm::vec3 wo = -ray.direction;
                    const Surface s = surface(ray, hit, wo);
                    glm::vec3 wi, weight;
                    float p = 0.0f;
                    if (!sample_bsdf(s, wo, random, wi, weight, p)) break;
                    share *= weight;
                    if (std::max({share.r, share.g, share.b}) < 1e-3f) break;
                    ray = {offset(s, wi), wi, kInfinity};
                }
            }
            bool any = false;
            for (const int up : {0, 1}) {
                if (!open[up]) continue;
                const float radius = up == 1 ? shade.radii.back() : shade.radii.front();
                AreaLamp a;
                a.normal = up == 1 ? axis : -axis;
                a.center = lamp.position + axis * (up == 1 ? shade.high + 0.003f : shade.low - 0.003f);
                a.half_x = side * (radius * 0.5f * std::sqrt(kPi));  // a square as large as the round opening
                a.half_y = front * (radius * 0.5f * std::sqrt(kPi));
                a.area = kPi * radius * radius;
                a.radiance = lamp.intensity * leaving[up] * (4.0f * kPi / (static_cast<float>(kPhotons) * kPi * a.area));
                a.opening = true;
                if (!(a.area > 1e-8f) || !(luminance(a.radiance) > 0.0f)) continue;
                area_lamps_.push_back(a);
                any = true;
            }
            if (!any) continue;  // a black inside: nothing to replace
            lamp.shade = static_cast<int>(shades_.size());
            shades_.push_back(shade);
            return;
        }
    }

    // Where a shadow ray toward `direction` starts: from the lifted point on the lit side.
    static glm::vec3 shadow_origin(const Surface& s, const glm::vec3& direction) {
        // The trouble is light that the smooth normal faces but the flat facet does not: a ray from
        // the facet would start under the neighboring facets. From the lifted point it clears them.
        if (!s.has_lifted || s.medium || glm::dot(direction, s.normal) <= 0.0f) return offset(s, direction);
        const float scale = 1e-4f * (1.0f + std::max({std::abs(s.lifted.x), std::abs(s.lifted.y), std::abs(s.lifted.z)}));
        return s.lifted + s.geometric_normal * scale;
    }

    static glm::vec3 offset(const Surface& s, const glm::vec3& direction) {
        if (s.medium) return s.position;
        const float scale = 1e-4f * (1.0f + std::max({std::abs(s.position.x), std::abs(s.position.y), std::abs(s.position.z)}));
        return s.position + s.geometric_normal * (glm::dot(direction, s.geometric_normal) >= 0.0f ? scale : -scale);
    }

    // How much light gets from `origin` along `direction` to `distance`: 0 behind an opaque surface,
    // tinted and dimmed behind glass.
    glm::vec3 visibility(const glm::vec3& origin, const glm::vec3& direction, float distance) const {
        const glm::vec3 seen = surfaces_between(origin, direction, distance);
        if (!has_media_ || seen.r + seen.g + seen.b <= 0.0f) return seen;
        return seen * media_transmittance(origin, direction, distance);
    }

    // ---- fog and volumes ----

    // A direction for light scattered in a medium, around `forward` (the way the ray was going).
    static glm::vec3 sample_phase(const glm::vec3& forward, float g, float u1, float u2) {
        float cos_t = 1.0f - 2.0f * u1;
        if (std::abs(g) > 1e-3f) {
            const float s = (1.0f - g * g) / (1.0f - g + 2.0f * g * u1);
            cos_t = (1.0f + g * g - s * s) / (2.0f * g);
        }
        cos_t = std::clamp(cos_t, -1.0f, 1.0f);
        const float sin_t = std::sqrt(std::max(0.0f, 1.0f - cos_t * cos_t)), phi = 2.0f * kPi * u2;
        glm::vec3 t, b;
        frame(forward, t, b);
        return glm::normalize(t * (sin_t * std::cos(phi)) + b * (sin_t * std::sin(phi)) + forward * cos_t);
    }

    float fog_density_at(const glm::vec3& p) const {
        return fog_height_ > 0.0f && p.z > 0.0f ? fog_ * std::exp(-p.z / fog_height_) : fog_;
    }

    // A volume's density at a point: even, or with noise broken into puffs that thin toward its sides.
    float volume_density_at(const VolumeObject& v, const glm::vec3& p) const {
        if (v.noise <= 0.0f) return v.density;
        const glm::vec3 q = glm::vec3(v.to_sized * glm::vec4(p, 1.0f));
        const float puff = glm::smoothstep(-0.12f, 0.32f, ops::fractal_noise(q / v.noise_size, 0x5eedu));
        const float edge = glm::smoothstep(1.0f, 0.45f, glm::length((q - v.center) / v.half));
        return v.density * glm::mix(1.0f, puff * edge, v.noise);
    }

    float density_at(int medium, const glm::vec3& p) const {
        return medium < 0 ? fog_density_at(p) : volume_density_at(volumes_[static_cast<std::size_t>(medium)], p);
    }

    // Where a ray crosses a volume's surface, and whether it goes in there.
    struct Crossing {
        std::uint32_t volume;
        float t;
        bool entering;
    };
    struct CrossingContext {
        const Tracer* tracer;
        std::vector<Crossing>* crossings;
        glm::vec3 origin, direction;
    };
    // Records each crossing and rejects it, so the traversal goes on to find them all at once.
    static bool record_crossing(const void* context, std::uint32_t instance, std::uint32_t triangle, float u, float v) {
        const auto& c = *static_cast<const CrossingContext*>(context);
        if (c.crossings->size() >= 512) return false;
        const std::array<glm::vec3, 3> p = c.tracer->volume_bvh_->corners(instance, triangle);
        const glm::vec3 at = p[0] * (1.0f - u - v) + p[1] * u + p[2] * v;
        const bool facing = glm::dot(glm::cross(p[1] - p[0], p[2] - p[0]), c.direction) < 0.0f;
        c.crossings->push_back({instance, glm::dot(at - c.origin, c.direction), facing != c.tracer->volumes_[instance].flipped});
        return false;
    }

    // The stretches of the ray from `origin` (0 to `limit`) inside the fog and inside each volume.
    void media_spans(const glm::vec3& origin, const glm::vec3& direction, float limit, std::vector<Span>& spans) const {
        spans.clear();
        if (fog_ > 0.0f) {
            float t0 = 0.0f, t1 = 0.0f;
            if (fog_span(origin, direction, limit, t0, t1)) spans.push_back({t0, t1, -1});
        }
        if (!volume_bvh_) return;
        // Every crossing along the whole ray: one that leaves a volume first means the ray starts inside.
        thread_local std::vector<Crossing> crossings;
        crossings.clear();
        const CrossingContext context{this, &crossings, origin, direction};
        const ops::InstanceFilter record{record_crossing, &context};
        ops::InstanceHit hit;
        (void)volume_bvh_->intersect({origin, direction, kInfinity}, hit, t_slice, &record);
        if (crossings.empty()) return;
        std::sort(crossings.begin(), crossings.end(), [](const Crossing& a, const Crossing& b) {
            return a.volume != b.volume ? a.volume < b.volume : a.t < b.t;
        });
        const auto add = [&](std::uint32_t volume, float a, float b) {
            a = std::max(a, 0.0f);
            b = std::min(b, limit);
            if (b > a) spans.push_back({a, b, static_cast<int>(volume)});
        };
        for (std::size_t i = 0; i < crossings.size();) {
            const std::uint32_t volume = crossings[i].volume;
            bool inside = !crossings[i].entering;
            float start = 0.0f;
            for (; i < crossings.size() && crossings[i].volume == volume; ++i) {
                const Crossing& c = crossings[i];
                if (c.entering && !inside) {
                    inside = true;
                    start = c.t;
                } else if (!c.entering && inside) {
                    add(volume, start, c.t);
                    inside = false;
                }
            }
            if (inside) add(volume, start, kInfinity);  // an open surface: to the end of the ray
        }
    }

    // The fog's optical depth between a and b along the ray (exact, also when it thins with height).
    double fog_depth(const glm::vec3& o, const glm::vec3& d, double a, double b) const {
        if (fog_height_ <= 0.0f) return static_cast<double>(fog_) * (b - a);
        const double h = fog_height_, oz = o.z, dz = d.z, f = fog_;
        const auto part = [&](double s0, double s1) {
            const double z0 = oz + dz * s0, z1 = oz + dz * s1;
            if (z0 <= 0.0 && z1 <= 0.0) return f * (s1 - s0);
            if (std::abs(dz) < 1e-7) return f * std::exp(-std::max(z0, 0.0) / h) * (s1 - s0);
            return f * h / dz * (std::exp(-std::max(z0, 0.0) / h) - std::exp(-std::max(z1, 0.0) / h));
        };
        const double za = oz + dz * a, zb = oz + dz * b;
        if ((za < 0.0) != (zb < 0.0) && std::abs(dz) > 0.0) {
            const double ground = -oz / dz;
            return part(a, ground) + part(ground, b);
        }
        return part(a, b);
    }

    // Where between a and b the fog scatters a ray that it will scatter after an optical depth of
    // `tau`, or -1 when it does not there (the inverse of fog_depth).
    float fog_sample(const glm::vec3& o, const glm::vec3& d, double a, double b, double tau) const {
        if (fog_height_ <= 0.0f) {
            const double t = a + tau / fog_;
            return t < b ? static_cast<float>(t) : -1.0f;
        }
        const double h = fog_height_, oz = o.z, dz = d.z, f = fog_;
        double pieces[3] = {a, b, b};
        int count = 1;
        const double za = oz + dz * a, zb = oz + dz * b;
        if ((za < 0.0) != (zb < 0.0) && std::abs(dz) > 0.0) {
            pieces[1] = -oz / dz;
            count = 2;
        }
        for (int k = 0; k < count; ++k) {
            const double s0 = pieces[k], s1 = pieces[k + 1];
            const double z0 = oz + dz * s0, z1 = oz + dz * s1;
            if ((z0 <= 0.0 && z1 <= 0.0) || std::abs(dz) < 1e-7) {
                const double c = z0 <= 0.0 && z1 <= 0.0 ? f : f * std::exp(-std::max(z0, 0.0) / h);
                if (c > 0.0 && s0 + tau / c < s1) return static_cast<float>(s0 + tau / c);
                tau -= c * (s1 - s0);
                continue;
            }
            // z > 0 here: depth(s) = f h / dz (e(s0) - e(s)) with e = exp(-z / h).
            const double e = std::exp(-std::max(z0, 0.0) / h) - tau * dz / (f * h);
            if (e > 0.0) {
                const double t = (-h * std::log(e) - oz) / dz;
                if (t < s1) return static_cast<float>(std::max(t, s0));
            }
            tau -= f * h / dz * (std::exp(-std::max(z0, 0.0) / h) - std::exp(-std::max(z1, 0.0) / h));
        }
        return -1.0f;
    }

    // Where in the span its medium first scatters the ray, or -1 when it lets it through.
    float span_sample(const Span& s, const glm::vec3& o, const glm::vec3& d, Random& random) const {
        const double tau = -std::log(1.0 - static_cast<double>(random.uniform()));
        if (s.medium < 0) return fog_sample(o, d, s.t0, s.t1, tau);
        const VolumeObject& v = volumes_[static_cast<std::size_t>(s.medium)];
        if (v.noise <= 0.0f) {
            const double t = s.t0 + tau / v.density;
            return t < s.t1 ? static_cast<float>(t) : -1.0f;
        }
        // Delta tracking: steps as if it were at its thickest, each a real scatter by the density there.
        double t = s.t0 + tau / v.density;
        for (int step = 0; step < 4096 && t < s.t1; ++step) {
            if (random.uniform() * v.density < volume_density_at(v, o + d * static_cast<float>(t))) return static_cast<float>(t);
            t -= std::log(1.0 - static_cast<double>(random.uniform())) / v.density;
        }
        return -1.0f;
    }

    // How much light the span's medium lets through between a and b.
    float span_transmittance(const Span& s, const glm::vec3& o, const glm::vec3& d, float a, float b, Random& random) const {
        a = std::max(a, s.t0);
        b = std::min(b, s.t1);
        if (!(b > a)) return 1.0f;
        if (s.medium < 0) return static_cast<float>(std::exp(-fog_depth(o, d, a, b)));
        const VolumeObject& v = volumes_[static_cast<std::size_t>(s.medium)];
        if (v.noise <= 0.0f || !std::isfinite(b)) return std::exp(-v.density * (b - a));
        // Ratio tracking: the same steps, each letting through the share the density there leaves.
        float through = 1.0f;
        double t = a - std::log(1.0 - static_cast<double>(random.uniform())) / v.density;
        for (int step = 0; step < 4096 && t < b; ++step) {
            through *= 1.0f - volume_density_at(v, o + d * static_cast<float>(t)) / v.density;
            if (through < 0.02f) {  // Russian roulette: stop dim estimates early, the same on average
                if (random.uniform() < 0.5f) return 0.0f;
                through *= 2.0f;
            }
            t -= std::log(1.0 - static_cast<double>(random.uniform())) / v.density;
        }
        return through;
    }

    // How much light the fog and volumes let through from `origin` along `direction` to `distance`.
    float media_transmittance(const glm::vec3& origin, const glm::vec3& direction, float distance) const {
        thread_local std::vector<Span> spans;
        media_spans(origin, direction, distance, spans);
        if (spans.empty()) return 1.0f;
        Random random(mix_seed(ray_seed(origin, direction), 0x7f4a7c15u));
        float through = 1.0f;
        for (const Span& s : spans) {
            through *= span_transmittance(s, origin, direction, s.t0, s.t1, random);
            if (through <= 0.0f) return 0.0f;
        }
        return through;
    }

    // The part of the ray from `origin` (start 0, end `limit`) inside the fog's box.
    bool fog_span(const glm::vec3& origin, const glm::vec3& direction, float limit, float& t0, float& t1) const {
        t0 = 0.0f;
        t1 = limit;
        for (int k = 0; k < 3; ++k) {
            if (std::abs(direction[k]) < 1e-12f) {
                if (origin[k] < fog_min_[k] || origin[k] > fog_max_[k]) return false;
                continue;
            }
            const float inv = 1.0f / direction[k];
            float a = (fog_min_[k] - origin[k]) * inv, b = (fog_max_[k] - origin[k]) * inv;
            if (a > b) std::swap(a, b);
            t0 = std::max(t0, a);
            t1 = std::min(t1, b);
            if (t0 >= t1) return false;
        }
        return true;
    }

    glm::vec3 surfaces_between(glm::vec3 origin, const glm::vec3& direction, float distance) const {
        const std::uint32_t seed = ray_seed(origin, direction);
        if (!has_glass_) {
            const FilterContext context{this, nullptr, seed};
            return bvh_->occluded({origin, direction, distance}, t_slice, filter(context)) ? glm::vec3(0.0f) : glm::vec3(1.0f);
        }
        const FilterContext opaque_context{this, &opaque_object_, seed};
        if (opaque_bvh_ && opaque_bvh_->occluded({origin, direction, distance}, t_slice, filter(opaque_context))) return glm::vec3(0.0f);
        FilterContext glass_context{this, &glass_object_, seed};
        glass_context.exact = true;  // see-through surfaces are weighed below, not passed by chance
        glm::vec3 through(1.0f);
        for (int layer = 0; layer <= kMaxGlassLayers; ++layer) {
            ops::InstanceHit hit;
            if (!glass_bvh_->intersect({origin, direction, distance}, hit, t_slice, filter(glass_context))) return through;
            const SurfaceObject& so = objects_[glass_object_[hit.instance]];
            const Material& m = so.object->material;
            if (layer == kMaxGlassLayers) return glm::vec3(0.0f);
            if (m.transmission > 0.0f) through *= m.transmission * glm::sqrt(glm::clamp(m.base_color, 0.0f, 1.0f));  // once per closed piece, as for paths
            if (so.see_through && m.alpha_mode == AlphaMode::Blend) through *= 1.0f - alpha_at(so, hit.triangle, hit.u, hit.v);
            if (through.r + through.g + through.b <= 1e-4f) return glm::vec3(0.0f);
            const float step = hit.t + 1e-4f * (1.0f + hit.t);
            origin += direction * step;
            distance -= step;
            if (distance <= 0.0f) return through;
        }
        return through;
    }

    Surface surface(const Ray& ray, const ops::InstanceHit& hit, const glm::vec3& wo) const {
        const SurfaceObject& so = objects_[hit.instance];
        const Mesh& mesh = *so.mesh;
        const std::size_t first = 3 * static_cast<std::size_t>(hit.triangle);
        const std::uint32_t i0 = mesh.indices[first], i1 = mesh.indices[first + 1], i2 = mesh.indices[first + 2];
        const float w = 1.0f - hit.u - hit.v;
        const std::array<glm::vec3, 3> c = bvh_->corners(hit.instance, hit.triangle);

        Surface s;
        s.instance = hit.instance;
        s.triangle = hit.triangle;
        s.position = ray.origin + ray.direction * hit.t;
        glm::vec3 ng = glm::cross(c[1] - c[0], c[2] - c[0]);
        ng = glm::length(ng) > 0.0f ? glm::normalize(ng) : -ray.direction;
        glm::vec3 ns = so.normal_matrix * (mesh.normals[i0] * w + mesh.normals[i1] * hit.u + mesh.normals[i2] * hit.v);
        ns = glm::length(ns) > 0.0f ? glm::normalize(ns) : ng;
        if (glm::dot(ns, ng) < 0.0f) ns = -ns;  // the stored normals point the same way as the winding

        const Material& m = so.object->material;
        glm::vec3 sized(0.0f), face(0.0f);
        if (so.look != SurfaceObject::Look::Plain || so.textured) {
            const glm::vec3 local = mesh.positions[i0] * w + mesh.positions[i1] * hit.u + mesh.positions[i2] * hit.v;
            sized = local * so.scale;
            face = glm::cross((mesh.positions[i1] - mesh.positions[i0]) * so.scale, (mesh.positions[i2] - mesh.positions[i0]) * so.scale);
        }
        ops::PatternProjection sides[3];
        int side_count = 0;
        ops::GraphShading shaded;
        if (so.look == SurfaceObject::Look::Graph) {
            ops::GraphPoint point = graph_point(so, hit.triangle, hit.u, hit.v);
            point.world = s.position;
            point.normal = ns;
            shaded = ops::shade_material_graph(*so.graph, m, point, true);
            if (shaded.slope != glm::vec3(0.0f)) {
                const glm::vec3 tilted = glm::normalize(ns - (shaded.slope - ns * glm::dot(ns, shaded.slope)));
                if (std::isfinite(tilted.x + tilted.y + tilted.z)) ns = tilted;
            }
        }
        if (so.look == SurfaceObject::Look::Pattern) {
            const float pattern_scale = std::max(m.pattern_scale, 0.001f);
            // The box projection blended by the smooth normal (in the sized frame), so curves show no seam.
            glm::vec3 smooth = (mesh.normals[i0] * w + mesh.normals[i1] * hit.u + mesh.normals[i2] * hit.v) / so.scale;
            if (!(glm::dot(smooth, smooth) > 0.0f) || !std::isfinite(smooth.x + smooth.y + smooth.z)) smooth = face;
            side_count = ops::pattern_projections(sized, smooth, pattern_scale, so.turn(hit.triangle), sides);
            if (m.bump > 0.0f) {
                // Tilt the normal down the slope of the pattern's relief (bump mapping).
                constexpr float e = 0.0015f;  // in pattern repeats
                glm::vec3 slope(0.0f);
                for (int k = 0; k < side_count; ++k) {
                    const glm::vec2 at = sides[k].uv;
                    const float du = (ops::pattern_height(so.pattern, at.x + e, at.y) - ops::pattern_height(so.pattern, at.x - e, at.y)) / (2.0f * e);
                    const float dv = (ops::pattern_height(so.pattern, at.x, at.y + e) - ops::pattern_height(so.pattern, at.x, at.y - e)) / (2.0f * e);
                    const glm::vec3 wu = so.linear * (sides[k].along_u / so.scale), wv = so.linear * (sides[k].along_v / so.scale);
                    const float lu = glm::dot(wu, wu), lv = glm::dot(wv, wv);
                    // Slope per world meter: height per repeat / meters per repeat, along each axis.
                    if (lu > 0.0f && lv > 0.0f) slope += sides[k].weight * (m.bump / pattern_scale) * (du * wu / lu + dv * wv / lv);
                }
                const glm::vec3 tilted = glm::normalize(ns - (slope - ns * glm::dot(ns, slope)));
                if (std::isfinite(tilted.x + tilted.y + tilted.z)) ns = tilted;
            }
        }
        glm::vec2 uv(0.0f), uv2(0.0f);
        const int clamp = so.wrap;
        // Where each map reads: the first set, or the second for the maps that ask for it.
        const auto at = [&](std::uint8_t bit) -> const glm::vec2& { return (so.second & bit) != 0 ? uv2 : uv; };
        if (so.textured) {
            uv = so.mapping == ImageMapping::UV ? mesh.uvs[i0] * w + mesh.uvs[i1] * hit.u + mesh.uvs[i2] * hit.v
                                                : ops::image_uv(sized, face, so.mapping, std::max(m.image_scale, 0.001f), so.aspect, so.sized_bounds);
            if (so.second != 0) uv2 = mesh.uvs2[i0] * w + mesh.uvs2[i1] * hit.u + mesh.uvs2[i2] * hit.v;
            if (m.normal_map && m.normal_map->width > 0 && m.normal_strength > 0.0f) ns = mapped_normal(so, mesh, first, hit, at(Material::kNormalMap), ns);
        }
        s.front = glm::dot(ng, wo) >= 0.0f;
        if (!s.front) {  // seen from behind (or from inside glass): light the back too, as the viewer does
            ng = -ng;
            ns = -ns;
        }
        if (glm::dot(ns, wo) <= 0.0f) ns = ng;  // smooth normal facing away from the viewer: use the face
        if (m.normal_map) ns = valid_reflection(ng, wo, ns);
        s.geometric_normal = ng;
        s.normal = ns;
        {
            const glm::vec3 n[3] = {so.normal_matrix * mesh.normals[i0], so.normal_matrix * mesh.normals[i1], so.normal_matrix * mesh.normals[i2]};
            const float b[3] = {w, hit.u, hit.v};
            glm::vec3 lift(0.0f);
            for (int k = 0; k < 3; ++k) {
                const float length = glm::length(n[k]);
                if (!(length > 0.0f)) continue;
                const glm::vec3 nk = n[k] / length * (glm::dot(n[k], ng) >= 0.0f ? 1.0f : -1.0f);
                lift -= b[k] * std::min(glm::dot(s.position - c[static_cast<std::size_t>(k)], nk), 0.0f) * nk;
            }
            if (glm::dot(lift, lift) > 0.0f && std::isfinite(lift.x + lift.y + lift.z)) {
                s.lifted = s.position + lift;
                s.has_lifted = true;
            }
        }

        s.albedo = m.base_color;
        const bool graph = so.look == SurfaceObject::Look::Graph;
        if (graph) {
            s.albedo = shaded.base_color;
            if (so.graph->base_color < 0 && m.image && m.image->width > 0 && so.textured) {
                s.albedo = sample_image(*m.image, at(Material::kImageMap), clamp) * m.image_tint;
            }
        } else if (so.look != SurfaceObject::Look::Plain) {
            if (so.look == SurfaceObject::Look::Pattern) {
                s.albedo = glm::vec3(0.0f);
                for (int k = 0; k < side_count; ++k) s.albedo += sides[k].weight * ops::pattern_color(so.pattern, m.base_color, m.pattern_color, sides[k].uv.x, sides[k].uv.y);
            } else {
                const Image& image = *m.image;
                if (image.width > 0 && image.height > 0) s.albedo = sample_image(image, at(Material::kImageMap), clamp) * m.image_tint;
            }
        }
        float roughness = std::clamp(graph ? shaded.roughness : m.roughness, 0.0f, 1.0f);
        if (m.roughness_map && m.roughness_map->width > 0) roughness *= sample_picture(*m.roughness_map, at(Material::kRoughnessMap), clamp, true).g;
        s.alpha = std::max(roughness * roughness, kMinAlpha);
        s.metallic = std::clamp(graph ? shaded.metallic : m.metallic, 0.0f, 1.0f);
        if (m.metallic_map && m.metallic_map->width > 0) s.metallic *= sample_picture(*m.metallic_map, at(Material::kMetallicMap), clamp, true).b;
        s.transmission = std::clamp(m.transmission, 0.0f, 1.0f);
        s.ior = std::clamp(m.ior, 1.0f, 3.0f);
        s.emission = so.emission;
        if (graph && so.graph->emission >= 0) s.emission *= shaded.emission;
        if (m.emission_map && m.emission_map->width > 0 && so.emission != glm::vec3(0.0f)) {
            s.emission *= glm::vec3(sample_picture(*m.emission_map, at(Material::kEmissionMap), clamp, false));
        }
        if (s.transmission <= 0.0f && m.subsurface > 0.0f) {
            s.subsurface = std::clamp(m.subsurface, 0.0f, 1.0f);
            s.subsurface_radius = std::max(m.subsurface_radius, 1e-4f);
        }
        return s;
    }

    // The shading normal tilted by the material's normal map. On the mesh's own texture coordinates the
    // frame is MikkTSpace's, as the map was baked against; on tiled or fitted pictures it follows the
    // picture's axes across the face. `ns` faces the same way as the triangle's winding.
    glm::vec3 mapped_normal(const SurfaceObject& so, const Mesh& mesh, std::size_t first, const ops::InstanceHit& hit, glm::vec2 uv,
                            glm::vec3 ns) const {
        const Material& m = so.object->material;
        glm::vec3 tangent(0.0f);
        float sign = 1.0f;
        if (so.tangents != nullptr) {
            const float w = 1.0f - hit.u - hit.v;
            const glm::vec4& a = (*so.tangents)[first];
            const glm::vec4& b = (*so.tangents)[first + 1];
            const glm::vec4& c = (*so.tangents)[first + 2];
            tangent = so.linear * (glm::vec3(a) * w + glm::vec3(b) * hit.u + glm::vec3(c) * hit.v);
            sign = a.w < 0.0f ? -1.0f : 1.0f;
        } else {
            // The picture's axes on this triangle: solve the corners' positions against their uvs.
            std::array<glm::vec3, 3> p;
            std::array<glm::vec2, 3> t;
            const glm::vec3 face = glm::cross((mesh.positions[mesh.indices[first + 1]] - mesh.positions[mesh.indices[first]]) * so.scale,
                                              (mesh.positions[mesh.indices[first + 2]] - mesh.positions[mesh.indices[first]]) * so.scale);
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t i = mesh.indices[first + static_cast<std::size_t>(k)];
                p[static_cast<std::size_t>(k)] = mesh.positions[i] * so.scale;
                t[static_cast<std::size_t>(k)] = so.mapping == ImageMapping::UV ? ((so.second & Material::kNormalMap) != 0 ? mesh.uvs2[i] : mesh.uvs[i])
                    : ops::image_uv(p[static_cast<std::size_t>(k)], face, so.mapping, std::max(m.image_scale, 0.001f), so.aspect, so.sized_bounds);
            }
            const glm::vec3 e1 = p[1] - p[0], e2 = p[2] - p[0];
            const glm::vec2 d1 = t[1] - t[0], d2 = t[2] - t[0];
            const float det = d1.x * d2.y - d2.x * d1.y;
            if (!(std::abs(det) > 1e-12f)) return ns;
            const glm::vec3 along_u = (e1 * d2.y - e2 * d1.y) / det;   // sized meters per unit of u
            const glm::vec3 along_v = (e2 * d1.x - e1 * d2.x) / det;   // per unit of v (down the picture)
            tangent = so.linear * (along_u / so.scale);
            const glm::vec3 up = so.linear * (-along_v / so.scale);
            sign = glm::dot(glm::cross(ns, tangent), up) < 0.0f ? -1.0f : 1.0f;
        }
        tangent -= ns * glm::dot(ns, tangent);
        const float length = glm::length(tangent);
        if (!(length > 1e-12f)) return ns;
        tangent /= length;
        const glm::vec3 bitangent = glm::cross(ns, tangent) * sign;
        const glm::vec4 texel = sample_picture(*m.normal_map, uv, so.wrap, true);
        glm::vec3 local(texel.r * 2.0f - 1.0f, texel.g * 2.0f - 1.0f, texel.b * 2.0f - 1.0f);
        local.x *= m.normal_strength;
        local.y *= m.normal_strength;
        const glm::vec3 tilted = tangent * local.x + bitangent * local.y + ns * std::max(local.z, 0.0f);
        const float tl = glm::length(tilted);
        return tl > 1e-12f && std::isfinite(tl) ? tilted / tl : ns;
    }

    // Where a point of a triangle lies on the material's pictures (u, v as in hits).
    glm::vec2 texture_uv(const SurfaceObject& so, std::uint32_t triangle, float u, float v, std::uint8_t map) const {
        const Mesh& mesh = *so.mesh;
        const std::size_t first = 3 * static_cast<std::size_t>(triangle);
        const std::uint32_t i0 = mesh.indices[first], i1 = mesh.indices[first + 1], i2 = mesh.indices[first + 2];
        const float w = 1.0f - u - v;
        if (so.mapping == ImageMapping::UV) {
            const std::vector<glm::vec2>& set = (so.second & map) != 0 ? mesh.uvs2 : mesh.uvs;
            return set[i0] * w + set[i1] * u + set[i2] * v;
        }
        const glm::vec3 sized = (mesh.positions[i0] * w + mesh.positions[i1] * u + mesh.positions[i2] * v) * so.scale;
        const glm::vec3 face = glm::cross((mesh.positions[i1] - mesh.positions[i0]) * so.scale, (mesh.positions[i2] - mesh.positions[i0]) * so.scale);
        return ops::image_uv(sized, face, so.mapping, std::max(so.object->material.image_scale, 0.001f), so.aspect, so.sized_bounds);
    }

    // The light a glowing surface gives off at a point: its emission map there, if it has one.
    glm::vec3 emission_at(std::uint32_t instance, std::uint32_t triangle, float u, float v) const {
        const SurfaceObject& so = objects_[instance];
        const Material& m = so.object->material;
        glm::vec3 e = so.emission;
        if (so.see_through) {
            // What is cut away gives no light, and a see-through part only its share: as often as
            // rays that run into the surface stop there (see accept_hit).
            const float alpha = alpha_at(so, triangle, u, v);
            e *= m.alpha_mode != AlphaMode::Mask ? alpha : alpha >= m.alpha_cutoff ? 1.0f : 0.0f;
            if (e == glm::vec3(0.0f)) return e;
        }
        if (so.look == SurfaceObject::Look::Graph && so.graph->emission >= 0) {
            e *= ops::shade_material_graph(*so.graph, m, graph_point(so, triangle, u, v), false).emission;
        }
        if (!m.emission_map || m.emission_map->width <= 0) return e;
        return e * glm::vec3(sample_picture(*m.emission_map, texture_uv(so, triangle, u, v, Material::kEmissionMap), so.wrap, false));
    }

    // The point of a triangle as a node material reads it (world normal: the smooth one, unbumped).
    ops::GraphPoint graph_point(const SurfaceObject& so, std::uint32_t triangle, float u, float v) const {
        const Mesh& mesh = *so.mesh;
        const std::size_t first = 3 * static_cast<std::size_t>(triangle);
        const std::uint32_t i0 = mesh.indices[first], i1 = mesh.indices[first + 1], i2 = mesh.indices[first + 2];
        const float w = 1.0f - u - v;
        ops::GraphPoint p;
        const glm::vec3 local = mesh.positions[i0] * w + mesh.positions[i1] * u + mesh.positions[i2] * v;
        p.sized = local * so.scale;
        p.world = so.linear * local + so.offset;
        const glm::vec3 face = glm::cross((mesh.positions[i1] - mesh.positions[i0]) * so.scale, (mesh.positions[i2] - mesh.positions[i0]) * so.scale);
        glm::vec3 smooth = mesh.normals.size() == mesh.positions.size() ? (mesh.normals[i0] * w + mesh.normals[i1] * u + mesh.normals[i2] * v) / so.scale : face;
        if (!(glm::dot(smooth, smooth) > 0.0f) || !std::isfinite(smooth.x + smooth.y + smooth.z)) smooth = face;
        p.sized_normal = smooth;
        glm::vec3 n = so.normal_matrix * (mesh.normals.size() == mesh.positions.size() ? mesh.normals[i0] * w + mesh.normals[i1] * u + mesh.normals[i2] * v : face);
        const float nl = glm::length(n);
        p.normal = nl > 0.0f && std::isfinite(nl) ? n / nl : glm::vec3(0, 0, 1);
        glm::mat3 unscale(1.0f);
        for (int k = 0; k < 3; ++k) unscale[k][k] = so.scale[k] != 0.0f ? 1.0f / so.scale[k] : 0.0f;
        p.sized_to_world = so.linear * unscale;
        p.swap_xy = so.swap_xy;
        if (mesh.uvs.size() == mesh.positions.size()) {
            p.uv = mesh.uvs[i0] * w + mesh.uvs[i1] * u + mesh.uvs[i2] * v;
            if (so.graph->coordinates == MaterialGraph::Coordinates::UV) {
                // World meters per unit of u and of v on this triangle.
                const glm::vec3 e1 = so.linear * (mesh.positions[i1] - mesh.positions[i0]), e2 = so.linear * (mesh.positions[i2] - mesh.positions[i0]);
                const glm::vec2 d1 = mesh.uvs[i1] - mesh.uvs[i0], d2 = mesh.uvs[i2] - mesh.uvs[i0];
                const float det = d1.x * d2.y - d2.x * d1.y;
                if (std::abs(det) > 1e-12f) {
                    p.along_u = (e1 * d2.y - e2 * d1.y) / det;
                    p.along_v = (e2 * d1.x - e1 * d2.x) / det;
                }
            }
        }
        return p;
    }

    // A glowing node material's average emission over its surface, for weighing it as a light.
    float graph_emission_mean(const SurfaceObject& so, const Mesh& mesh) const {
        const std::size_t triangles = mesh.indices.size() / 3;
        if (triangles == 0) return 1.0f;
        float sum = 0.0f;
        constexpr int kSamples = 256;
        for (int k = 0; k < kSamples; ++k) {
            const std::uint32_t h = mix32(static_cast<std::uint32_t>(k) * 0x9E3779B9u + 17u);
            const auto t = static_cast<std::uint32_t>(h % static_cast<std::uint32_t>(triangles));
            float u = static_cast<float>(mix32(h) >> 8) / 16777216.0f, v = static_cast<float>(mix32(h ^ 0x51ed27u) >> 8) / 16777216.0f;
            if (u + v > 1.0f) {
                u = 1.0f - u;
                v = 1.0f - v;
            }
            sum += luminance(ops::shade_material_graph(*so.graph, so.object->material, graph_point(so, t, u, v), false).emission);
        }
        return std::max(sum / kSamples, 1e-3f);
    }

    // How much of a see-through surface is there at a point: its image's alpha times its opacity.
    float alpha_at(const SurfaceObject& so, std::uint32_t triangle, float u, float v) const {
        const Material& m = so.object->material;
        float alpha = std::clamp(m.opacity, 0.0f, 1.0f);
        if (so.look == SurfaceObject::Look::Graph && so.graph->alpha >= 0) {
            alpha *= ops::shade_material_graph(*so.graph, m, graph_point(so, triangle, u, v), false).alpha;
        } else if (m.image && m.image->width > 0 && so.textured) {
            alpha *= sample_picture(*m.image, texture_uv(so, triangle, u, v, Material::kImageMap), so.wrap, true).a;
        }
        return alpha;
    }

    // Rays skip what is cut away, and pass a see-through (blend) surface by chance, as often as it
    // lets light through: averaged over the samples that is exactly its share, as in Cycles.
    struct FilterContext {
        const Tracer* tracer;
        const std::vector<std::uint32_t>* objects;  // instance -> objects_, for the shadow indexes
        std::uint32_t seed;
        float chance = -1.0f;  // camera rays: the pixel's spread-out chance (see trace)
        bool exact = false;    // let every see-through (blend) surface count: the caller weighs them
    };
    static bool accept_hit(const void* context, std::uint32_t instance, std::uint32_t triangle, float u, float v) {
        const auto& c = *static_cast<const FilterContext*>(context);
        const std::uint32_t index = c.objects != nullptr ? (*c.objects)[instance] : instance;
        const SurfaceObject& so = c.tracer->objects_[index];
        if (!so.see_through) return true;
        const Material& m = so.object->material;
        const float alpha = c.tracer->alpha_at(so, triangle, u, v);
        if (m.alpha_mode == AlphaMode::Mask) return alpha >= m.alpha_cutoff;
        if (c.exact || alpha >= 1.0f) return true;
        if (!(alpha > 0.0f)) return false;
        const std::uint32_t layer = mix32(index * 0x9E3779B9u ^ mix32(triangle));
        if (c.chance >= 0.0f) {
            // Shifted per surface, so stacked layers stay independent while each stays evenly spread.
            const float shifted = c.chance + static_cast<float>(layer >> 8) * (1.0f / 16777216.0f);
            return shifted - std::floor(shifted) < alpha;
        }
        const std::uint32_t chance = mix32(c.seed ^ layer);
        return static_cast<float>(chance >> 8) * (1.0f / 16777216.0f) < alpha;
    }
    // The filter for a context, or none when nothing in the scene is see-through.
    const ops::InstanceFilter* filter(const FilterContext& context) const {
        if (!see_through_) return nullptr;
        thread_local ops::InstanceFilter f;
        f = {accept_hit, &context};
        return &f;
    }

    // The matte part of `brdf`: a surface's own color, without the gloss on top.
    static glm::vec3 matte_brdf(const Surface& s, const glm::vec3& wo, const glm::vec3& wi) {
        if (glm::dot(s.normal, wi) <= 0.0f || glm::dot(s.normal, wo) <= 0.0f) return glm::vec3(0.0f);
        const float vh = std::max(glm::dot(wo, glm::normalize(wo + wi)), 0.0f);
        const glm::vec3 f0 = glm::mix(glm::vec3(0.04f), s.albedo, s.metallic);
        const glm::vec3 f = f0 + (1.0f - f0) * pow5(1.0f - vh);
        return (1.0f - f) * s.albedo * ((1.0f - s.metallic) * s.diffuse_scale / kPi);
    }

    // How much of the light sent back this way is gloss, 0 to 1 per color.
    static glm::vec3 gloss_share(const Surface& s, const glm::vec3& wo, const glm::vec3& wi) {
        const glm::vec3 all = brdf(s, wo, wi), matte = matte_brdf(s, wo, wi);
        glm::vec3 share(1.0f);
        for (int c = 0; c < 3; ++c) {
            if (all[c] > 0.0f) share[c] = std::clamp(1.0f - matte[c] / all[c], 0.0f, 1.0f);
        }
        return share;
    }

    // Metallic-roughness BRDF: Lambert diffuse plus GGX specular with Smith shadowing.
    static glm::vec3 brdf(const Surface& s, const glm::vec3& wo, const glm::vec3& wi) {
        if (s.medium) return glm::vec3(henyey_greenstein(-glm::dot(wo, wi), s.phase_g));
        if (s.lambert) return glm::dot(s.normal, wi) > 0.0f ? s.albedo / kPi : glm::vec3(0.0f);
        const float nl = glm::dot(s.normal, wi), nv = glm::dot(s.normal, wo);
        if (nl <= 0.0f || nv <= 0.0f) return glm::vec3(0.0f);
        const glm::vec3 h = glm::normalize(wo + wi);
        const float nh = std::max(glm::dot(s.normal, h), 0.0f), vh = std::max(glm::dot(wo, h), 0.0f);
        const float d = ggx_d(nh, s.alpha);
        const glm::vec3 f0 = glm::mix(glm::vec3(0.04f), s.albedo, s.metallic);
        const glm::vec3 f = f0 + (1.0f - f0) * pow5(1.0f - vh);
        // Scaled up by the light lost between the microfacets (Turquin 2019), most for rough metals.
        const glm::vec3 lost = f0 * (1.0f / ggx_albedo(nv, s.alpha) - 1.0f);
        const glm::vec3 specular = f * (1.0f + lost) * (d * smith_g1(nl, s.alpha) * smith_g1(nv, s.alpha) / (4.0f * nl * nv));
        const glm::vec3 diffuse = (1.0f - f) * s.albedo * ((1.0f - s.metallic) * s.diffuse_scale / kPi);
        return diffuse + specular;
    }

    static float specular_probability(const Surface& s, const glm::vec3& wo) {
        const float nv = std::max(glm::dot(s.normal, wo), 0.0f);
        const glm::vec3 f0 = glm::mix(glm::vec3(0.04f), s.albedo, s.metallic);
        const float spec = luminance(f0 + (1.0f - f0) * pow5(1.0f - nv));
        if (s.lambert) return 0.0f;
        const float diff = luminance(s.albedo) * (1.0f - s.metallic) * (1.0f - spec) * s.diffuse_scale;
        if (diff <= 0.0f) return 1.0f;
        return std::clamp(spec / (spec + diff), 0.1f, 0.9f);
    }

    static float pdf(const Surface& s, const glm::vec3& wo, const glm::vec3& wi) {
        if (s.medium) return henyey_greenstein(-glm::dot(wo, wi), s.phase_g);
        if (s.lambert) return std::max(glm::dot(s.normal, wi), 0.0f) / kPi;
        const float nl = glm::dot(s.normal, wi);
        if (nl <= 0.0f) return 0.0f;
        const float p_spec = specular_probability(s, wo);
        const glm::vec3 h = glm::normalize(wo + wi);
        const float nh = std::max(glm::dot(s.normal, h), 0.0f), vh = std::max(glm::dot(wo, h), 1e-6f);
        return p_spec * ggx_d(nh, s.alpha) * nh / (4.0f * vh) + (1.0f - p_spec) * nl / kPi;
    }

    static bool sample_bsdf(const Surface& s, const glm::vec3& wo, Random& random, glm::vec3& wi, glm::vec3& weight, float& p) {
        const float p_spec = specular_probability(s, wo);
        const float u1 = random.uniform(), u2 = random.uniform();
        if (random.uniform() < p_spec) {
            const glm::vec3 h = sample_ggx(s.normal, s.alpha, u1, u2);
            wi = 2.0f * glm::dot(wo, h) * h - wo;
        } else {
            glm::vec3 t, b;
            frame(s.normal, t, b);
            const float r = std::sqrt(u1), phi = 2.0f * kPi * u2;
            wi = t * (r * std::cos(phi)) + b * (r * std::sin(phi)) + s.normal * std::sqrt(std::max(0.0f, 1.0f - u1));
        }
        if (glm::dot(wi, s.geometric_normal) <= 0.0f) return false;
        p = pdf(s, wo, wi);
        if (!(p > 1e-8f)) return false;
        weight = brdf(s, wo, wi) * (glm::dot(s.normal, wi) / p);
        return weight.r + weight.g + weight.b > 0.0f && std::isfinite(weight.r + weight.g + weight.b);
    }

    // Rough or smooth glass (Walter et al. 2007): reflects or refracts through a GGX microfacet,
    // choosing by its Fresnel reflectance. Light passing through is tinted by the base color.
    // `choice` 1 always reflects and 0 always refracts, weighed by the share of the light that does.
    static bool sample_glass(const Surface& s, const glm::vec3& wo, Random& random, glm::vec3& wi, glm::vec3& weight, bool& refracted,
                             int choice = -1) {
        const float eta = s.front ? 1.0f / s.ior : s.ior;  // incident index / transmitted index
        const glm::vec3 m = s.alpha <= kMinAlpha ? s.normal : sample_ggx(s.normal, s.alpha, random.uniform(), random.uniform());
        const float cos_o = glm::dot(wo, m);
        if (cos_o <= 0.0f) return false;
        const float f = fresnel_dielectric(cos_o, eta);
        const bool by_chance = random.uniform() < f;
        const float share = choice < 0 ? 1.0f : choice == 1 ? f : 1.0f - f;
        if (share <= 0.0f) return false;
        if (choice < 0 ? by_chance : choice == 1) {
            wi = 2.0f * cos_o * m - wo;
            refracted = false;
            if (glm::dot(wi, s.geometric_normal) <= 0.0f) return false;
            weight = glm::vec3(1.0f);
        } else {
            const float k = 1.0f - eta * eta * (1.0f - cos_o * cos_o);
            if (k < 0.0f) return false;  // cannot happen: f is 1 then
            wi = glm::normalize(-eta * wo + (eta * cos_o - std::sqrt(k)) * m);
            refracted = true;
            if (glm::dot(wi, s.geometric_normal) >= 0.0f) return false;
            // The square root at each surface: light through a closed piece of glass crosses two, so
            // it comes out tinted by the color once, as in Blender.
            weight = glm::sqrt(glm::clamp(s.albedo, 0.0f, 1.0f));
        }
        if (s.alpha > kMinAlpha) {
            const float nm = std::max(glm::dot(s.normal, m), 1e-6f), nv = std::max(glm::dot(s.normal, wo), 1e-6f);
            weight *= smith_g1(glm::dot(s.normal, wo), s.alpha) * smith_g1(glm::dot(s.normal, wi), s.alpha) * cos_o / (nv * nm);
            // What masking loses comes out after more bounces: frosted glass stays clear, and keeps
            // no more light than it receives.
            weight /= glass_albedo(nv, s.alpha, s.ior, s.front);
        }
        weight *= share;
        return std::isfinite(weight.r + weight.g + weight.b) && weight.r + weight.g + weight.b > 0.0f;
    }

    // Probability density, per solid angle at `from`, of light sampling choosing the point `to` on
    // the glowing triangle.
    float emitter_pdf(std::uint32_t instance, std::uint32_t triangle, const glm::vec3& from, const glm::vec3& to) const {
        const int first = emitter_first_[instance];
        const float emitter_total = table().total;
        if (first < 0 || emitter_total <= 0.0f) return 0.0f;
        const int index = emitter_slot_[static_cast<std::size_t>(first) + triangle];
        if (index < 0) return 0.0f;
        const Emitter& e = emitters_[static_cast<std::size_t>(index)];
        const glm::vec3 n = glm::normalize(glm::cross(e.corners[1] - e.corners[0], e.corners[2] - e.corners[0]));
        const glm::vec3 d = to - from;
        const float distance2 = glm::dot(d, d);
        const float cos_light = std::abs(glm::dot(n, d)) / std::sqrt(std::max(distance2, 1e-12f));
        if (cos_light <= 1e-6f) return 0.0f;
        return (e.power / emitter_total) / e.area * distance2 / cos_light;
    }

    // Light entering at `entry` wanders inside the object (a random walk through a scattering medium
    // made from the surface color and subsurface_radius, as Blender's random walk) until it reaches
    // the surface again: `out` is that point, a matte surface of albedo 1, and `throughput` takes
    // the color the walk gave it. False when the light is absorbed or lost.
    bool subsurface_walk(const Surface& entry, const glm::vec3& wo, Random& random, glm::vec3& throughput, Surface& out) const {
        // Blender's mapping (Van de Hulst, from d'Eon's "Hitchhiker's Guide to Multiple Scattering"):
        // the single-scatter albedo for which a thick block comes out in the surface color, and a
        // mean free path of subsurface_radius. Very dark channels keep a 0.2 albedo, darkened after.
        glm::vec3 sigma_t(1.0f / std::max(entry.subsurface_radius, 1e-6f)), alpha, darken(1.0f);
        for (int c = 0; c < 3; ++c) {
            const float a = std::clamp(entry.albedo[c], 0.0f, 1.0f);
            const float s = 4.20863f * a - std::sqrt(9.59217f + 41.6808f * a + 17.7126f * a * a) + 4.09712f;
            alpha[c] = std::clamp(1.0f - s * s, 0.0f, 0.999999f);
            if (alpha[c] < 0.2f) {
                darken[c] = alpha[c] / 0.2f;
                alpha[c] = 0.2f;
            }
        }
        // The light enters refracted through the (rough) surface, as in Blender: mostly straight in,
        // so it goes deeper than a diffuse bounce would and more of it is absorbed.
        const glm::vec3 inward = -entry.geometric_normal;
        glm::vec3 m = entry.alpha <= kMinAlpha ? entry.normal : sample_ggx(entry.normal, entry.alpha, random.uniform(), random.uniform());
        float cos_o = glm::dot(wo, m);
        if (cos_o <= 0.0f) {
            m = entry.normal;
            cos_o = std::max(glm::dot(wo, m), 0.0f);
        }
        const float eta = 1.0f / std::max(entry.ior, 1.01f);
        const float k = 1.0f - eta * eta * (1.0f - cos_o * cos_o);
        glm::vec3 direction = glm::normalize(-eta * wo + (eta * cos_o - std::sqrt(std::max(k, 0.0f))) * m);
        if (!(glm::dot(direction, inward) > 1e-4f)) direction = inward;
        const float scale = 1e-4f * (1.0f + std::max({std::abs(entry.position.x), std::abs(entry.position.y), std::abs(entry.position.z)}));
        glm::vec3 position = entry.position + inward * scale;
        glm::vec3 weight(1.0f);
        for (int step = 0; step < 256; ++step) {
            // One color channel picks the distance; all three are weighed by how likely each made it.
            const int c = std::min(static_cast<int>(random.uniform() * 3.0f), 2);
            const float distance = -std::log(1.0f - random.uniform()) / sigma_t[c];
            ops::InstanceHit hit;
            const Ray ray{position, direction, distance};
            if (bvh_->intersect(ray, hit, t_slice)) {
                const glm::vec3 through = glm::exp(-sigma_t * hit.t);
                weight *= through / ((through.r + through.g + through.b) / 3.0f);
                const Surface at = surface(ray, hit, -direction);  // its normals face back inside
                out = Surface{};
                out.position = at.position;
                out.geometric_normal = -at.geometric_normal;
                out.normal = -at.normal;
                out.albedo = glm::vec3(1.0f);
                out.alpha = 1.0f;
                out.ior = 1.45f;
                out.lambert = true;
                out.instance = at.instance;
                out.triangle = at.triangle;
                weight *= darken;
                throughput *= weight;
                return std::isfinite(weight.r + weight.g + weight.b);
            }
            const glm::vec3 through = glm::exp(-sigma_t * distance);
            const glm::vec3 density = sigma_t * through;
            weight *= alpha * density / ((density.r + density.g + density.b) / 3.0f);
            const float strongest = std::max({weight.r, weight.g, weight.b});
            if (strongest < 0.2f) {  // Russian roulette for dim walks
                if (random.uniform() >= strongest / 0.2f) return false;
                weight /= strongest / 0.2f;
            }
            position += direction * distance;
            const float z = 1.0f - 2.0f * random.uniform(), angle = 2.0f * kPi * random.uniform();
            const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
            direction = glm::vec3(radius * std::cos(angle), radius * std::sin(angle), z);
        }
        return false;
    }

    // Light the lamps scatter toward the ray's start from the fog and volumes in `spans` (single
    // scattering): for each span and lamp one point, chosen most often where the ray passes closest
    // to the lamp (equiangular sampling), so beams come out smooth.
    glm::vec3 media_lamp_light(const Ray& ray, const std::vector<Span>& spans, Random& random) const {
        glm::vec3 total(0.0f);
        for (const Span& span : spans) total += span_lamp_light(ray, span, spans, random);
        return total;
    }

    glm::vec3 span_lamp_light(const Ray& ray, const Span& span, const std::vector<Span>& spans, Random& random) const {
        glm::vec3 total(0.0f);
        const float t0 = span.t0, t1 = span.t1;
        const glm::vec3 albedo = span.medium < 0 ? fog_albedo_ : volumes_[static_cast<std::size_t>(span.medium)].albedo;
        const float g = span.medium < 0 ? fog_g_ : volumes_[static_cast<std::size_t>(span.medium)].g;
        // Light scattered at the point toward the ray's start, and what reaches the start.
        const auto scatter_at = [&](float t, const glm::vec3& point, const glm::vec3& wi) {
            const float density = density_at(span.medium, point);
            if (!(density > 0.0f)) return glm::vec3(0.0f);
            float to_here = 1.0f;
            for (const Span& s : spans) to_here *= span_transmittance(s, ray.origin, ray.direction, 0.0f, t, random);
            return albedo * (density * henyey_greenstein(glm::dot(wi, ray.direction), g) * to_here);
        };
        const auto along = [&](const glm::vec3& center, float& t, float& pdf) {
            const float delta = glm::dot(center - ray.origin, ray.direction);
            const float d = std::max(glm::length(ray.origin + ray.direction * delta - center), 1e-4f);
            const float a = std::atan((t0 - delta) / d), b = std::atan((t1 - delta) / d);
            if (!(b > a)) return false;
            t = delta + d * std::tan(a + random.uniform() * (b - a));
            t = std::clamp(t, t0, t1);
            pdf = d / ((b - a) * (d * d + (t - delta) * (t - delta)));
            return pdf > 0.0f && std::isfinite(pdf);
        };
        for (const Lamp& lamp : lamps_) {
            float t = 0.0f, p = 0.0f;
            if (!along(lamp.position, t, p)) continue;
            const glm::vec3 point = ray.origin + ray.direction * t;
            glm::vec3 jitter;
            do {
                jitter = glm::vec3(random.uniform(), random.uniform(), random.uniform()) * 2.0f - 1.0f;
            } while (glm::dot(jitter, jitter) > 1.0f);
            const glm::vec3 to_light = lamp.position + jitter * kLampRadius - point;
            const float distance2 = std::max(glm::dot(to_light, to_light), kLampRadius * kLampRadius);
            const float distance = std::sqrt(glm::dot(to_light, to_light));
            if (distance <= 1e-6f) continue;
            const glm::vec3 wi = to_light / distance;
            float cone = 1.0f;
            if (lamp.spot) cone = glm::smoothstep(lamp.cos_outer, lamp.cos_inner, glm::dot(-wi, lamp.axis));
            if (cone <= 0.0f) continue;
            const glm::vec3 scatter = scatter_at(t, point, wi);
            if (scatter.r + scatter.g + scatter.b <= 0.0f) continue;
            const glm::vec3 seen = visibility(point, wi, distance * 0.9999f);
            total += scatter * seen * lamp.intensity * (cone / (distance2 * p));
        }
        for (const AreaLamp& a : area_lamps_) {
            float t = 0.0f, p = 0.0f;
            if (!along(a.center, t, p)) continue;
            const glm::vec3 point = ray.origin + ray.direction * t;
            const glm::vec3 on = a.center + a.half_x * (2.0f * random.uniform() - 1.0f) + a.half_y * (2.0f * random.uniform() - 1.0f);
            const glm::vec3 to_light = on - point;
            const float d2 = glm::dot(to_light, to_light);
            if (d2 <= 1e-12f) continue;
            const float d = std::sqrt(d2);
            const glm::vec3 wi = to_light / d;
            const float cos_l = -glm::dot(wi, a.normal);
            if (cos_l <= 0.0f) continue;
            const glm::vec3 scatter = scatter_at(t, point, wi);
            if (scatter.r + scatter.g + scatter.b <= 0.0f) continue;
            const glm::vec3 seen = visibility(point, wi, d * 0.999f);
            total += scatter * seen * a.radiance * (cos_l * a.area / (d2 * p));
        }
        return total;
    }

    // Whether the ray meets the area lamp's lit side before `limit`, and where (t).
    static bool area_hit(const AreaLamp& a, const Ray& ray, float limit, float& t) {
        const float facing = glm::dot(ray.direction, a.normal);
        if (facing >= 0.0f) return false;  // from behind or along it
        t = glm::dot(a.center - ray.origin, a.normal) / facing;
        if (!(t > 1e-4f) || t >= limit) return false;
        const glm::vec3 p = ray.origin + ray.direction * t - a.center;
        const float x = glm::dot(p, a.half_x) / glm::dot(a.half_x, a.half_x);
        const float y = glm::dot(p, a.half_y) / glm::dot(a.half_y, a.half_y);
        return std::abs(x) <= 1.0f && std::abs(y) <= 1.0f;
    }

    // Light from the nearest lamp sphere the ray runs into before `limit`, or nothing. A sphere of
    // kLampRadius whose brightness gives the lamp's intensity: I = L * pi * r^2.
    glm::vec3 lamp_seen(const Ray& ray, float limit) const {
        glm::vec3 seen(0.0f);
        float nearest = limit;
        for (const Lamp& lamp : lamps_) {
            const glm::vec3 to_center = lamp.position - ray.origin;
            const float along = glm::dot(to_center, ray.direction);
            const float miss2 = glm::dot(to_center, to_center) - along * along;
            if (miss2 > kLampRadius * kLampRadius) continue;
            const float t = along - std::sqrt(kLampRadius * kLampRadius - miss2);
            if (t <= 1e-4f || t >= nearest) continue;
            float cone = 1.0f;
            if (lamp.spot) cone = glm::smoothstep(lamp.cos_outer, lamp.cos_inner, glm::dot(-ray.direction, lamp.axis));
            nearest = t;
            seen = lamp.intensity * (cone / (kPi * kLampRadius * kLampRadius));
        }
        return seen;
    }

    // Light arriving at `s` straight from the sun, lamps, the sky and glowing surfaces, one shadow ray
    // each. A light that could add only a little to this path (`throughput` times what it gives
    // here, below kShadowWorth) is tested only now and then, with its light raised to make up for
    // the times it is not: the same on average, for far fewer rays at deep bounces and faint glows.
    glm::vec3 direct_light(const Surface& s, const glm::vec3& wo, Random& random, const glm::vec3& throughput, bool sample_lamps, bool in_room) const {
        glm::vec3 light(0.0f);
        // A mirror-smooth surface: only its matte part gets round lamps from here, the reflected ray finds their highlight.
        const bool smooth = !s.medium && s.alpha < kSmoothAlpha;
        const auto worth = [&](const glm::vec3& unshadowed, float& scale) {
            scale = 1.0f;
            const float estimate = luminance(throughput * unshadowed);
            if (estimate >= kShadowWorth) return true;
            const float p = estimate / kShadowWorth;
            if (!(p > 0.0f) || random.uniform() >= p) return false;
            scale = 1.0f / p;
            return true;
        };
        float scale = 1.0f;
        if (sun_irradiance_.r + sun_irradiance_.g + sun_irradiance_.b > 0.0f) {
            // A direction within the sun's disk, for soft shadow edges.
            glm::vec3 t, b;
            frame(sun_direction_, t, b);
            const float r = 0.5f * kSunAngle * std::sqrt(random.uniform()), phi = 2.0f * kPi * random.uniform();
            const glm::vec3 wi = glm::normalize(sun_direction_ + t * (r * std::cos(phi)) + b * (r * std::sin(phi)));
            if (faces(s, wi)) {
                const glm::vec3 unshadowed = brdf(s, wo, wi) * sun_irradiance_ * cosine(s, wi);
                if (unshadowed.r + unshadowed.g + unshadowed.b > 0.0f && worth(unshadowed, scale)) {
                    const glm::vec3 seen = environment_.shadows ? visibility(shadow_origin(s, wi), wi, kInfinity) : glm::vec3(1.0f);
                    light += unshadowed * seen * scale;
                }
            }
        }
        for (const Lamp& lamp : lamps_) {
            if (!sample_lamps || (smooth && s.metallic >= 1.0f)) break;
            if (in_room && lamp.shade >= 0 && shades_[static_cast<std::size_t>(lamp.shade)].holds(s.position)) continue;
            // A point on the lamp's small sphere, for soft shadows.
            glm::vec3 jitter;
            do {
                jitter = glm::vec3(random.uniform(), random.uniform(), random.uniform()) * 2.0f - 1.0f;
            } while (glm::dot(jitter, jitter) > 1.0f);
            const glm::vec3 on_lamp = lamp.position + jitter * kLampRadius;
            const glm::vec3 to_light = on_lamp - s.position;
            const float distance2 = std::max(glm::dot(to_light, to_light), kLampRadius * kLampRadius);
            const float distance = std::sqrt(glm::dot(to_light, to_light));
            if (distance <= 1e-6f) continue;
            const glm::vec3 wi = to_light / distance;
            if (!faces(s, wi)) continue;
            float cone = 1.0f;
            if (lamp.spot) cone = glm::smoothstep(lamp.cos_outer, lamp.cos_inner, glm::dot(-wi, lamp.axis));
            if (cone <= 0.0f) continue;
            const glm::vec3 unshadowed = (smooth ? matte_brdf(s, wo, wi) : brdf(s, wo, wi)) * lamp.intensity * (cone * cosine(s, wi) / distance2);
            if (unshadowed.r + unshadowed.g + unshadowed.b <= 0.0f || !worth(unshadowed, scale)) continue;
            const glm::vec3 origin = shadow_origin(s, wi);
            const glm::vec3 seen = visibility(origin, wi, glm::length(on_lamp - origin) * 0.9999f);
            light += unshadowed * seen * scale;
        }
        for (const AreaLamp& a : area_lamps_) {
            if (!sample_lamps) break;
            // One point on the rectangle, weighed against finding it by bouncing.
            const LampView view = view_lamp(a, s.position);
            const float u1 = random.uniform(), u2 = random.uniform();
            const glm::vec3 point = view.by_angle ? sample_lamp_view(view, u1, u2)
                                                  : a.center + a.half_x * (2.0f * u1 - 1.0f) + a.half_y * (2.0f * u2 - 1.0f);
            const glm::vec3 to_light = point - s.position;
            const float d2 = glm::dot(to_light, to_light);
            if (d2 <= 1e-12f) continue;
            const float d = std::sqrt(d2);
            const glm::vec3 wi = to_light / d;
            if (!faces(s, wi)) continue;
            const float cos_l = -glm::dot(wi, a.normal);
            if (cos_l <= 0.0f) continue;
            // A mirror shows a lamp's shade itself and not the light out of its opening: no bounce finds that one.
            const bool matte_only = smooth && a.opening && !in_room;
            const glm::vec3 f = matte_only ? matte_brdf(s, wo, wi) : brdf(s, wo, wi);
            if (f.r + f.g + f.b <= 0.0f) continue;
            const float light_pdf = view.by_angle ? 1.0f / view.solid_angle : d2 / (cos_l * a.area);
            const float bsdf_pdf = matte_only ? 0.0f : pdf(s, wo, wi);
            const float weight = light_pdf * light_pdf / (light_pdf * light_pdf + bsdf_pdf * bsdf_pdf);
            const glm::vec3 unshadowed = f * a.radiance * (cosine(s, wi) * weight / light_pdf);
            if (!worth(unshadowed, scale)) continue;
            const glm::vec3 origin = shadow_origin(s, wi);
            const glm::vec3 seen = visibility(origin, wi, glm::length(point - origin) * 0.999f);
            light += unshadowed * seen * scale;
        }
        if (sky_total_ > 0.0f) {
            // One direction toward the sky or picture, chosen by brightness, weighed against bouncing.
            float light_pdf = 0.0f;
            glm::vec3 sky_light;
            const glm::vec3 wi = sample_sky(random, light_pdf, sky_light);
            if (light_pdf > 0.0f && faces(s, wi)) {
                const glm::vec3 f = brdf(s, wo, wi);
                if (f.r + f.g + f.b > 0.0f) {
                    const float bsdf_pdf = pdf(s, wo, wi);
                    const float weight = light_pdf * light_pdf / (light_pdf * light_pdf + bsdf_pdf * bsdf_pdf);
                    const glm::vec3 unshadowed = f * sky_light * (cosine(s, wi) * weight / light_pdf);
                    if (worth(unshadowed, scale)) {
                        light += unshadowed * visibility(shadow_origin(s, wi), wi, kInfinity) * scale;
                    }
                }
            }
        }
        if (const EmitterTable& table = this->table(); table.total > 0.0f) {
            // One point on one glowing triangle, weighed against finding it by bouncing.
            const float pick = random.uniform() * table.total;
            const auto it = std::upper_bound(table.cdf.begin(), table.cdf.end(), pick);
            const Emitter& e = emitters_[table.emitters[std::min<std::size_t>(static_cast<std::size_t>(it - table.cdf.begin()), table.emitters.size() - 1)]];
            if (s.medium || e.instance != s.instance || e.triangle != s.triangle) {  // a glowing triangle does not light itself
                float a = random.uniform(), b = random.uniform();
                if (a + b > 1.0f) {
                    a = 1.0f - a;
                    b = 1.0f - b;
                }
                const std::array<glm::vec3, 3>& c = e.corners;
                const glm::vec3 point = c[0] + a * (c[1] - c[0]) + b * (c[2] - c[0]);
                const glm::vec3 to_light = point - s.position;
                const float distance = glm::length(to_light);
                if (distance > 1e-5f) {
                    const glm::vec3 wi = to_light / distance;
                    const float light_pdf = emitter_pdf(e.instance, e.triangle, s.position, point);
                    const glm::vec3 f = faces(s, wi) ? brdf(s, wo, wi) : glm::vec3(0.0f);
                    if (light_pdf > 0.0f && f.r + f.g + f.b > 0.0f) {
                        const float bsdf_pdf = pdf(s, wo, wi);
                        const float weight = light_pdf * light_pdf / (light_pdf * light_pdf + bsdf_pdf * bsdf_pdf);
                        const glm::vec3 unshadowed = f * emission_at(e.instance, e.triangle, a, b) * (cosine(s, wi) * weight / light_pdf);
                        if (worth(unshadowed, scale)) {
                            const glm::vec3 origin = shadow_origin(s, wi);
                            light += unshadowed * visibility(origin, wi, glm::length(point - origin) * 0.999f) * scale;
                        }
                    }
                }
            }
        }
        return light;
    }

    Environment environment_;
    std::unique_ptr<ops::InstancedBvh> bvh_;
    std::unique_ptr<ops::InstancedBvh> opaque_bvh_, glass_bvh_;  // with glass: for shadow rays
    std::vector<std::uint32_t> glass_object_;                    // glass_bvh_ instance -> objects_
    std::vector<std::uint32_t> opaque_object_;                   // opaque_bvh_ instance -> objects_
    std::vector<SurfaceObject> objects_;
    std::unordered_map<const Mesh*, ops::MeshParts> parts_;  // the pieces of timber things
    std::unordered_map<const Mesh*, std::shared_ptr<const std::vector<glm::vec4>>> tangents_;  // MikkTSpace frames of normal-mapped meshes
    std::unordered_map<const Image*, float> emission_means_;
    std::unordered_map<const Image*, bool> transparent_;  // pictures with see-through pixels
    bool see_through_ = false;                            // anything has see-through parts
    std::vector<Lamp> lamps_;
    std::vector<AreaLamp> area_lamps_;
    std::vector<Shade> shades_;
    // Fog: how much it scatters per meter (0 for none), its color, and the box it fills.
    float fog_ = 0.0f;
    glm::vec3 fog_albedo_{1.0f};
    glm::vec3 fog_min_{0.0f}, fog_max_{0.0f};
    float fog_height_ = 0.0f;  // the fog thins by e every this many meters above z = 0 (0: even)
    float fog_g_ = 0.0f;       // its Henyey-Greenstein anisotropy
    std::vector<VolumeObject> volumes_;
    std::vector<std::uint32_t> volume_triangles_;          // how many each has
    std::vector<ops::Instance> volume_instances_;          // their surfaces, until build() makes the BVH
    std::unique_ptr<ops::InstancedBvh> volume_bvh_;        // instance i is volumes_[i]
    bool has_media_ = false;                               // fog or any volume
    std::vector<Emitter> emitters_;
    std::vector<EmitterTable> tables_;  // one per time slice (one without motion blur)
    std::vector<int> emitter_first_;  // per object: where its triangles start in emitter_slot_, or -1
    std::vector<int> emitter_slot_;   // per triangle of a glowing object: its place in emitters_, or -1
    std::size_t triangles_ = 0;       // shown, each counted once
    std::size_t moving_ = 0;          // objects that move while the shutter is open
    bool has_glass_ = false;
    glm::vec3 sun_direction_{0, 0, 1};
    glm::vec3 sun_irradiance_{0.0f};
    glm::vec3 background_{0.0f};
    std::shared_ptr<const SkyImage> panorama_;  // the sky or picture around the scene; null for the studio
    float sky_rotation_ = 0.0f;                 // radians
    int sky_w_ = 0, sky_h_ = 0;
    struct SkyAlias {
        float keep = 1.0f;          // chance the slot gives its own cell
        std::uint32_t alias = 0;    // the cell it gives otherwise
        float weight = 0.0f;        // the shares of both, for the density
        float alias_weight = 0.0f;
    };
    std::vector<float> sky_cells_;  // each cell's share of the light (times its solid angle)
    std::vector<SkyAlias> sky_alias_;
    float sky_total_ = 0.0f;                    // 0: the sky is not sampled directly
    int max_bounces_ = 6;
    float clamp_ = 10.0f;
};

}  // namespace

std::vector<std::string> gpu_devices() { return detail::gpu_devices(); }

RenderResult render(const Scene& rest_scene, const RenderSettings& settings) {
    const auto start = std::chrono::steady_clock::now();
    const Scene scene = posed(rest_scene, settings.time);
    const Object* camera = settings.camera ? scene.find(*settings.camera) : scene.active_camera();
    if (camera == nullptr || camera->type != ObjectType::Camera) {
        throw std::invalid_argument(settings.camera ? "the render camera is not a camera in this scene"
                                                    : "the scene has no camera; add one with create_camera");
    }
    const int width = std::clamp(settings.width, 16, 8192);
    const int height = std::clamp(settings.height, 16, 8192);
    const int samples = std::clamp(settings.samples, 1, 65536);

    // Motion blur: the scene at moments spread evenly over the time the shutter is open; sample k
    // is taken at moment k mod steps.
    std::vector<Scene> slices;
    if (settings.shutter > 0.0f) {
        const int steps = settings.motion_steps > 0 ? std::clamp(settings.motion_steps, 2, 64) : std::clamp(samples, 2, 16);
        const float open = std::min(settings.shutter, 10.0f) / std::clamp(settings.fps, 1.0f, 1000.0f);
        slices.reserve(static_cast<std::size_t>(steps));
        for (int j = 0; j < steps; ++j) {
            const float at = settings.time + open * ((static_cast<float>(j) + 0.5f) / static_cast<float>(steps) - 0.5f);
            slices.push_back(posed(rest_scene, std::clamp(at, 0.0f, 3600.0f)));
        }
    }
    const Tracer tracer(scene, settings, slices);

    // The camera: its world placement without scale, looking along -Z with +Y up; with motion
    // blur, at each moment.
    struct View {
        glm::vec3 eye;
        glm::mat3 basis;
    };
    const auto view_of = [&](const Scene& at) {
        const Object* lens = at.find(camera->id);
        glm::mat4 world = at.world_matrix(lens != nullptr ? *lens : *camera);
        for (int axis = 0; axis < 3; ++axis) {
            const float length = glm::length(glm::vec3(world[axis]));
            if (length > 0.0f) world[axis] /= length;
        }
        return View{glm::vec3(world[3]), glm::mat3(world)};
    };
    std::vector<View> views;
    if (slices.empty()) views.push_back(view_of(scene));
    for (const Scene& at : slices) views.push_back(view_of(at));
    const View middle = view_of(scene);
    const glm::vec3 eye = middle.eye;
    const glm::mat3 basis = middle.basis;
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const float tan_half = std::tan(vertical_fov(camera->camera, aspect) * 0.5f);
    const float clip_start = camera->camera.clip_start, clip_end = camera->camera.clip_end;

    // Depth of field: a thin lens whose opening is the focal length over the f-number, sharp at the
    // focus distance (measured along the view axis, like the clip distances).
    const Camera& lens = camera->camera;
    float aperture = 0.0f, focus = 0.0f;
    t_slice = slices.empty() ? ops::kEverySlice : static_cast<std::uint32_t>(slices.size() / 2);  // focus on the middle moment
    if (lens.fstop > 0.0f) {
        aperture = 0.5f * (lens.lens / 1000.0f) / lens.fstop;
        const Object* target = lens.focus_object != 0 ? scene.find(lens.focus_object) : nullptr;
        if (target != nullptr && target->id != camera->id) {
            const Bounds b = scene.world_bounds(*target);
            const glm::vec3 center = b.empty ? glm::vec3(scene.world_matrix(*target)[3]) : b.center();
            focus = glm::dot(center - eye, -basis[2]);
        } else if (lens.focus_distance > 0.0f) {
            focus = lens.focus_distance;
        } else if (auto hit = tracer.first_hit({eye + -basis[2] * clip_start, -basis[2], clip_end - clip_start})) {
            focus = clip_start + *hit;  // whatever is in the middle of the picture
        } else {
            focus = 10.0f;
        }
        focus = std::max(focus, std::max(clip_start, 1e-3f));
    }
    t_slice = ops::kEverySlice;

    // The graphics card, when asked for and it can take the scene.
    std::unique_ptr<detail::GpuTracer> gpu;
    std::string gpu_note;
    static std::mutex gpu_mutex;  // one render on the card at a time
    std::unique_lock<std::mutex> gpu_lock(gpu_mutex, std::defer_lock);
    if (settings.device != RenderDevice::Cpu) {
        std::string why = tracer.gpu_blocker();
        const bool feature = !why.empty();
        if (!feature) {
            detail::GpuScene g = tracer.gpu_scene();
            detail::GpuParams& p = g.params;
            p.eye_tan.w = tan_half;
            p.basis_x.w = aspect;
            p.basis_y.w = aperture;
            p.basis_z.w = focus;
            for (std::size_t k = 0; k < views.size(); ++k) {
                g.moments[k].eye = glm::vec4(views[k].eye, 0.0f);
                g.moments[k].axis_x = glm::vec4(views[k].basis[0], 0.0f);
                g.moments[k].axis_y = glm::vec4(views[k].basis[1], 0.0f);
                g.moments[k].axis_z = glm::vec4(views[k].basis[2], 0.0f);
            }
            p.clip.x = clip_start;
            p.clip.y = clip_end;
            p.size.x = static_cast<std::uint32_t>(width);
            p.size.y = static_cast<std::uint32_t>(height);
            p.size.z = static_cast<std::uint32_t>((width + kAdaptiveBlock - 1) / kAdaptiveBlock);
            gpu_lock.lock();
            gpu = detail::make_gpu_tracer(std::move(g), width, height, why);
            if (!gpu) gpu_lock.unlock();
        }
        if (!gpu) {
            gpu_note = feature ? "rendered on the processor: the graphics card renderer does not do " + why + " yet"
                               : "rendered on the processor: the graphics card could not be used (" + why + ")";
        }
    }

    const std::size_t pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<glm::vec3> sum(pixels, glm::vec3(0.0f));
    std::vector<float> sum_squares(pixels, 0.0f);  // of luminance, for the denoiser's noise estimate
    std::vector<glm::vec3> albedo(pixels, glm::vec3(0.0f)), normal(pixels, glm::vec3(0.0f));
    std::vector<float> depth(pixels, 0.0f);
    // The same, of the samples that glass did not reflect first (see Feature::reflected).
    std::vector<glm::vec3> through_albedo(pixels, glm::vec3(0.0f)), through_normal(pixels, glm::vec3(0.0f));
    std::vector<float> through_depth(pixels, 0.0f);
    std::vector<int> through(pixels, 0);
    std::vector<int> taken(pixels, 0);  // samples per pixel
    // Adaptive sampling: blocks of pixels that still take samples.
    const int blocks_x = (width + kAdaptiveBlock - 1) / kAdaptiveBlock, blocks_y = (height + kAdaptiveBlock - 1) / kAdaptiveBlock;
    std::vector<std::uint8_t> active(static_cast<std::size_t>(blocks_x) * static_cast<std::size_t>(blocks_y), 1);
    const int fewest = std::max(8, samples / 8);  // before any block may stop
    const auto block_of = [&](int x, int y) {
        return static_cast<std::size_t>(y / kAdaptiveBlock) * static_cast<std::size_t>(blocks_x) + static_cast<std::size_t>(x / kAdaptiveBlock);
    };
    const int tiles_x = (width + kTile - 1) / kTile, tiles_y = (height + kTile - 1) / kTile;
    unsigned threads = settings.threads != 0 && usable_cores() > 1 ? settings.threads : usable_cores();
    threads = std::min<unsigned>(threads, static_cast<unsigned>(tiles_x * tiles_y));

    // Render in passes of a few samples each, so a time limit can stop between passes.
    // Time spent paused (job::pause) does not count.
    const double paused_before = job::paused_seconds();
    const auto rendering_for = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() - (job::paused_seconds() - paused_before);
    };
    int done = 0;
    bool out_of_time = false;
    double seconds_per_sample = 0.0;
    while (done < samples) {
        job::check();
        const double elapsed = rendering_for();
        // Passes of a quarter of the samples so far: blocks are checked often enough to stop near
        // where they become smooth.
        int pass = std::min(samples - done, std::max(1, done / 4));
        if (done > 0) {
            const double left = settings.max_seconds - elapsed;
            if (left < seconds_per_sample) {
                out_of_time = true;
                break;
            }
            pass = std::max(1, std::min(pass, static_cast<int>(left / std::max(seconds_per_sample, 1e-9))));
        }
        const double pass_start = rendering_for();
        std::atomic<int> next_tile{0};
        const auto work = [&] {
            for (int tile; (tile = next_tile.fetch_add(1)) < tiles_x * tiles_y && !job::cancelled();) {
                job::wait_while_paused();
                const int x0 = (tile % tiles_x) * kTile, y0 = (tile / tiles_x) * kTile;
                for (int y = y0; y < std::min(y0 + kTile, height); ++y) {
                    for (int x = x0; x < std::min(x0 + kTile, width); ++x) {
                        if (!active[block_of(x, y)]) continue;
                        const std::size_t pixel = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                        taken[pixel] += pass;
                        for (int k = done; k < done + pass; ++k) {
                            Random random(mix_seed(pixel, static_cast<std::uint64_t>(k)), static_cast<std::uint32_t>(pixel), static_cast<std::uint32_t>(k));
                            const std::size_t moment = views.size() > 1 ? moment_of(k, views.size()) : 0;
                            const View& view = views[moment];
                            t_slice = slices.empty() ? ops::kEverySlice : static_cast<std::uint32_t>(moment);
                            const float px = (2.0f * (static_cast<float>(x) + random.uniform()) / static_cast<float>(width) - 1.0f) * tan_half * aspect;
                            const float py = (1.0f - 2.0f * (static_cast<float>(y) + random.uniform()) / static_cast<float>(height)) * tan_half;
                            glm::vec3 direction = glm::normalize(view.basis * glm::vec3(px, py, -1.0f));
                            glm::vec3 origin = view.eye;
                            if (aperture > 0.0f) {
                                // A point on the lens, aimed at where this pixel's ray meets the plane in focus.
                                const float r = aperture * std::sqrt(random.uniform()), phi = 2.0f * kPi * random.uniform();
                                const glm::vec3 sharp = view.eye + direction * (focus / std::max(-glm::dot(direction, view.basis[2]), 1e-6f));
                                origin = view.eye + view.basis[0] * (r * std::cos(phi)) + view.basis[1] * (r * std::sin(phi));
                                direction = glm::normalize(sharp - origin);
                            }
                            // Clip distances are along the view axis, like the viewer's.
                            const float along = std::max(-glm::dot(direction, view.basis[2]), 1e-6f);
                            const Ray ray{origin + direction * (clip_start / along), direction, (clip_end - clip_start) / along};
                            Feature feature;
                            // The golden-ratio sequence from a per-pixel start: evenly spread over any number of samples.
                            const float start = static_cast<float>(mix32(static_cast<std::uint32_t>(pixel) * 0x9E3779B9u) >> 8) * (1.0f / 16777216.0f);
                            const float spread = start + 0.6180339887f * static_cast<float>(k);
                            const float chance = spread - std::floor(spread);
                            const Random same = random;
                            int panes = 0;
                            glm::vec3 c = tracer.trace(ray, random, feature, chance, Tracer::Branch::Through, &panes);
                            for (int pane = 0; pane < panes; ++pane) {
                                Random again = same;
                                Feature mirrored;
                                c += tracer.trace(ray, again, mirrored, chance, pane == 0 ? Tracer::Branch::FirstReflects : Tracer::Branch::SecondReflects);
                                if (!feature.set && mirrored.set) {
                                    feature = mirrored;
                                    feature.reflected = true;
                                }
                            }
                            if (!std::isfinite(c.r + c.g + c.b)) c = glm::vec3(0.0f);
                            sum[pixel] += c;
                            const float l = luminance(c);
                            sum_squares[pixel] += l * l;
                            albedo[pixel] += feature.albedo;
                            normal[pixel] += feature.normal;
                            depth[pixel] += feature.depth;
                            if (!feature.reflected) {
                                through_albedo[pixel] += feature.albedo;
                                through_normal[pixel] += feature.normal;
                                through_depth[pixel] += feature.depth;
                                ++through[pixel];
                            }
                        }
                    }
                }
            }
            t_slice = ops::kEverySlice;
        };
        if (gpu) {
            for (std::size_t i = 0; i < pixels; ++i) {
                if (active[block_of(static_cast<int>(i % static_cast<std::size_t>(width)), static_cast<int>(i / static_cast<std::size_t>(width)))]) taken[i] += pass;
            }
            try {
                for (int k = done; k < done + pass && !job::cancelled(); ++k) {
                    job::wait_while_paused();
                    gpu->run(static_cast<std::uint32_t>(k), moment_of(k, views.size()), active);
                }
            } catch (const std::exception& e) {
                // The card failed (it stopped responding, or its driver gave up): start over on the processor.
                gpu.reset();
                gpu_lock.unlock();
                gpu_note = std::string("rendered on the processor: the graphics card failed (") + e.what() + ")";
                std::fill(sum.begin(), sum.end(), glm::vec3(0.0f));
                std::fill(sum_squares.begin(), sum_squares.end(), 0.0f);
                std::fill(albedo.begin(), albedo.end(), glm::vec3(0.0f));
                std::fill(normal.begin(), normal.end(), glm::vec3(0.0f));
                std::fill(depth.begin(), depth.end(), 0.0f);
                std::fill(through_albedo.begin(), through_albedo.end(), glm::vec3(0.0f));
                std::fill(through_normal.begin(), through_normal.end(), glm::vec3(0.0f));
                std::fill(through_depth.begin(), through_depth.end(), 0.0f);
                std::fill(through.begin(), through.end(), 0);
                std::fill(taken.begin(), taken.end(), 0);
                std::fill(active.begin(), active.end(), std::uint8_t{1});
                done = 0;
                continue;
            }
            const glm::vec4* sums = gpu->sums();
            for (std::size_t i = 0; i < pixels; ++i) {
                const glm::vec4* own = sums + detail::kSums * i;
                sum[i] = glm::vec3(own[0]);
                sum_squares[i] = own[0].w;
                albedo[i] = glm::vec3(own[1]);
                depth[i] = own[1].w;
                normal[i] = glm::vec3(own[2]);
                through_albedo[i] = glm::vec3(own[3]);
                through_depth[i] = own[3].w;
                through_normal[i] = glm::vec3(own[4]);
                through[i] = static_cast<int>(std::lround(own[4].w));
            }
        } else {
            std::vector<std::thread> pool;
            for (unsigned i = 1; i < threads; ++i) pool.emplace_back(work);
            work();
            for (std::thread& t : pool) t.join();
        }
        job::check();
        done += pass;
        job::progress(std::max(static_cast<double>(done) / samples,
                               rendering_for() / std::max(settings.max_seconds, 1e-3)),
                      "rendering: " + std::to_string(done) + " of up to " + std::to_string(samples) + " samples");
        seconds_per_sample = (rendering_for() - pass_start) / pass;
        if (settings.adaptive && done >= fewest && done < samples) {
            // A block stops when even its noisiest pixel is smooth enough: the error of its mean
            // brightness, relative to that brightness (dark areas count as a little bright, so
            // their few remaining speckles do not keep them going forever).
            bool any = false;
            for (int by = 0; by < blocks_y; ++by) {
                for (int bx = 0; bx < blocks_x; ++bx) {
                    std::uint8_t& a = active[static_cast<std::size_t>(by) * static_cast<std::size_t>(blocks_x) + static_cast<std::size_t>(bx)];
                    if (!a) continue;
                    float worst = 0.0f;
                    for (int y = by * kAdaptiveBlock; y < std::min((by + 1) * kAdaptiveBlock, height); ++y) {
                        for (int x = bx * kAdaptiveBlock; x < std::min((bx + 1) * kAdaptiveBlock, width); ++x) {
                            const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
                            const float n = static_cast<float>(taken[i]);
                            const float mean = luminance(sum[i]) / n;
                            const float error = std::sqrt(std::max(0.0f, sum_squares[i] / n - mean * mean) / n);
                            worst = std::max(worst, error / (mean + 0.1f));
                        }
                    }
                    if (worst < kAdaptiveNoise) a = 0;
                    any = any || a;
                }
            }
            if (!any) break;
        }
    }

    // Averages, and the noise left in each pixel's average.
    double total_samples = 0.0;
    detail::DenoiseInput input;
    input.width = width;
    input.height = height;
    input.samples = done;
    input.threads = static_cast<int>(threads);
    input.color.resize(pixels);
    input.variance.resize(pixels);
    input.albedo.resize(pixels);
    input.normal.resize(pixels);
    input.depth.resize(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        const float n = static_cast<float>(std::max(taken[i], 1));
        total_samples += taken[i];
        input.color[i] = sum[i] / n;
        const float mean = luminance(input.color[i]);
        input.variance[i] = std::max(0.0f, sum_squares[i] / n - mean * mean) / n;
        if (through[i] > 0) {
            const float t = static_cast<float>(through[i]);
            input.albedo[i] = through_albedo[i] / t;
            input.depth[i] = through_depth[i] / t;
            normal[i] = through_normal[i];
        } else {
            input.albedo[i] = albedo[i] / n;
            input.depth[i] = depth[i] / n;
        }
        const float length = glm::length(normal[i]);
        input.normal[i] = length > 0.0f ? normal[i] / length : glm::vec3(0.0f);
    }
    RenderResult result;
    std::vector<glm::vec3> image;
    if (settings.denoise && done > 0) {
        if (std::optional<detail::OidnResult> smooth = detail::denoise_with_oidn(input, result.denoiser_note)) {
            image = std::move(smooth->image);
            result.denoiser = "Open Image Denoise " + smooth->version;
        } else if (image = detail::denoise_with_network(input); !image.empty()) {
            result.denoiser = "built-in";
        } else {
            image = detail::denoise(input);
            result.denoiser = "built-in, simple";
        }
    } else {
        image = input.color;
    }
    result.width = width;
    result.height = height;
    result.samples = done;
    result.average_samples = pixels > 0 ? total_samples / static_cast<double>(pixels) : 0.0;
    result.out_of_time = out_of_time;
    result.denoised = settings.denoise;
    result.triangles = tracer.triangles();
    result.focus_distance = focus;
    result.motion_steps = static_cast<int>(slices.size());
    result.moving_objects = tracer.moving();
    for (const View& v : views) {
        result.camera_moves = result.camera_moves || glm::length(v.eye - views[0].eye) > 1e-6f ||
                              glm::length(v.basis[0] - views[0].basis[0]) + glm::length(v.basis[1] - views[0].basis[1]) > 1e-6f;
    }
    if (gpu) result.device = gpu->device();
    result.gpu_note = gpu_note;
    if (settings.keep_linear) result.linear = image;
    detail::add_bloom(image, width, height, rest_scene.environment().bloom, rest_scene.environment().exposure);
    result.rgb.resize(pixels * 3);
    for (std::size_t i = 0; i < pixels; ++i) {
        const glm::vec3 c = display_color(image[i], rest_scene.environment().view_transform, rest_scene.environment().exposure);
        for (int k = 0; k < 3; ++k) {
            result.rgb[i * 3 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(std::lround(c[k] * 255.0f));
        }
    }
    result.seconds = rendering_for();
    return result;
}

}  // namespace shapeword::render
