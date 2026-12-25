#include "shapeword/ops/material_graph.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/ops/pattern.hpp"

namespace shapeword::ops {
namespace {

using json = nlohmann::json;
using Step = MaterialGraph::Step;

constexpr int kMaxSteps = 256;
constexpr int kMaxRegisters = 128;
constexpr int kMaxStops = 32;

// ---------------------------------------------------------------------------------------------
// The node functions. The viewer's shader (src/viewer/src/material_graph_glsl.hpp) and the path
// tracer's on the graphics card (src/render/shaders/trace.comp) repeat them: change all three together.

std::uint32_t hash4(std::uint32_t x, std::uint32_t y, std::uint32_t z, std::uint32_t seed) {
    std::uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu ^ seed * 0x165667b1u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

float to01(std::uint32_t h) {
    return static_cast<float>(h & 0xffffffu) / 16777215.0f;
}

int wrap(int c, int period) {
    if (period <= 0) return c;
    const int m = c % period;
    return m < 0 ? m + period : m;
}

float gradient_dot(std::uint32_t h, const glm::vec3& f) {
    const std::uint32_t k = h & 15u;
    const float u = k < 8u ? f.x : f.y;
    const float v = k < 4u ? f.y : (k == 12u || k == 14u ? f.x : f.z);
    return ((k & 1u) != 0u ? -u : u) + ((k & 2u) != 0u ? -v : v);
}

// Perlin's gradient noise, about -1..1; the lattice wraps every `period` cells on an axis where it is
// above 0, so it tiles.
float perlin(const glm::vec3& p, const glm::ivec3& period, std::uint32_t seed) {
    const glm::vec3 i = glm::floor(p);
    const glm::vec3 f = p - i;
    const glm::vec3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    const glm::ivec3 c(static_cast<int>(i.x), static_cast<int>(i.y), static_cast<int>(i.z));
    float corner[8];
    for (int k = 0; k < 8; ++k) {
        const int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        const std::uint32_t h = hash4(static_cast<std::uint32_t>(wrap(c.x + dx, period.x)), static_cast<std::uint32_t>(wrap(c.y + dy, period.y)),
                                      static_cast<std::uint32_t>(wrap(c.z + dz, period.z)), seed);
        corner[k] = gradient_dot(h, f - glm::vec3(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz)));
    }
    const float x0 = glm::mix(corner[0], corner[1], u.x), x1 = glm::mix(corner[2], corner[3], u.x);
    const float x2 = glm::mix(corner[4], corner[5], u.x), x3 = glm::mix(corner[6], corner[7], u.x);
    return glm::mix(glm::mix(x0, x1, u.y), glm::mix(x2, x3, u.y), u.z);
}

// Fractal noise 0..1: `detail` octaves (a fraction blends the last in), each twice as fine and
// `roughness` as strong as the one before.
float fractal(const glm::vec3& p, float detail, float roughness, const glm::ivec3& period, std::uint32_t seed) {
    const float d = std::clamp(detail, 0.0f, 15.0f);
    const int n = static_cast<int>(std::floor(d));
    const float rest = d - static_cast<float>(n);
    float sum = 0.0f, amplitude = 1.0f, total = 0.0f, scale = 1.0f;
    glm::ivec3 per = period;
    for (int o = 0; o <= n; ++o) {
        sum += amplitude * perlin(p * scale, per, seed + static_cast<std::uint32_t>(o));
        total += amplitude;
        amplitude *= std::clamp(roughness, 0.0f, 1.0f);
        scale *= 2.0f;
        per *= 2;
    }
    float value = sum / total;
    if (rest > 0.0f) {
        const float next = amplitude * perlin(p * scale, per, seed + static_cast<std::uint32_t>(n + 1));
        value = glm::mix(value, (sum + next) / (total + amplitude), rest);
    }
    return 0.5f + 0.5f * value;
}

glm::ivec3 periods(const glm::vec3& scale, bool periodic) {
    if (!periodic) return glm::ivec3(0);
    return glm::ivec3(static_cast<int>(scale.x), static_cast<int>(scale.y), 0);
}

glm::vec3 random3(const glm::ivec3& c, std::uint32_t seed) {
    const auto x = static_cast<std::uint32_t>(c.x), y = static_cast<std::uint32_t>(c.y), z = static_cast<std::uint32_t>(c.z);
    return {to01(hash4(x, y, z, seed)), to01(hash4(x, y, z, seed + 1u)), to01(hash4(x, y, z, seed + 2u))};
}

float luminance(const glm::vec3& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

glm::vec3 rgb_to_hsv(const glm::vec3& c) {
    const float mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b});
    const float delta = mx - mn;
    float h = 0.0f;
    const float s = mx > 0.0f ? delta / mx : 0.0f;
    if (delta > 0.0f) {
        if (mx == c.r) {
            h = (c.g - c.b) / delta;
        } else if (mx == c.g) {
            h = 2.0f + (c.b - c.r) / delta;
        } else {
            h = 4.0f + (c.r - c.g) / delta;
        }
        h /= 6.0f;
        if (h < 0.0f) h += 1.0f;
    }
    return {h, s, mx};
}

glm::vec3 hsv_to_rgb(const glm::vec3& hsv) {
    const float h = (hsv.x - std::floor(hsv.x)) * 6.0f, s = hsv.y, v = hsv.z;
    const glm::vec3 k = glm::clamp(glm::abs(glm::mod(glm::vec3(h) + glm::vec3(0.0f, 4.0f, 2.0f), 6.0f) - 3.0f) - 1.0f, 0.0f, 1.0f);
    return v * glm::mix(glm::vec3(1.0f), k, s);
}

float safe_divide(float a, float b) {
    return b != 0.0f ? a / b : 0.0f;
}

float safe_power(float a, float b) {
    if (a >= 0.0f) return std::pow(a, b);
    if (b == std::floor(b)) return std::pow(a, b);
    return 0.0f;
}

float math1(int op, float a, float b, float c) {
    switch (op) {
        case 0: return a + b;
        case 1: return a - b;
        case 2: return a * b;
        case 3: return safe_divide(a, b);
        case 4: return a * b + c;
        case 5: return safe_power(a, b);
        case 6: return a > 0.0f && b > 0.0f && b != 1.0f ? std::log(a) / std::log(b) : 0.0f;
        case 7: return a > 0.0f ? std::sqrt(a) : 0.0f;
        case 8: return std::abs(a);
        case 9: return std::min(a, b);
        case 10: return std::max(a, b);
        case 11: return a < b ? 1.0f : 0.0f;
        case 12: return a > b ? 1.0f : 0.0f;
        case 13: return a > 0.0f ? 1.0f : (a < 0.0f ? -1.0f : 0.0f);
        case 14: return std::floor(a + 0.5f);
        case 15: return std::floor(a);
        case 16: return std::ceil(a);
        case 17: return a - std::floor(a);
        case 18: return b != 0.0f ? a - b * std::floor(a / b) : 0.0f;  // floored, as Blender's "floored modulo"
        case 19: return b != 0.0f ? std::floor(a / b) * b : 0.0f;
        case 20: return std::sin(a);
        case 21: return std::cos(a);
        case 22: return glm::smoothstep(b, c, a);
    }
    return 0.0f;
}

enum MathOp {
    kAdd, kSubtract, kMultiply, kDivide, kMultiplyAdd, kPower, kLogarithm, kSqrt, kAbsolute, kMinimum, kMaximum, kLessThan,
    kGreaterThan, kSign, kRound, kFloor, kCeil, kFraction, kModulo, kSnap, kSine, kCosine, kSmoothstep,
    kDot = 100, kCross, kLength, kDistance, kNormalize,
};

glm::vec3 blend(int mode, float f, const glm::vec3& a, const glm::vec3& b) {
    switch (mode) {
        case 0: return glm::mix(a, b, f);
        case 1: return glm::mix(a, a * b, f);
        case 2: return a + b * f;
        case 3: return a - b * f;
        case 4: return glm::vec3(1.0f) - (glm::vec3(1.0f - f) + f * (glm::vec3(1.0f) - b)) * (glm::vec3(1.0f) - a);
        case 5: {
            glm::vec3 r;
            for (int k = 0; k < 3; ++k) {
                r[k] = a[k] < 0.5f ? a[k] * (1.0f - f + 2.0f * f * b[k]) : 1.0f - (1.0f - f + 2.0f * f * (1.0f - b[k])) * (1.0f - a[k]);
            }
            return r;
        }
        case 6: return glm::mix(a, glm::min(a, b), f);
        case 7: return glm::mix(a, glm::max(a, b), f);
        case 8: return glm::mix(a, glm::abs(a - b), f);
        case 9: {
            glm::vec3 r;
            for (int k = 0; k < 3; ++k) r[k] = b[k] != 0.0f ? glm::mix(a[k], a[k] / b[k], f) : a[k];
            return r;
        }
    }
    return a;
}

glm::mat3 euler_degrees(const glm::vec3& degrees) {
    const glm::vec3 r = glm::radians(degrees);
    const float cx = std::cos(r.x), sx = std::sin(r.x), cy = std::cos(r.y), sy = std::sin(r.y), cz = std::cos(r.z), sz = std::sin(r.z);
    const glm::mat3 rx(1, 0, 0, 0, cx, sx, 0, -sx, cx);
    const glm::mat3 ry(cy, 0, -sy, 0, 1, 0, sy, 0, cy);
    const glm::mat3 rz(cz, sz, 0, -sz, cz, 0, 0, 0, 1);
    return rz * ry * rx;
}

float fract(float x) {
    return x - std::floor(x);
}

void run(const MaterialGraph& g, glm::vec3* r) {
    for (const Step& s : g.steps) {
        const glm::vec3& a = r[s.in[0]];
        const glm::vec3& b = r[s.in[1]];
        const glm::vec3& c = r[s.in[2]];
        const glm::vec3& d = r[s.in[3]];
        glm::vec3* out = r + s.out;
        switch (static_cast<GraphOp>(s.op)) {
            case GraphOp::Constant:
                out[0] = glm::vec3(s.value[0], s.value[1], s.value[2]);
                break;
            case GraphOp::Convert:
                out[0] = glm::vec3(s.mode[0] == 0 ? luminance(a) : (a.x + a.y + a.z) / 3.0f);
                break;
            case GraphOp::Noise: {
                // in: vector, scale, detail, roughness, distortion; mode: seed, bit 0 periodic, bit 1 color
                const bool periodic = (s.mode[1] & 1) != 0;
                const float scale = periodic ? std::max(1.0f, std::floor(b.x + 0.5f)) : b.x;
                const glm::ivec3 per = periods(glm::vec3(scale), periodic);
                glm::vec3 p = a * scale;
                const std::uint32_t seed = static_cast<std::uint32_t>(s.mode[0]);
                const float distortion = r[s.in[4]].x;
                if (distortion != 0.0f) {
                    p += distortion * glm::vec3(perlin(p, per, seed + 101u), perlin(p, per, seed + 102u), perlin(p, per, seed + 103u));
                }
                const float fac = fractal(p, c.x, d.x, per, seed);
                out[0] = glm::vec3(fac);
                if ((s.mode[1] & 2) != 0) {
                    out[1] = glm::vec3(fac, fractal(p, c.x, d.x, per, seed + 1000u), fractal(p, c.x, d.x, per, seed + 2000u));
                } else {
                    out[1] = glm::vec3(fac);
                }
                break;
            }
            case GraphOp::Voronoi: {
                // in: vector, scale, randomness; mode: seed, bit 0 periodic, bits 1-2 feature
                const bool periodic = (s.mode[1] & 1) != 0;
                const int feature = (s.mode[1] >> 1) & 3;
                const float scale = periodic ? std::max(1.0f, std::floor(b.x + 0.5f)) : b.x;
                const glm::ivec3 per = periods(glm::vec3(scale), periodic);
                const glm::vec3 p = a * scale;
                const glm::vec3 cell = glm::floor(p);
                const glm::vec3 f = p - cell;
                const glm::ivec3 ci(static_cast<int>(cell.x), static_cast<int>(cell.y), static_cast<int>(cell.z));
                const std::uint32_t seed = static_cast<std::uint32_t>(s.mode[0]);
                const float randomness = std::clamp(c.x, 0.0f, 1.0f);
                float f1 = 1e9f, f2 = 1e9f;
                glm::ivec3 nearest(0);
                for (int dz = -1; dz <= 1; ++dz) {
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            const glm::ivec3 w(wrap(ci.x + dx, per.x), wrap(ci.y + dy, per.y), wrap(ci.z + dz, per.z));
                            const glm::vec3 point = glm::vec3(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz)) + randomness * random3(w, seed);
                            const float dist = glm::length(point - f);
                            if (dist < f1) {
                                f2 = f1;
                                f1 = dist;
                                nearest = w;
                            } else if (dist < f2) {
                                f2 = dist;
                            }
                        }
                    }
                }
                out[0] = glm::vec3(feature == 0 ? f1 : feature == 1 ? f2 : f2 - f1);
                out[1] = random3(nearest, seed + 7u);
                break;
            }
            case GraphOp::Wave: {
                // in: vector, scale, distortion, detail; mode: 0 bands 1 rings, axis | profile << 4
                const glm::vec3 p = a * b.x;
                const int axis = s.mode[1] & 3, profile = (s.mode[1] >> 4) & 3;
                float n = s.mode[0] == 0 ? (axis == 3 ? (p.x + p.y + p.z) / 3.0f : p[axis]) : glm::length(p);
                if (c.x != 0.0f) n += c.x * (fractal(p, d.x, 0.5f, glm::ivec3(0), 9u) * 2.0f - 1.0f);
                float fac;
                if (profile == 0) {
                    fac = 0.5f + 0.5f * std::sin(glm::two_pi<float>() * n - glm::half_pi<float>());
                } else if (profile == 1) {
                    fac = fract(n);
                } else {
                    fac = 1.0f - std::abs(fract(n) * 2.0f - 1.0f);
                }
                out[0] = glm::vec3(fac);
                break;
            }
            case GraphOp::Gradient: {
                // in: vector; mode: kind, axis
                const int axis = s.mode[1];
                const float x = a[axis], y = a[(axis + 1) % 3];
                float t = 0.0f;
                switch (s.mode[0]) {
                    case 0: t = x; break;
                    case 1: t = std::max(x, 0.0f) * std::max(x, 0.0f); break;
                    case 2: { const float q = std::clamp(x, 0.0f, 1.0f); t = q * q * (3.0f - 2.0f * q); break; }
                    case 3: t = (x + y) * 0.5f; break;
                    case 4: t = std::max(1.0f - glm::length(a), 0.0f); break;
                    case 5: t = std::atan2(y, x) / glm::two_pi<float>() + 0.5f; break;
                }
                out[0] = glm::vec3(std::clamp(t, 0.0f, 1.0f));
                break;
            }
            case GraphOp::Checker: {
                // in: vector, scale, color1, color2
                const glm::vec3 p = glm::floor(a * b.x);
                const int sum = static_cast<int>(p.x) + static_cast<int>(p.y) + static_cast<int>(p.z);
                const bool first = (sum & 1) == 0;
                out[0] = first ? c : d;
                out[1] = glm::vec3(first ? 1.0f : 0.0f);
                break;
            }
            case GraphOp::Pattern: {
                // in: vector, scale, color1, color2; mode: Pattern
                const glm::vec3 p = a * b.x;
                const auto kind = static_cast<Pattern>(s.mode[0]);
                const glm::vec2 w = pattern_weights(kind, p.x, p.y);
                out[0] = glm::clamp(w.x * c + w.y * d, 0.0f, 1.0f);
                out[1] = glm::vec3(pattern_height(kind, p.x, p.y));
                break;
            }
            case GraphOp::Ramp: {
                // in: fac; mode: first stop, stop count | interpolation << 8
                const int first = s.mode[0], count = s.mode[1] & 0xff, interpolation = s.mode[1] >> 8;
                const float t = a.x;
                const glm::vec4* stop = g.data.data() + first;
                glm::vec3 color(stop[0].y, stop[0].z, stop[0].w);
                if (t >= stop[count - 1].x) {
                    color = glm::vec3(stop[count - 1].y, stop[count - 1].z, stop[count - 1].w);
                } else if (t > stop[0].x) {
                    for (int k = 1; k < count; ++k) {
                        if (t > stop[k].x) continue;
                        const glm::vec3 c0(stop[k - 1].y, stop[k - 1].z, stop[k - 1].w), c1(stop[k].y, stop[k].z, stop[k].w);
                        const float span = stop[k].x - stop[k - 1].x;
                        float f = span > 0.0f ? (t - stop[k - 1].x) / span : 1.0f;
                        if (interpolation == 1) f = 0.0f;
                        if (interpolation == 2) f = f * f * (3.0f - 2.0f * f);
                        color = glm::mix(c0, c1, f);
                        break;
                    }
                }
                out[0] = color;
                break;
            }
            case GraphOp::Mix: {
                // in: fac, a, b; mode: blend, clamp
                glm::vec3 v = blend(s.mode[0], std::clamp(a.x, 0.0f, 1.0f), b, c);
                if (s.mode[1] != 0) v = glm::clamp(v, 0.0f, 1.0f);
                out[0] = v;
                break;
            }
            case GraphOp::Math: {
                // in: a, b, c; mode: operation, clamp
                glm::vec3 v;
                switch (s.mode[0]) {
                    case kDot: v = glm::vec3(glm::dot(a, b)); break;
                    case kCross: v = glm::cross(a, b); break;
                    case kLength: v = glm::vec3(glm::length(a)); break;
                    case kDistance: v = glm::vec3(glm::distance(a, b)); break;
                    case kNormalize: { const float l = glm::length(a); v = l > 0.0f ? a / l : glm::vec3(0.0f); break; }
                    default:
                        for (int k = 0; k < 3; ++k) v[k] = math1(s.mode[0], a[k], b[k], c[k]);
                }
                if (s.mode[1] != 0) v = glm::clamp(v, 0.0f, 1.0f);
                out[0] = v;
                break;
            }
            case GraphOp::MapRange: {
                // in: value, from_min, from_max, to_min, to_max, steps; mode: kind, clamp
                const glm::vec3& to_min = r[s.in[3]];
                const glm::vec3& to_max = r[s.in[4]];
                glm::vec3 v;
                for (int k = 0; k < 3; ++k) {
                    const float span = c[k] - b[k];
                    float f = span != 0.0f ? (a[k] - b[k]) / span : 0.0f;
                    if (s.mode[0] == 1) {
                        const float steps = r[s.in[5]].x;
                        f = steps > 0.0f ? std::floor(f * (steps + 1.0f)) / steps : f;
                    } else if (s.mode[0] == 2) {
                        f = std::clamp(f, 0.0f, 1.0f);
                        f = f * f * (3.0f - 2.0f * f);
                    } else if (s.mode[0] == 3) {
                        f = std::clamp(f, 0.0f, 1.0f);
                        f = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
                    }
                    v[k] = to_min[k] + f * (to_max[k] - to_min[k]);
                    if (s.mode[1] != 0) v[k] = std::clamp(v[k], std::min(to_min[k], to_max[k]), std::max(to_min[k], to_max[k]));
                }
                out[0] = v;
                break;
            }
            case GraphOp::Separate:
                out[0] = glm::vec3(a.x);
                out[1] = glm::vec3(a.y);
                out[2] = glm::vec3(a.z);
                break;
            case GraphOp::Combine:
                out[0] = glm::vec3(a.x, b.x, c.x);
                break;
            case GraphOp::Hsv: {
                // in: color, hue, saturation, value, fac
                glm::vec3 hsv = rgb_to_hsv(a);
                hsv.x += b.x - 0.5f;
                hsv.y = std::clamp(hsv.y * c.x, 0.0f, 1.0f);
                hsv.z *= d.x;
                out[0] = glm::mix(a, hsv_to_rgb(hsv), std::clamp(r[s.in[4]].x, 0.0f, 1.0f));
                break;
            }
            case GraphOp::Invert:
                // in: color, fac
                out[0] = glm::mix(a, glm::vec3(1.0f) - a, std::clamp(b.x, 0.0f, 1.0f));
                break;
            case GraphOp::Mapping:
                // in: vector, location, rotation (degrees), scale
                out[0] = euler_degrees(c) * (a * d) + b;
                break;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The compiler.

enum class Kind { Float, Color, Vector };

struct InputSpec {
    const char* name;
    Kind kind;
    float fallback[3];  // when not given (a vector input falls back to the graph's coordinates)
};

struct OutputSpec {
    const char* name;
    Kind kind;
};

struct NodeSpec {
    const char* type;
    GraphOp op;
    std::vector<InputSpec> inputs;
    std::vector<OutputSpec> outputs;
    const char* about;
    std::vector<std::pair<const char*, std::vector<const char*>>> choices;  // option name, values (first is the default)
};

const std::vector<NodeSpec>& node_specs() {
    static const std::vector<NodeSpec> specs = {
        {"coordinates", GraphOp::Constant, {},
         {{"coordinates", Kind::Vector}, {"object", Kind::Vector}, {"world", Kind::Vector}, {"normal", Kind::Vector}, {"uv", Kind::Vector}},
         "the point being shaded: the graph's own coordinates, the object's frame and the world's in meters, the world normal, the mesh's uv", {}},
        {"value", GraphOp::Constant, {{"value", Kind::Float, {0, 0, 0}}}, {{"value", Kind::Float}}, "a number", {}},
        {"color", GraphOp::Constant, {{"color", Kind::Color, {0.5f, 0.5f, 0.5f}}}, {{"color", Kind::Color}}, "a color", {}},
        {"noise", GraphOp::Noise,
         {{"vector", Kind::Vector, {}}, {"scale", Kind::Float, {5, 5, 5}}, {"detail", Kind::Float, {2, 2, 2}}, {"roughness", Kind::Float, {0.5f, 0.5f, 0.5f}},
          {"distortion", Kind::Float, {0, 0, 0}}},
         {{"fac", Kind::Float}, {"color", Kind::Color}},
         "fractal Perlin noise 0..1 (fac) and three of it as a color; scale = features per unit, detail = octaves (0..15), roughness = each octave's strength", {{"seed", {}}}},
        {"voronoi", GraphOp::Voronoi, {{"vector", Kind::Vector, {}}, {"scale", Kind::Float, {5, 5, 5}}, {"randomness", Kind::Float, {1, 1, 1}}},
         {{"distance", Kind::Float}, {"color", Kind::Color}},
         "cells: distance to the nearest cell's point (or the second nearest, or to the edge between them) and a random color per cell",
         {{"feature", {"f1", "f2", "edge"}}, {"seed", {}}}},
        {"wave", GraphOp::Wave, {{"vector", Kind::Vector, {}}, {"scale", Kind::Float, {5, 5, 5}}, {"distortion", Kind::Float, {0, 0, 0}}, {"detail", Kind::Float, {2, 2, 2}}},
         {{"fac", Kind::Float}}, "bands or rings, `scale` per unit, wavered by noise (distortion)",
         {{"kind", {"bands", "rings"}}, {"axis", {"x", "y", "z", "diagonal"}}, {"profile", {"sine", "saw", "triangle"}}}},
        {"gradient", GraphOp::Gradient, {{"vector", Kind::Vector, {}}}, {{"fac", Kind::Float}},
         "0..1 along an axis: linear, quadratic, easing, diagonal, spherical (1 at the origin to 0 at 1 m) or radial (around the axis)",
         {{"kind", {"linear", "quadratic", "easing", "diagonal", "spherical", "radial"}}, {"axis", {"x", "y", "z"}}}},
        {"checker", GraphOp::Checker,
         {{"vector", Kind::Vector, {}}, {"scale", Kind::Float, {5, 5, 5}}, {"color1", Kind::Color, {0.8f, 0.8f, 0.8f}}, {"color2", Kind::Color, {0.2f, 0.2f, 0.2f}}},
         {{"color", Kind::Color}, {"fac", Kind::Float}}, "a 3D checkerboard, `scale` squares per unit", {}},
        {"pattern", GraphOp::Pattern,
         {{"vector", Kind::Vector, {}}, {"scale", Kind::Float, {1, 1, 1}}, {"color1", Kind::Color, {0.5f, 0.5f, 0.5f}}, {"color2", Kind::Color, {0.1f, 0.1f, 0.1f}}},
         {{"color", Kind::Color}, {"height", Kind::Float}},
         "the material patterns, one repeat per unit (x, y of the vector): color1 the main color, color2 the mortar, grout, grain or veins; height 1 on top, 0 in the grooves",
         {{"pattern", {"bricks", "tiles", "wood", "marble", "noise", "checker", "stripes", "timber", "grass"}}}},
        {"color_ramp", GraphOp::Ramp, {{"fac", Kind::Float, {0.5f, 0.5f, 0.5f}}}, {{"color", Kind::Color}},
         "maps 0..1 to colors: stops [[position, color], ...] (2 to 32)", {{"interpolation", {"linear", "constant", "ease"}}}},
        {"mix", GraphOp::Mix, {{"fac", Kind::Float, {0.5f, 0.5f, 0.5f}}, {"a", Kind::Color, {0.5f, 0.5f, 0.5f}}, {"b", Kind::Color, {0.5f, 0.5f, 0.5f}}},
         {{"result", Kind::Color}}, "blends b over a by fac; works for numbers too",
         {{"blend", {"mix", "multiply", "add", "subtract", "screen", "overlay", "darken", "lighten", "difference", "divide"}}, {"clamp", {}}}},
        {"math", GraphOp::Math, {{"a", Kind::Vector, {0, 0, 0}}, {"b", Kind::Vector, {0, 0, 0}}, {"c", Kind::Vector, {0, 0, 0}}},
         {{"value", Kind::Vector}}, "math on numbers or per part of vectors and colors (smoothstep: of a between edges b and c)",
         {{"operation", {"add", "subtract", "multiply", "divide", "multiply_add", "power", "logarithm", "sqrt", "absolute", "minimum", "maximum",
                         "less_than", "greater_than", "sign", "round", "floor", "ceil", "fraction", "modulo", "snap", "sine", "cosine", "smoothstep",
                         "dot", "cross", "length", "distance", "normalize"}},
          {"clamp", {}}}},
        {"map_range", GraphOp::MapRange,
         {{"value", Kind::Vector, {0.5f, 0.5f, 0.5f}}, {"from_min", Kind::Vector, {0, 0, 0}}, {"from_max", Kind::Vector, {1, 1, 1}},
          {"to_min", Kind::Vector, {0, 0, 0}}, {"to_max", Kind::Vector, {1, 1, 1}}, {"steps", Kind::Float, {4, 4, 4}}},
         {{"result", Kind::Vector}}, "remaps value from [from_min, from_max] to [to_min, to_max]",
         {{"kind", {"linear", "stepped", "smoothstep", "smootherstep"}}, {"clamp", {}}}},
        {"separate", GraphOp::Separate, {{"vector", Kind::Vector, {0, 0, 0}}}, {{"x", Kind::Float}, {"y", Kind::Float}, {"z", Kind::Float}},
         "splits a vector or color into numbers (x, y, z are also r, g, b)", {}},
        {"combine", GraphOp::Combine, {{"x", Kind::Float, {0, 0, 0}}, {"y", Kind::Float, {0, 0, 0}}, {"z", Kind::Float, {0, 0, 0}}},
         {{"vector", Kind::Vector}}, "three numbers into a vector or color (r, g, b are also accepted as x, y, z)", {}},
        {"hsv", GraphOp::Hsv,
         {{"color", Kind::Color, {0.5f, 0.5f, 0.5f}}, {"hue", Kind::Float, {0.5f, 0.5f, 0.5f}}, {"saturation", Kind::Float, {1, 1, 1}},
          {"value", Kind::Float, {1, 1, 1}}, {"fac", Kind::Float, {1, 1, 1}}},
         {{"color", Kind::Color}}, "shifts hue (0.5 keeps it), scales saturation and value", {}},
        {"invert", GraphOp::Invert, {{"color", Kind::Color, {0, 0, 0}}, {"fac", Kind::Float, {1, 1, 1}}}, {{"color", Kind::Color}}, "1 - color", {}},
        {"mapping", GraphOp::Mapping,
         {{"vector", Kind::Vector, {}}, {"location", Kind::Vector, {0, 0, 0}}, {"rotation", Kind::Vector, {0, 0, 0}}, {"scale", Kind::Vector, {1, 1, 1}}},
         {{"vector", Kind::Vector}}, "scales, then turns (degrees, XYZ) and moves coordinates", {}},
    };
    return specs;
}

const NodeSpec* find_spec(std::string_view type) {
    for (const NodeSpec& spec : node_specs()) {
        if (type == spec.type) return &spec;
    }
    return nullptr;
}

std::string type_list() {
    std::string names;
    for (const NodeSpec& spec : node_specs()) names += (names.empty() ? "" : ", ") + std::string(spec.type);
    return names;
}

[[noreturn]] void fail(const std::string& message) {
    throw std::invalid_argument(message);
}

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

std::optional<glm::vec3> parse_color_string(const std::string& text) {
    if (text.size() != 7 || text[0] != '#') return std::nullopt;
    for (std::size_t i = 1; i < 7; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(text[i]))) return std::nullopt;
    }
    const unsigned long v = std::strtoul(text.c_str() + 1, nullptr, 16);
    return glm::vec3(srgb_to_linear(static_cast<float>((v >> 16) & 0xffu) / 255.0f), srgb_to_linear(static_cast<float>((v >> 8) & 0xffu) / 255.0f),
                     srgb_to_linear(static_cast<float>(v & 0xffu) / 255.0f));
}

std::optional<glm::vec3> constant_of(const json& value) {
    if (value.is_number()) return glm::vec3(value.get<float>());
    if (value.is_boolean()) return glm::vec3(value.get<bool>() ? 1.0f : 0.0f);
    if (value.is_array() && value.size() == 3 && value[0].is_number() && value[1].is_number() && value[2].is_number()) {
        return glm::vec3(value[0].get<float>(), value[1].get<float>(), value[2].get<float>());
    }
    if (value.is_string()) return parse_color_string(value.get<std::string>());
    return std::nullopt;
}

struct Compiler {
    MaterialGraph g;
    const json* nodes = nullptr;
    struct Compiled {
        int first = 0;
        const NodeSpec* spec = nullptr;
        std::vector<Kind> kinds;
    };
    std::map<std::string, Compiled> done;
    std::vector<std::string> path;  // nodes being compiled, for finding loops
    std::map<std::array<float, 3>, int> constants;

    int new_registers(int count) {
        const int first = g.registers;
        if (first + count > kMaxRegisters) fail("the graph is too big (more than " + std::to_string(kMaxRegisters) + " values)");
        g.registers = static_cast<std::uint16_t>(first + count);
        return first;
    }

    Step& add_step(GraphOp op, int out) {
        if (static_cast<int>(g.steps.size()) >= kMaxSteps) fail("the graph is too big (more than " + std::to_string(kMaxSteps) + " steps)");
        Step& s = g.steps.emplace_back();
        s.op = static_cast<std::uint16_t>(op);
        s.out = static_cast<std::uint16_t>(out);
        return s;
    }

    int constant(const glm::vec3& v) {
        const std::array<float, 3> key{v.x, v.y, v.z};
        if (auto it = constants.find(key); it != constants.end()) return it->second;
        const int reg = new_registers(1);
        Step& s = add_step(GraphOp::Constant, reg);
        s.value[0] = v.x;
        s.value[1] = v.y;
        s.value[2] = v.z;
        constants.emplace(key, reg);
        return reg;
    }

    void use_input(int reg) {
        if (reg < MaterialGraph::kFirstFree) g.inputs_used |= 1u << reg;
    }

    // A register holding `value` for an input of `kind`; `where` names it in messages.
    int resolve(const json& value, Kind kind, const std::string& where) {
        if (auto c = constant_of(value)) {
            if (value.is_array() && kind == Kind::Float) fail(where + " takes a number, not three");
            return constant(*c);
        }
        if (!value.is_string()) fail(where + " must be a number, a color (\"#rrggbb\" or [r, g, b]) or the name of a node");
        const std::string text = value.get<std::string>();
        const auto dot = text.find('.');
        const std::string node = text.substr(0, dot);
        const std::string output = dot == std::string::npos ? "" : text.substr(dot + 1);
        const Compiled& c = compile_node(node, where);
        int index = 0;
        if (!output.empty()) {
            index = -1;
            for (std::size_t k = 0; k < c.spec->outputs.size(); ++k) {
                if (output == c.spec->outputs[k].name) index = static_cast<int>(k);
            }
            if (c.spec->op == GraphOp::Separate && index < 0) {
                if (output == "r") index = 0;
                if (output == "g") index = 1;
                if (output == "b") index = 2;
            }
            if (index < 0) {
                std::string names;
                for (const OutputSpec& o : c.spec->outputs) names += (names.empty() ? "" : ", ") + std::string(o.name);
                fail(where + ": node '" + node + "' (" + c.spec->type + ") has no output '" + output + "' (it has " + names + ")");
            }
        }
        const int reg = c.first + index;
        use_input(reg);
        const Kind from = c.kinds[static_cast<std::size_t>(index)];
        if (kind == Kind::Float && from != Kind::Float) {
            const int converted = new_registers(1);
            Step& s = add_step(GraphOp::Convert, converted);
            s.in[0] = static_cast<std::uint16_t>(reg);
            s.mode[0] = from == Kind::Color ? 0 : 1;
            return converted;
        }
        return reg;
    }

    static int choice(const json& node, const char* option, const std::vector<const char*>& values, const std::string& where) {
        if (!node.contains(option)) return 0;
        const json& v = node.at(option);
        if (!v.is_string()) fail(where + ": '" + option + "' must be a string");
        const std::string text = v.get<std::string>();
        for (std::size_t k = 0; k < values.size(); ++k) {
            if (text == values[k]) return static_cast<int>(k);
        }
        std::string names;
        for (const char* n : values) names += (names.empty() ? "" : ", ") + std::string(n);
        fail(where + ": '" + option + "' must be one of " + names);
    }

    static bool flag(const json& node, const char* option, const std::string& where) {
        if (!node.contains(option)) return false;
        if (!node.at(option).is_boolean()) fail(where + ": '" + option + "' must be true or false");
        return node.at(option).get<bool>();
    }

    const Compiled& compile_node(const std::string& name, const std::string& from) {
        if (auto it = done.find(name); it != done.end()) return it->second;
        if (std::find(path.begin(), path.end(), name) != path.end()) {
            std::string loop;
            for (const std::string& p : path) loop += p + " -> ";
            fail("the nodes feed each other in a loop: " + loop + name);
        }
        if (!nodes->contains(name)) {
            std::string known;
            for (auto it = nodes->begin(); it != nodes->end(); ++it) known += (known.empty() ? "" : ", ") + it.key();
            fail(from + " names node '" + name + "', which is not in 'nodes'" + (known.empty() ? "" : " (they are " + known + ")"));
        }
        const json& node = nodes->at(name);
        const std::string where = "node '" + name + "'";
        if (!node.is_object()) fail(where + " must be an object with a 'type'");
        if (!node.contains("type") || !node.at("type").is_string()) fail(where + " needs a 'type' (" + type_list() + ")");
        const std::string type = node.at("type").get<std::string>();
        const NodeSpec* spec = find_spec(type);
        if (spec == nullptr) fail(where + ": unknown type '" + type + "' (types: " + type_list() + ")");
        // Every key must be known: a misspelled input would otherwise be quietly left at its default.
        for (auto it = node.begin(); it != node.end(); ++it) {
            const std::string& key = it.key();
            if (key == "type" || key == "stops") continue;
            bool known = false;
            for (const InputSpec& in : spec->inputs) known = known || key == in.name;
            for (const auto& [option, values] : spec->choices) known = known || key == option;
            if (spec->op == GraphOp::Combine && (key == "r" || key == "g" || key == "b")) known = true;
            if (!known) {
                std::string names;
                for (const InputSpec& in : spec->inputs) names += (names.empty() ? "" : ", ") + std::string(in.name);
                for (const auto& [option, values] : spec->choices) names += (names.empty() ? "" : ", ") + std::string(option);
                fail(where + " (" + type + "): unknown input '" + key + "'" + (names.empty() ? "" : " (it takes " + names + ")"));
            }
        }
        if (type == "color_ramp" && !node.contains("stops")) fail(where + " (color_ramp) needs 'stops': [[position, color], ...]");
        if (type != "color_ramp" && node.contains("stops")) fail(where + " (" + type + "): unknown input 'stops'");
        path.push_back(name);

        Compiled c;
        c.spec = spec;
        for (const OutputSpec& o : spec->outputs) c.kinds.push_back(o.kind);

        if (type == "coordinates") {
            c.first = MaterialGraph::kCoordinates;
        } else if (type == "value" || type == "color") {
            const InputSpec& in = spec->inputs[0];
            c.first = node.contains(in.name) ? resolve(node.at(in.name), in.kind, where + " '" + in.name + "'")
                                             : constant(glm::vec3(in.fallback[0], in.fallback[1], in.fallback[2]));
        } else {
            std::uint16_t regs[6] = {0, 0, 0, 0, 0, 0};
            std::vector<Kind> given;
            for (std::size_t k = 0; k < spec->inputs.size(); ++k) {
                const InputSpec& in = spec->inputs[k];
                const char* key = in.name;
                if (spec->op == GraphOp::Combine && !node.contains(key)) key = k == 0 ? "r" : k == 1 ? "g" : "b";
                int reg;
                Kind kind = in.kind;
                if (node.contains(key)) {
                    const json& v = node.at(key);
                    reg = resolve(v, in.kind, where + " '" + in.name + "'");
                    if (v.is_string() && !constant_of(v)) {
                        const auto dot = v.get<std::string>().find('.');
                        const std::string target = v.get<std::string>().substr(0, dot);
                        const Compiled& t = done.at(target);
                        int index = 0;
                        if (dot != std::string::npos) {
                            const std::string out = v.get<std::string>().substr(dot + 1);
                            for (std::size_t o = 0; o < t.spec->outputs.size(); ++o) {
                                if (out == t.spec->outputs[o].name) index = static_cast<int>(o);
                            }
                        }
                        kind = in.kind == Kind::Float ? Kind::Float : t.kinds[static_cast<std::size_t>(index)];
                    } else if (constant_of(v) && !v.is_array() && !v.is_string()) {
                        kind = Kind::Float;
                    }
                } else if (in.kind == Kind::Vector && spec->op != GraphOp::Math && spec->op != GraphOp::MapRange && spec->op != GraphOp::Separate &&
                           spec->op != GraphOp::Mapping) {
                    reg = MaterialGraph::kCoordinates;
                    use_input(reg);
                } else if (spec->op == GraphOp::Mapping && k == 0) {
                    reg = MaterialGraph::kCoordinates;
                    use_input(reg);
                } else {
                    reg = constant(glm::vec3(in.fallback[0], in.fallback[1], in.fallback[2]));
                    kind = in.kind == Kind::Vector ? Kind::Float : in.kind;
                }
                regs[k] = static_cast<std::uint16_t>(reg);
                given.push_back(kind);
            }
            c.first = new_registers(static_cast<int>(spec->outputs.size()));
            Step& s = add_step(spec->op, c.first);
            for (int k = 0; k < 6; ++k) s.in[k] = regs[k];
            int option = 0;
            for (const auto& [option_name, values] : spec->choices) {
                const std::string opt = option_name;
                if (opt == "seed") {
                    if (node.contains("seed")) {
                        if (!node.at("seed").is_number_integer()) fail(where + ": 'seed' must be a whole number");
                        s.mode[0] = static_cast<std::int32_t>(node.at("seed").get<std::int64_t>() & 0xffff) * 7919;
                    }
                    continue;
                }
                if (values.empty()) {  // a flag
                    if (opt == "clamp") s.mode[1] = flag(node, "clamp", where) ? 1 : 0;
                    continue;
                }
                const int value = choice(node, option_name, values, where);
                if (spec->op == GraphOp::Voronoi) s.mode[1] |= value << 1;
                if (spec->op == GraphOp::Wave) {
                    if (opt == "kind") s.mode[0] = value;
                    if (opt == "axis") s.mode[1] |= value;
                    if (opt == "profile") s.mode[1] |= value << 4;
                }
                if (spec->op == GraphOp::Gradient) s.mode[option] = value;
                if (spec->op == GraphOp::Mix || spec->op == GraphOp::MapRange) s.mode[0] = value;
                if (spec->op == GraphOp::Math) s.mode[0] = value <= kSmoothstep ? value : kDot + (value - kSmoothstep - 1);
                if (spec->op == GraphOp::Pattern) {
                    static constexpr Pattern kinds[] = {Pattern::Bricks, Pattern::Tiles, Pattern::Wood, Pattern::Marble, Pattern::Noise, Pattern::Checker, Pattern::Stripes, Pattern::Timber, Pattern::Grass};
                    s.mode[0] = static_cast<int>(kinds[value]);
                    if (kinds[value] == Pattern::Wood || kinds[value] == Pattern::Timber) g.grain = true;
                }
                if (spec->op == GraphOp::Ramp) s.mode[1] |= value << 8;
                ++option;
            }
            if (spec->op == GraphOp::Noise || spec->op == GraphOp::Voronoi) {
                // In box coordinates the features wrap with the repeat so tiles meet without a seam.
                if (g.coordinates == MaterialGraph::Coordinates::Box && s.in[0] == MaterialGraph::kCoordinates) s.mode[1] |= 1;
            }
            if (spec->op == GraphOp::Noise) s.mode[1] |= 2;  // the color output (cheap enough to always make)
            if (spec->op == GraphOp::Math) {
                const int op = s.mode[0];
                const bool to_number = op == kDot || op == kLength || op == kDistance;
                const bool all_numbers = std::all_of(given.begin(), given.end(), [](Kind k) { return k == Kind::Float; });
                c.kinds[0] = to_number || all_numbers ? Kind::Float : Kind::Vector;
            }
            if (spec->op == GraphOp::MapRange) {
                const bool all_numbers = std::all_of(given.begin(), given.begin() + 5, [](Kind k) { return k == Kind::Float; });
                c.kinds[0] = all_numbers ? Kind::Float : Kind::Vector;
            }
            if (spec->op == GraphOp::Mix && given[1] == Kind::Float && given[2] == Kind::Float) c.kinds[0] = Kind::Float;
            if (spec->op == GraphOp::Ramp) {
                const json& stops = node.at("stops");
                if (!stops.is_array() || stops.size() < 2 || stops.size() > kMaxStops) fail(where + ": 'stops' must be 2 to 32 [position, color] pairs");
                std::vector<glm::vec4> list;
                for (const json& stop : stops) {
                    if (!stop.is_array() || stop.size() != 2 || !stop[0].is_number()) fail(where + ": each stop must be [position, color]");
                    const auto color = constant_of(stop[1]);
                    if (!color) fail(where + ": a stop's color must be \"#rrggbb\", [r, g, b] or a number");
                    list.emplace_back(std::clamp(stop[0].get<float>(), 0.0f, 1.0f), color->r, color->g, color->b);
                }
                std::stable_sort(list.begin(), list.end(), [](const glm::vec4& a, const glm::vec4& b) { return a.x < b.x; });
                // `s` may have moved if steps grew: find it again.
                Step& ramp = g.steps.back();
                ramp.mode[0] = static_cast<std::int32_t>(g.data.size());
                ramp.mode[1] |= static_cast<std::int32_t>(list.size());
                g.data.insert(g.data.end(), list.begin(), list.end());
            }
        }
        path.pop_back();
        return done.emplace(name, std::move(c)).first->second;
    }
};

struct OutputChannel {
    const char* name;
    Kind kind;
    int MaterialGraph::* reg;
};

constexpr OutputChannel kChannels[] = {
    {"base_color", Kind::Color, &MaterialGraph::base_color}, {"roughness", Kind::Float, &MaterialGraph::roughness},
    {"metallic", Kind::Float, &MaterialGraph::metallic},     {"bump", Kind::Float, &MaterialGraph::height},
    {"emission", Kind::Color, &MaterialGraph::emission},     {"alpha", Kind::Float, &MaterialGraph::alpha},
};

// Outputs that can only be a plain number: material settings the graph carries.
constexpr const char* kSettings[] = {"bump_depth", "emission_strength", "transmission", "ior", "subsurface", "subsurface_radius",
                                     "alpha_cutoff"};

}  // namespace

void run_material_graph(const MaterialGraph& graph, glm::vec3* registers) {
    run(graph, registers);
}

std::shared_ptr<const MaterialGraph> compile_material_graph(const std::string& json_text) {
    json root;
    try {
        root = json::parse(json_text);
    } catch (const json::exception&) {
        fail("the graph is not valid JSON");
    }
    if (!root.is_object()) fail("the graph must be a JSON object with 'nodes' and 'output'");
    for (auto it = root.begin(); it != root.end(); ++it) {
        const std::string& key = it.key();
        if (key != "coordinates" && key != "scale" && key != "nodes" && key != "output" && key != "alpha_mode") {
            fail("unknown graph field '" + key + "' (fields: coordinates, scale, nodes, output, alpha_mode)");
        }
    }
    Compiler c;
    c.g.source = root.dump();
    if (root.contains("coordinates")) {
        const json& v = root.at("coordinates");
        const std::string text = v.is_string() ? v.get<std::string>() : "";
        if (text == "box") {
            c.g.coordinates = MaterialGraph::Coordinates::Box;
        } else if (text == "object") {
            c.g.coordinates = MaterialGraph::Coordinates::Object;
        } else if (text == "world") {
            c.g.coordinates = MaterialGraph::Coordinates::World;
        } else if (text == "uv") {
            c.g.coordinates = MaterialGraph::Coordinates::UV;
        } else {
            fail("'coordinates' must be box, object, world or uv");
        }
    }
    if (root.contains("scale")) {
        if (!root.at("scale").is_number() || !(root.at("scale").get<float>() > 0.0f)) fail("'scale' must be a number above 0 (meters per repeat)");
        c.g.scale = std::clamp(root.at("scale").get<float>(), 1e-4f, 1e4f);
    }
    static const json empty = json::object();
    const json& nodes = root.contains("nodes") ? root.at("nodes") : empty;
    if (!nodes.is_object()) fail("'nodes' must be an object of named nodes");
    c.nodes = &nodes;
    if (!root.contains("output") || !root.at("output").is_object()) fail("the graph needs an 'output' object (base_color, roughness, ...)");
    const json& output = root.at("output");
    for (auto it = output.begin(); it != output.end(); ++it) {
        const std::string& key = it.key();
        const OutputChannel* channel = nullptr;
        for (const OutputChannel& ch : kChannels) {
            if (key == ch.name) channel = &ch;
        }
        if (channel != nullptr) {
            const json& v = it.value();
            if (auto constant = constant_of(v)) {
                if (channel->kind == Kind::Float && v.is_array()) fail("output '" + key + "' takes a number");
                c.g.settings.push_back({key, *constant});
                continue;
            }
            const int reg = c.resolve(v, channel->kind, "output '" + key + "'");
            c.g.*(channel->reg) = reg;
            continue;
        }
        bool setting = false;
        for (const char* name : kSettings) setting = setting || key == name;
        if (!setting) {
            std::string names;
            for (const OutputChannel& ch : kChannels) names += (names.empty() ? "" : ", ") + std::string(ch.name);
            for (const char* name : kSettings) names += ", " + std::string(name);
            fail("unknown output '" + key + "' (outputs: " + names + ")");
        }
        if (!it.value().is_number()) fail("output '" + key + "' must be a number");
        c.g.settings.push_back({key, glm::vec3(it.value().get<float>())});
    }
    if (root.contains("alpha_mode")) {
        const json& v = root.at("alpha_mode");
        const std::string text = v.is_string() ? v.get<std::string>() : "";
        if (text != "opaque" && text != "mask" && text != "blend") fail("'alpha_mode' must be opaque, mask or blend");
        c.g.settings.push_back({"alpha_mode", glm::vec3(text == "opaque" ? 0.0f : text == "mask" ? 1.0f : 2.0f)});
    }
    // Nodes nothing reads are still checked, so a mistake in one does not go unnoticed.
    for (auto it = nodes.begin(); it != nodes.end(); ++it) c.compile_node(it.key(), "the graph");
    // Steps of nodes no output reads would run for nothing: keep only what the outputs need.
    {
        std::vector<bool> needed(c.g.registers, false);
        for (const OutputChannel& ch : kChannels) {
            const int reg = c.g.*(ch.reg);
            if (reg >= 0) needed[static_cast<std::size_t>(reg)] = true;
        }
        std::vector<bool> keep(c.g.steps.size(), false);
        for (std::size_t i = c.g.steps.size(); i-- > 0;) {
            const Step& s = c.g.steps[i];
            int outputs = 1;
            if (s.op == static_cast<std::uint16_t>(GraphOp::Noise) || s.op == static_cast<std::uint16_t>(GraphOp::Voronoi) ||
                s.op == static_cast<std::uint16_t>(GraphOp::Checker) || s.op == static_cast<std::uint16_t>(GraphOp::Pattern)) {
                outputs = 2;
            }
            if (s.op == static_cast<std::uint16_t>(GraphOp::Separate)) outputs = 3;
            bool used = false;
            for (int k = 0; k < outputs; ++k) used = used || needed[static_cast<std::size_t>(s.out + k)];
            if (!used) continue;
            keep[i] = true;
            for (const std::uint16_t in : s.in) needed[in] = true;
        }
        std::vector<Step> kept;
        for (std::size_t i = 0; i < c.g.steps.size(); ++i) {
            if (keep[i]) kept.push_back(c.g.steps[i]);
        }
        c.g.steps = std::move(kept);
        c.g.inputs_used = 0;
        for (const Step& s : c.g.steps) {
            for (const std::uint16_t in : s.in) {
                if (in < MaterialGraph::kFirstFree && s.op != static_cast<std::uint16_t>(GraphOp::Constant)) c.g.inputs_used |= 1u << in;
            }
        }
        for (const OutputChannel& ch : kChannels) {
            const int reg = c.g.*(ch.reg);
            if (reg >= 0 && reg < MaterialGraph::kFirstFree) c.g.inputs_used |= 1u << reg;
        }
        bool wood = false;
        for (const Step& s : c.g.steps) {
            if (s.op == static_cast<std::uint16_t>(GraphOp::Pattern) && (s.mode[0] == static_cast<int>(Pattern::Wood) || s.mode[0] == static_cast<int>(Pattern::Timber))) wood = true;
        }
        c.g.grain = wood;
    }
    return std::make_shared<const MaterialGraph>(std::move(c.g));
}

void apply_material_graph(Material& material, const std::string& json_text) {
    // (Its pictures are kept; everything else comes from the graph.)
    std::shared_ptr<const MaterialGraph> graph = compile_material_graph(json_text);
    Material m;
    m.flat_shading = material.flat_shading;
    m.smooth_angle = material.smooth_angle;
    // Pictures are not part of graphs: they stay, but a picture's color gives way to a graph's.
    if (graph->base_color < 0) {
        m.image = material.image;
        m.image_tint = material.image_tint;
    }
    m.image_mapping = material.image_mapping;
    m.image_wrap = material.image_wrap;
    m.image_scale = material.image_scale;
    m.normal_map = material.normal_map;
    m.normal_strength = material.normal_strength;
    m.roughness_map = material.roughness_map;
    m.metallic_map = material.metallic_map;
    m.occlusion_map = material.occlusion_map;
    m.occlusion_strength = material.occlusion_strength;
    m.emission_map = material.emission_map;
    m.second_uv_maps = material.second_uv_maps;
    for (const MaterialGraph::Setting& s : graph->settings) {
        const float v = s.value.x;
        if (s.name == "base_color") m.base_color = glm::clamp(s.value, 0.0f, 1.0f);
        if (s.name == "roughness") m.roughness = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "metallic") m.metallic = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "emission") m.emission = glm::max(s.value, 0.0f);
        if (s.name == "alpha") m.opacity = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "bump_depth") m.bump = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "emission_strength") m.emission_strength = std::max(v, 0.0f);
        if (s.name == "transmission") m.transmission = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "ior") m.ior = std::clamp(v, 1.0f, 3.0f);
        if (s.name == "subsurface") m.subsurface = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "subsurface_radius") m.subsurface_radius = std::max(v, 1e-4f);
        if (s.name == "alpha_cutoff") m.alpha_cutoff = std::clamp(v, 0.0f, 1.0f);
        if (s.name == "alpha_mode") m.alpha_mode = v < 0.5f ? AlphaMode::Opaque : v < 1.5f ? AlphaMode::Mask : AlphaMode::Blend;
    }
    // A driven emission is a color times the strength: white unless a constant says otherwise.
    if (graph->emission >= 0 && m.emission == glm::vec3(0.0f)) m.emission = glm::vec3(1.0f);
    // A driven alpha needs a way of showing it.
    if (graph->alpha >= 0 && m.alpha_mode == AlphaMode::Opaque) m.alpha_mode = AlphaMode::Blend;
    // The driven channels' numbers stay as the graph's typical value is unknown; the base color is
    // left at the default grey for anything that reads the plain material (warnings, the bake).
    m.graph = std::move(graph);
    material = std::move(m);
}

namespace {

std::string hex(const glm::vec3& linear) {
    auto to8 = [](float c) {
        c = std::clamp(c, 0.0f, 1.0f);
        const float s = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
        return static_cast<int>(std::lround(s * 255.0f));
    };
    char text[8];
    std::snprintf(text, sizeof text, "#%02x%02x%02x", to8(linear.r), to8(linear.g), to8(linear.b));
    return text;
}

json color_json(const glm::vec3& linear) {
    // A hex color when it says the same, else the exact linear numbers.
    const std::string h = hex(linear);
    if (auto back = parse_color_string(h); back && glm::all(glm::lessThan(glm::abs(*back - linear), glm::vec3(1e-6f)))) return h;
    return json::array({linear.r, linear.g, linear.b});
}

const char* pattern_name(Pattern p) {
    switch (p) {
        case Pattern::Bricks: return "bricks";
        case Pattern::Tiles: return "tiles";
        case Pattern::Wood: return "wood";
        case Pattern::Marble: return "marble";
        case Pattern::Noise: return "noise";
        case Pattern::Checker: return "checker";
        case Pattern::Stripes: return "stripes";
        case Pattern::Timber: return "timber";
        case Pattern::Grass: return "grass";
        case Pattern::None: break;
    }
    return "noise";
}

}  // namespace

std::string material_to_graph(const Material& m) {
    if (m.graph) return m.graph->source;
    json graph = json::object();
    json nodes = json::object();
    json output = json::object();
    if (m.pattern != Pattern::None) {
        graph["coordinates"] = "box";
        graph["scale"] = m.pattern_scale;
        nodes["pattern"] = {{"type", "pattern"}, {"pattern", pattern_name(m.pattern)}, {"color1", color_json(m.base_color)}, {"color2", color_json(m.pattern_color)}};
        output["base_color"] = "pattern.color";
        if (m.bump > 0.0f) {
            output["bump"] = "pattern.height";
            output["bump_depth"] = m.bump;
        }
    } else {
        output["base_color"] = color_json(m.base_color);
    }
    output["roughness"] = m.roughness;
    output["metallic"] = m.metallic;
    if (m.emits()) {
        output["emission"] = color_json(m.emission);
        output["emission_strength"] = m.emission_strength;
    }
    if (m.transmission > 0.0f) {
        output["transmission"] = m.transmission;
        output["ior"] = m.ior;
    }
    if (m.subsurface > 0.0f) {
        output["subsurface"] = m.subsurface;
        output["subsurface_radius"] = m.subsurface_radius;
    }
    if (m.opacity != 1.0f) output["alpha"] = m.opacity;
    if (m.alpha_mode != AlphaMode::Opaque) {
        graph["alpha_mode"] = m.alpha_mode == AlphaMode::Mask ? "mask" : "blend";
        output["alpha_cutoff"] = m.alpha_cutoff;
    }
    if (!nodes.empty()) graph["nodes"] = std::move(nodes);
    graph["output"] = std::move(output);
    return graph.dump();
}

const std::string& material_graph_reference() {
    static const std::string text = [] {
        std::string t;
        for (const NodeSpec& spec : node_specs()) {
            t += "- " + std::string(spec.type) + ": " + spec.about + ".";
            if (!spec.inputs.empty()) {
                t += " Inputs:";
                bool first = true;
                for (const InputSpec& in : spec.inputs) {
                    t += std::string(first ? " " : ", ") + in.name;
                    first = false;
                }
                t += ".";
            }
            for (const auto& [option, values] : spec.choices) {
                if (std::string_view(option) == "seed") {
                    t += " seed: a whole number.";
                } else if (values.empty()) {
                    t += " " + std::string(option) + ": true to clamp 0..1.";
                } else {
                    t += " " + std::string(option) + ":";
                    bool first = true;
                    for (const char* v : values) {
                        t += std::string(first ? " " : "|") + v;
                        first = false;
                    }
                    t += ".";
                }
            }
            t += " Outputs:";
            bool first = true;
            for (const OutputSpec& o : spec.outputs) {
                t += std::string(first ? " " : ", ") + o.name;
                first = false;
            }
            t += ".\n";
        }
        return t;
    }();
    return text;
}

bool graph_swap_xy(const MaterialGraph& graph, const glm::vec3& sized_extent) {
    return graph.grain && graph.coordinates == MaterialGraph::Coordinates::Box && sized_extent.x > sized_extent.y;
}

float graph_relief_step(const MaterialGraph& graph) {
    return std::min(0.0005f, 0.001f * std::max(graph.scale, 1e-4f));
}

bool graph_relief_too_fine(const MaterialGraph& graph) {
    const bool metric = graph.coordinates == MaterialGraph::Coordinates::Object || graph.coordinates == MaterialGraph::Coordinates::World;
    return metric && graph_relief_step(graph) < 0.0001f;
}

bool graph_tiles(const MaterialGraph& graph) {
    return graph.coordinates == MaterialGraph::Coordinates::Box && (graph.inputs_used & ~(1u << MaterialGraph::kCoordinates)) == 0;
}

namespace {

struct Outputs {
    glm::vec3 base_color;
    float roughness, metallic;
    glm::vec3 emission;
    float alpha, height;
};

void fill(const MaterialGraph& g, const glm::vec3* r, const Material& m, Outputs& o) {
    o.base_color = g.base_color >= 0 ? r[g.base_color] : m.base_color;
    o.roughness = g.roughness >= 0 ? r[g.roughness].x : m.roughness;
    o.metallic = g.metallic >= 0 ? r[g.metallic].x : m.metallic;
    o.emission = g.emission >= 0 ? r[g.emission] : glm::vec3(1.0f);
    o.alpha = g.alpha >= 0 ? r[g.alpha].x : 1.0f;
    o.height = g.height >= 0 ? r[g.height].x : 1.0f;
}

void inputs(glm::vec3* r, const glm::vec3& coordinates, const GraphPoint& p) {
    r[MaterialGraph::kCoordinates] = coordinates;
    r[MaterialGraph::kObject] = p.sized;
    r[MaterialGraph::kWorld] = p.world;
    r[MaterialGraph::kNormal] = p.normal;
    r[MaterialGraph::kUV] = glm::vec3(p.uv, 0.0f);
}

float height_at(const MaterialGraph& g, glm::vec3* r, const glm::vec3& coordinates, const GraphPoint& p) {
    inputs(r, coordinates, p);
    run(g, r);
    return r[g.height].x;
}

}  // namespace

GraphShading shade_material_graph(const MaterialGraph& g, const Material& m, const GraphPoint& p, bool want_slope) {
    std::array<glm::vec3, kMaxRegisters> r;
    GraphShading out;
    Outputs o{};
    const bool slope = want_slope && g.height >= 0 && m.bump > 0.0f;
    if (g.coordinates == MaterialGraph::Coordinates::Box) {
        const float scale = std::max(g.scale, 1e-4f);
        PatternProjection sides[3];
        glm::vec3 smooth = p.sized_normal;
        if (!(glm::dot(smooth, smooth) > 0.0f) || !std::isfinite(smooth.x + smooth.y + smooth.z)) smooth = glm::vec3(0, 0, 1);
        const int count = pattern_projections(p.sized, smooth, scale, p.swap_xy, sides);
        Outputs sum{glm::vec3(0.0f), 0, 0, glm::vec3(0.0f), 0, 0};
        for (int k = 0; k < count; ++k) {
            inputs(r.data(), glm::vec3(sides[k].uv, 0.0f), p);
            run(g, r.data());
            Outputs one{};
            fill(g, r.data(), m, one);
            const float w = sides[k].weight;
            sum.base_color += w * one.base_color;
            sum.roughness += w * one.roughness;
            sum.metallic += w * one.metallic;
            sum.emission += w * one.emission;
            sum.alpha += w * one.alpha;
            sum.height += w * one.height;
            if (slope) {
                // As the patterns' relief: the height's slope along the side's u and v, per world meter.
                constexpr float e = 0.0015f;  // in repeats
                const glm::vec2 at = sides[k].uv;
                const float du = (height_at(g, r.data(), glm::vec3(at.x + e, at.y, 0), p) - height_at(g, r.data(), glm::vec3(at.x - e, at.y, 0), p)) / (2.0f * e);
                const float dv = (height_at(g, r.data(), glm::vec3(at.x, at.y + e, 0), p) - height_at(g, r.data(), glm::vec3(at.x, at.y - e, 0), p)) / (2.0f * e);
                const glm::vec3 wu = p.sized_to_world * sides[k].along_u, wv = p.sized_to_world * sides[k].along_v;
                const float lu = glm::dot(wu, wu), lv = glm::dot(wv, wv);
                if (lu > 0.0f && lv > 0.0f) out.slope += w * (m.bump / scale) * (du * wu / lu + dv * wv / lv);
            }
        }
        o = sum;
    } else {
        glm::vec3 coordinates = g.coordinates == MaterialGraph::Coordinates::Object ? p.sized
                              : g.coordinates == MaterialGraph::Coordinates::World  ? p.world
                                                                                    : glm::vec3(p.uv, 0.0f);
        inputs(r.data(), coordinates, p);
        run(g, r.data());
        fill(g, r.data(), m, o);
        if (slope) {
            if (g.coordinates == MaterialGraph::Coordinates::UV) {
                constexpr float e = 0.0005f;
                const float du = (height_at(g, r.data(), coordinates + glm::vec3(e, 0, 0), p) - height_at(g, r.data(), coordinates - glm::vec3(e, 0, 0), p)) / (2.0f * e);
                const float dv = (height_at(g, r.data(), coordinates + glm::vec3(0, e, 0), p) - height_at(g, r.data(), coordinates - glm::vec3(0, e, 0), p)) / (2.0f * e);
                const float lu = glm::dot(p.along_u, p.along_u), lv = glm::dot(p.along_v, p.along_v);
                if (lu > 0.0f && lv > 0.0f) out.slope = m.bump * (du * p.along_u / lu + dv * p.along_v / lv);
            } else {
                // The gradient in the graph's own frame (meters), carried to the world's.
                const float e = graph_relief_step(g);
                glm::vec3 grad;
                for (int axis = 0; axis < 3; ++axis) {
                    glm::vec3 d(0.0f);
                    d[axis] = e;
                    GraphPoint plus = p, minus = p;
                    if (g.coordinates == MaterialGraph::Coordinates::Object) {
                        plus.sized += d;
                        minus.sized -= d;
                    } else {
                        plus.world += d;
                        minus.world -= d;
                    }
                    grad[axis] = (height_at(g, r.data(), coordinates + d, plus) - height_at(g, r.data(), coordinates - d, minus)) / (2.0f * e);
                }
                if (g.coordinates == MaterialGraph::Coordinates::Object) {
                    const glm::mat3 inv = glm::inverse(p.sized_to_world);
                    grad = glm::transpose(inv) * grad;
                }
                out.slope = m.bump * grad;
            }
        }
    }
    out.base_color = glm::clamp(o.base_color, 0.0f, 1.0f);
    out.roughness = std::clamp(o.roughness, 0.0f, 1.0f);
    out.metallic = std::clamp(o.metallic, 0.0f, 1.0f);
    out.emission = glm::max(o.emission, 0.0f);
    out.alpha = std::clamp(o.alpha, 0.0f, 1.0f);
    out.height = o.height;
    if (!std::isfinite(out.slope.x + out.slope.y + out.slope.z)) out.slope = glm::vec3(0.0f);
    return out;
}

namespace {

std::uint8_t srgb8(float linear) {
    const float c = std::clamp(linear, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::lround(s * 255.0f));
}

std::uint8_t unit8(float v) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
}

void make_room(const MaterialGraph& g, int size, GraphBake& out) {
    const std::size_t n = static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4;
    out.size = size;
    out.color.assign(n, 0);
    if (g.roughness >= 0 || g.metallic >= 0) out.metal_rough.assign(n, 0);
    if (g.emission >= 0) out.emission.assign(n, 0);
}

void put(GraphBake& out, std::size_t texel, const GraphShading& s, const Material& m, const MaterialGraph& g) {
    std::uint8_t* c = &out.color[texel * 4];
    c[0] = srgb8(s.base_color.r);
    c[1] = srgb8(s.base_color.g);
    c[2] = srgb8(s.base_color.b);
    c[3] = unit8(s.alpha);
    if (!out.metal_rough.empty()) {
        std::uint8_t* r = &out.metal_rough[texel * 4];
        r[0] = 255;
        r[1] = unit8(g.roughness >= 0 ? s.roughness : m.roughness);
        r[2] = unit8(g.metallic >= 0 ? s.metallic : m.metallic);
        r[3] = 255;
    }
    if (!out.emission.empty()) {
        std::uint8_t* e = &out.emission[texel * 4];
        e[0] = srgb8(s.emission.r);
        e[1] = srgb8(s.emission.g);
        e[2] = srgb8(s.emission.b);
        e[3] = 255;
    }
}

}  // namespace

GraphBake bake_graph_tile(const MaterialGraph& g, const Material& m, int size) {
    GraphBake out;
    size = std::clamp(size, 4, 4096);
    make_room(g, size, out);
    std::vector<float> height(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 1.0f);
    std::array<glm::vec3, kMaxRegisters> r;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const glm::vec3 coordinates((static_cast<float>(x) + 0.5f) / size, (static_cast<float>(y) + 0.5f) / size, 0.0f);
            r[MaterialGraph::kCoordinates] = coordinates;
            for (int k = 1; k < MaterialGraph::kFirstFree; ++k) r[static_cast<std::size_t>(k)] = glm::vec3(0.0f);
            run(g, r.data());
            Outputs o{};
            fill(g, r.data(), m, o);
            GraphShading s;
            s.base_color = glm::clamp(o.base_color, 0.0f, 1.0f);
            s.roughness = o.roughness;
            s.metallic = o.metallic;
            s.emission = o.emission;
            s.alpha = o.alpha;
            const std::size_t texel = static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x);
            put(out, texel, s, m, g);
            height[texel] = o.height;
        }
    }
    if (g.height >= 0 && m.bump > 0.0f) {
        // As patterns' relief maps: meters of height per meter, per unit of slope; green up is
        // toward smaller v.
        const float k = m.bump / std::max(g.scale, 1e-4f);
        out.normal.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 255);
        const auto at = [&](int x, int y) { return height[static_cast<std::size_t>((y + size) % size) * size + static_cast<std::size_t>((x + size) % size)]; };
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const float du = (at(x + 1, y) - at(x - 1, y)) * 0.5f * static_cast<float>(size);
                const float dv = (at(x, y + 1) - at(x, y - 1)) * 0.5f * static_cast<float>(size);
                const glm::vec3 n = glm::normalize(glm::vec3(-du * k, dv * k, 1.0f));
                std::uint8_t* p = &out.normal[(static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x)) * 4];
                for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(std::lround((n[c] * 0.5f + 0.5f) * 255.0f));
            }
        }
    }
    return out;
}

GraphBake bake_graph_atlas(const MaterialGraph& g, const Material& m, const Mesh& mesh, const glm::vec3& scale, const glm::mat4& world, int size) {
    GraphBake out;
    size = std::clamp(size, 4, 8192);
    make_room(g, size, out);
    const bool relief = g.height >= 0 && m.bump > 0.0f;
    if (relief) out.normal.assign(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4, 0);
    const std::vector<glm::vec2>& atlas = mesh.uvs2;
    if (atlas.size() != mesh.positions.size()) return out;
    const bool has_uvs = mesh.uvs.size() == mesh.positions.size();
    const bool has_normals = mesh.normals.size() == mesh.positions.size();
    std::vector<std::uint8_t> filled(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), 0);
    const glm::mat3 linear(world);
    const glm::vec3 offset(world[3]);
    const glm::mat3 normal_matrix = glm::transpose(glm::inverse(linear));
    glm::mat3 unscale(1.0f);
    for (int k = 0; k < 3; ++k) unscale[k][k] = scale[k] != 0.0f ? 1.0f / scale[k] : 0.0f;
    const glm::mat3 sized_to_world = linear * unscale;
    const bool swap = graph_swap_xy(g, mesh.bounds().size() * glm::abs(scale));
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t i[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const glm::vec2 a = atlas[i[0]] * static_cast<float>(size), b = atlas[i[1]] * static_cast<float>(size), c = atlas[i[2]] * static_cast<float>(size);
        const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (!(std::abs(area) > 1e-12f)) continue;
        // The triangle's frame for the relief: world meters per unit of atlas u and v.
        const glm::vec3 e1 = linear * (mesh.positions[i[1]] - mesh.positions[i[0]]), e2 = linear * (mesh.positions[i[2]] - mesh.positions[i[0]]);
        const glm::vec2 d1 = atlas[i[1]] - atlas[i[0]], d2 = atlas[i[2]] - atlas[i[0]];
        const float det = d1.x * d2.y - d2.x * d1.y;
        const glm::vec3 along_u = std::abs(det) > 1e-12f ? (e1 * d2.y - e2 * d1.y) / det : glm::vec3(1, 0, 0);
        const glm::vec3 along_v = std::abs(det) > 1e-12f ? (e2 * d1.x - e1 * d2.x) / det : glm::vec3(0, 1, 0);
        glm::vec3 own_u(0.0f), own_v(0.0f);  // the same for the mesh's own uvs, for uv graphs
        if (has_uvs) {
            const glm::vec2 o1 = mesh.uvs[i[1]] - mesh.uvs[i[0]], o2 = mesh.uvs[i[2]] - mesh.uvs[i[0]];
            const float od = o1.x * o2.y - o2.x * o1.y;
            if (std::abs(od) > 1e-12f) {
                own_u = (e1 * o2.y - e2 * o1.y) / od;
                own_v = (e2 * o1.x - e1 * o2.x) / od;
            }
        }
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({a.x, b.x, c.x})))), x1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({a.x, b.x, c.x}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({a.y, b.y, c.y})))), y1 = std::min(size - 1, static_cast<int>(std::ceil(std::max({a.y, b.y, c.y}))));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const glm::vec2 q(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
                float w1 = ((q.x - a.x) * (c.y - a.y) - (c.x - a.x) * (q.y - a.y)) / area;
                float w2 = ((b.x - a.x) * (q.y - a.y) - (q.x - a.x) * (b.y - a.y)) / area;
                float w0 = 1.0f - w1 - w2;
                // Texels whose middle is just outside still take the nearest point inside, so
                // edges are covered.
                constexpr float kSlack = -0.02f;
                if (w0 < kSlack || w1 < kSlack || w2 < kSlack) continue;
                const std::size_t texel = static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x);
                if (filled[texel] == 2) continue;
                const bool inside = w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f;
                if (!inside && filled[texel] != 0) continue;
                w0 = std::max(w0, 0.0f);
                w1 = std::max(w1, 0.0f);
                w2 = std::max(w2, 0.0f);
                const float sum = w0 + w1 + w2;
                w0 /= sum;
                w1 /= sum;
                w2 /= sum;
                const glm::vec3 local = mesh.positions[i[0]] * w0 + mesh.positions[i[1]] * w1 + mesh.positions[i[2]] * w2;
                GraphPoint p;
                p.sized = local * scale;
                p.world = linear * local + offset;
                const glm::vec3 face = glm::cross(mesh.positions[i[1]] - mesh.positions[i[0]], mesh.positions[i[2]] - mesh.positions[i[0]]);
                const glm::vec3 nl = has_normals ? mesh.normals[i[0]] * w0 + mesh.normals[i[1]] * w1 + mesh.normals[i[2]] * w2 : face;
                p.sized_normal = nl / scale;
                const glm::vec3 nw = normal_matrix * nl;
                p.normal = glm::length(nw) > 0.0f ? glm::normalize(nw) : glm::vec3(0, 0, 1);
                if (has_uvs) p.uv = mesh.uvs[i[0]] * w0 + mesh.uvs[i[1]] * w1 + mesh.uvs[i[2]] * w2;
                p.sized_to_world = sized_to_world;
                p.along_u = own_u;
                p.along_v = own_v;
                p.swap_xy = swap;
                const GraphShading s = shade_material_graph(g, m, p, relief);
                put(out, texel, s, m, g);
                if (relief) {
                    // The tilted normal in the triangle's tangent frame (green toward smaller v).
                    const glm::vec3 n = p.normal;
                    const glm::vec3 tilted = glm::normalize(n - (s.slope - n * glm::dot(n, s.slope)));
                    glm::vec3 tangent = along_u - n * glm::dot(n, along_u);
                    tangent = glm::length(tangent) > 0.0f ? glm::normalize(tangent) : glm::vec3(1, 0, 0);
                    glm::vec3 up = -along_v - n * glm::dot(n, -along_v);
                    up = glm::length(up) > 0.0f ? glm::normalize(up) : glm::cross(n, tangent);
                    const glm::vec3 local_n(glm::dot(tilted, tangent), glm::dot(tilted, up), std::max(glm::dot(tilted, n), 0.0f));
                    std::uint8_t* px = &out.normal[texel * 4];
                    for (int k = 0; k < 3; ++k) px[k] = static_cast<std::uint8_t>(std::lround((local_n[k] * 0.5f + 0.5f) * 255.0f));
                    px[3] = 255;
                }
                filled[texel] = inside ? 2 : 1;
            }
        }
    }
    // Grow the filled parts outward, so filtering and smaller mipmaps do not reach the empty space.
    std::vector<std::uint8_t>* pictures[] = {&out.color, &out.metal_rough, &out.emission, &out.normal};
    for (int pass = 0; pass < 4; ++pass) {
        std::vector<std::uint8_t> next = filled;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const std::size_t texel = static_cast<std::size_t>(y) * size + static_cast<std::size_t>(x);
                if (filled[texel] != 0) continue;
                for (const auto [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= size || ny >= size) continue;
                    const std::size_t from = static_cast<std::size_t>(ny) * size + static_cast<std::size_t>(nx);
                    if (filled[from] == 0) continue;
                    for (std::vector<std::uint8_t>* picture : pictures) {
                        if (picture->empty()) continue;
                        std::copy_n(picture->begin() + static_cast<std::ptrdiff_t>(from * 4), 4, picture->begin() + static_cast<std::ptrdiff_t>(texel * 4));
                    }
                    next[texel] = 1;
                    break;
                }
            }
        }
        filled = std::move(next);
    }
    return out;
}

}  // namespace shapeword::ops
