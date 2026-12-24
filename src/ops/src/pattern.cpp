#include "shapeword/ops/pattern.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <unordered_map>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>

namespace shapeword::ops {
namespace {

std::uint32_t hash(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    std::uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

float random01(std::uint32_t x, std::uint32_t y, std::uint32_t seed) {
    return static_cast<float>(hash(x, y, seed) & 0xffffffu) / 16777215.0f;
}

// Value noise on a lattice that wraps every `period` cells (`period_v` along v), so it tiles.
float periodic_noise(float u, float v, int period, std::uint32_t seed, int period_v = 0) {
    if (period_v <= 0) period_v = period;
    const float x = u * static_cast<float>(period), y = v * static_cast<float>(period_v);
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    const float tx = x - fx, ty = y - fy;
    const float sx = tx * tx * (3.0f - 2.0f * tx), sy = ty * ty * (3.0f - 2.0f * ty);
    auto corner = [&](int dx, int dy) {
        const auto cx = static_cast<std::uint32_t>(((ix + dx) % period + period) % period);
        const auto cy = static_cast<std::uint32_t>(((iy + dy) % period_v + period_v) % period_v);
        return random01(cx, cy, seed);
    };
    const float a = glm::mix(corner(0, 0), corner(1, 0), sx);
    const float b = glm::mix(corner(0, 1), corner(1, 1), sx);
    return glm::mix(a, b, sy);
}

float fbm(float u, float v, int period, std::uint32_t seed, int octaves = 5) {
    float sum = 0.0f, amplitude = 0.5f, norm = 0.0f;
    for (int o = 0; o < octaves; ++o) {
        sum += amplitude * periodic_noise(u, v, period << o, seed + static_cast<std::uint32_t>(o));
        norm += amplitude;
        amplitude *= 0.5f;
    }
    return sum / norm;
}

float fract(float x) {
    return x - std::floor(x);
}

// A lawn: x its soft patches, some lusher than others, y its blades, a grain so fine that it evens out from afar.
glm::vec2 grass(float u, float v) {
    return {fbm(u, v, 5, 71u, 4), 0.6f * periodic_noise(u, v, 128, 75u) + 0.4f * periodic_noise(u, v, 256, 76u)};
}

// Solid wood glued up from staves, the grain along v: a few long lines to each stave that waver slowly,
// over fine streaks, and a little difference in shade between the staves instead of a joint.
struct TimberPoint {
    float grain, streaks, shade;
};

TimberPoint timber(float u, float v) {
    constexpr int kStaves = 5;
    const float x = u * static_cast<float>(kStaves);
    const float fx = std::floor(x);
    const auto stave = static_cast<std::uint32_t>(((static_cast<int>(fx) % kStaves) + kStaves) % kStaves);
    const float waver = periodic_noise(u, v, 15, 71u, 2) * 1.6f + periodic_noise(u, v, 40, 73u, 3) * 0.35f;
    const float lines = fract((x - fx) * 4.0f + waver + random01(stave, 2u, 79u));
    TimberPoint p;
    p.grain = std::pow(std::sin(lines * glm::pi<float>()), 6.0f) * (0.45f + 0.55f * periodic_noise(u, v, 20, 83u, 2));
    p.streaks = periodic_noise(u, v, 96, 89u, 3) * 0.6f + periodic_noise(u, v, 224, 97u, 5) * 0.4f;
    p.shade = 0.93f + 0.12f * random01(stave, 1u, 101u);
    return p;
}

constexpr float kGrout = 0.025f;  // tiles: half the grout line's width, as a share of a tile

// How much of the base color (x) and of the pattern color (y) the pattern shows at tile coordinates
// (u, v); the color is clamp(x * base + y * pattern color, 0, 1).
glm::vec2 weights(Pattern pattern, float u, float v) {
    const glm::vec2 a(1.0f, 0.0f), b(0.0f, 1.0f);
    switch (pattern) {
        case Pattern::None:
            return a;
        case Pattern::Checker:
            return ((static_cast<int>(std::floor(u * 2.0f)) + static_cast<int>(std::floor(v * 2.0f))) % 2 == 0) ? a : b;
        case Pattern::Stripes:
            return fract(u * 2.0f) < 0.5f ? a : b;
        case Pattern::Bricks: {
            // 4 rows of 2 bricks per repeat, every other row shifted half a brick; b is the mortar.
            const float row = v * 4.0f;
            const int r = ((static_cast<int>(std::floor(row)) % 4) + 4) % 4;
            const float col = u * 2.0f + (r % 2 == 1 ? 0.5f : 0.0f);
            const int c = ((static_cast<int>(std::floor(col)) % 2) + 2) % 2;
            const float mortar = 0.06f;
            if (fract(row) < mortar * 2.0f || fract(col) < mortar) return b;
            const float variation = 0.85f + 0.3f * random01(static_cast<std::uint32_t>(c + 2 * r), 0u, 7u);
            return a * (variation * (0.92f + 0.16f * fbm(u, v, 16, 3u, 3)));
        }
        case Pattern::Tiles: {
            // 2 x 2 square tiles per repeat with grout lines (b) between them; each tile is glazed
            // a slightly different shade.
            const float x = u * 2.0f, y = v * 2.0f;
            const float edge = std::min({fract(x), 1.0f - fract(x), fract(y), 1.0f - fract(y)});
            if (edge < kGrout) return b;
            const auto tx = static_cast<std::uint32_t>(static_cast<int>(std::floor(x)) & 1);
            const auto ty = static_cast<std::uint32_t>(static_cast<int>(std::floor(y)) & 1);
            return a * (0.95f + 0.1f * random01(tx, ty, 61u));
        }
        case Pattern::Wood: {
            // Boards: 4 across each repeat with the grain along v, their ends staggered, each its own
            // shade, separated by thin dark joints. Inside a board the grain is long, nearly straight
            // lines that waver slowly, over fine streaks.
            constexpr int kBoards = 4;
            const float x = u * static_cast<float>(kBoards);
            const float fx = std::floor(x);
            const int column = ((static_cast<int>(fx) % kBoards) + kBoards) % kBoards;
            const float across = x - fx;  // 0..1 over the board's width
            const float y = v + random01(static_cast<std::uint32_t>(column), 0u, 41u);
            const float along = y - std::floor(y);  // 0..1 over the board's length
            const auto board = static_cast<std::uint32_t>(column);
            const float shade = 0.72f + 0.45f * random01(board, 1u, 43u);
            const float waver = periodic_noise(u, v, kBoards * 4, 47u, 2) * 0.7f;
            const float lines = fract(across * 3.0f + waver + random01(board, 2u, 53u));
            const float grain = std::pow(std::sin(lines * glm::pi<float>()), 12.0f);
            const float streaks = periodic_noise(u, v, 128, 5u, 3) * 0.6f + periodic_noise(u, v, 256, 6u, 6) * 0.4f;
            const float t = std::clamp(grain * 0.5f + (streaks - 0.5f) * 0.5f + 0.2f, 0.0f, 1.0f);
            // Joint: about 3% of a board's width at the sides, the same in meters at the ends; the
            // joint shows the pattern color at 40%.
            const float side = std::min(across, 1.0f - across) / 0.03f;
            const float end = std::min(along, 1.0f - along) / (0.03f / static_cast<float>(kBoards));
            const float joint = glm::smoothstep(0.0f, 1.0f, std::min(side, end));
            return glm::vec2(joint * (1.0f - t) * shade, joint * t * shade + (1.0f - joint) * 0.4f);
        }
        case Pattern::Marble: {
            const float turbulence = fbm(u, v, 4, 21u, 6);
            const float vein = 0.5f + 0.5f * std::sin(glm::two_pi<float>() * (u + v + 2.5f * turbulence));
            const float k = std::pow(1.0f - vein, 5.0f);
            return glm::vec2(1.0f - k, k);
        }
        case Pattern::Noise: {
            const float k = glm::smoothstep(0.25f, 0.75f, fbm(u, v, 8, 31u));
            return glm::vec2(1.0f - k, k);
        }
        case Pattern::Timber: {
            const TimberPoint p = timber(u, v);
            const float t = std::clamp(p.grain * 0.4f + (p.streaks - 0.5f) * 0.45f + 0.15f, 0.0f, 1.0f);
            return glm::vec2((1.0f - t) * p.shade, t * p.shade);
        }
        case Pattern::Grass: {
            const glm::vec2 p = grass(u, v);
            const float k = std::clamp(0.5f + (p.x - 0.5f) * 1.2f + (p.y - 0.5f) * 1.6f, 0.0f, 1.0f);
            return glm::vec2(1.0f - k, k);
        }
    }
    return a;
}

std::uint8_t to_srgb8(float linear) {
    const float c = std::clamp(linear, 0.0f, 1.0f);
    const float s = c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<std::uint8_t>(std::lround(s * 255.0f));
}

}  // namespace

glm::vec2 pattern_weights(Pattern pattern, float u, float v) {
    return weights(pattern, u, v);
}

glm::vec3 pattern_color(Pattern pattern, const glm::vec3& base, const glm::vec3& other, float u, float v) {
    const glm::vec2 w = weights(pattern, u, v);
    return glm::clamp(w.x * base + w.y * other, 0.0f, 1.0f);
}

glm::vec3 pattern_color(const Material& material, float u, float v) {
    return pattern_color(material.pattern, material.base_color, material.pattern_color, u, v);
}

float pattern_height(const Material& m, float u, float v) {
    return pattern_height(m.pattern, u, v);
}

float pattern_height(Pattern pattern, float u, float v) {
    constexpr float kEdge = 0.012f;  // width of the rounded edges, in pattern repeats
    switch (pattern) {
        case Pattern::None:
            return 1.0f;
        case Pattern::Checker: {
            const float fu = fract(u * 2.0f), fv = fract(v * 2.0f);
            const bool top = (static_cast<int>(std::floor(u * 2.0f)) + static_cast<int>(std::floor(v * 2.0f))) % 2 == 0;
            if (!top) return 0.0f;
            const float edge = std::min({fu, 1.0f - fu, fv, 1.0f - fv}) * 0.5f;  // in repeats
            return glm::smoothstep(0.0f, kEdge, edge);
        }
        case Pattern::Stripes: {
            const float f = fract(u * 2.0f);
            if (f >= 0.5f) return 0.0f;
            return glm::smoothstep(0.0f, kEdge, std::min(f, 0.5f - f) * 0.5f);
        }
        case Pattern::Bricks: {
            const float row = v * 4.0f;
            const int r = ((static_cast<int>(std::floor(row)) % 4) + 4) % 4;
            const float col = u * 2.0f + (r % 2 == 1 ? 0.5f : 0.0f);
            const float mortar = 0.06f;
            const float fr = fract(row), fc = fract(col);
            if (fr < mortar * 2.0f || fc < mortar) return 0.1f * fbm(u, v, 64, 9u, 2);  // sandy mortar
            const float edge = std::min({(fr - mortar * 2.0f) / 4.0f, (1.0f - fr) / 4.0f, (fc - mortar) / 2.0f, (1.0f - fc) / 2.0f});
            return glm::smoothstep(0.0f, kEdge, edge) * (0.94f + 0.06f * fbm(u, v, 16, 3u, 3));
        }
        case Pattern::Tiles: {
            // The grout lies low; each tile's glaze rounds off toward its edges.
            const float x = u * 2.0f, y = v * 2.0f;
            const float edge = std::min({fract(x), 1.0f - fract(x), fract(y), 1.0f - fract(y)});
            if (edge < kGrout) return 0.05f * fbm(u, v, 64, 13u, 2);  // sandy grout
            return glm::smoothstep(kGrout, kGrout + 0.06f, edge);
        }
        case Pattern::Wood: {
            constexpr int kBoards = 4;
            const float x = u * static_cast<float>(kBoards);
            const float fx = std::floor(x);
            const int column = ((static_cast<int>(fx) % kBoards) + kBoards) % kBoards;
            const float across = x - fx;
            const float y = v + random01(static_cast<std::uint32_t>(column), 0u, 41u);
            const float along = y - std::floor(y);
            const auto board = static_cast<std::uint32_t>(column);
            const float waver = periodic_noise(u, v, kBoards * 4, 47u, 2) * 0.7f;
            const float lines = fract(across * 3.0f + waver + random01(board, 2u, 53u));
            const float grain = std::pow(std::sin(lines * glm::pi<float>()), 12.0f);
            const float side = std::min(across, 1.0f - across) / 0.03f;
            const float end = std::min(along, 1.0f - along) / (0.03f / static_cast<float>(kBoards));
            const float joint = glm::smoothstep(0.0f, 1.0f, std::min(side, end));
            return joint * (1.0f - 0.12f * grain);  // the grain lines lie a little lower
        }
        case Pattern::Marble: {
            const float turbulence = fbm(u, v, 4, 21u, 6);
            const float vein = 0.5f + 0.5f * std::sin(glm::two_pi<float>() * (u + v + 2.5f * turbulence));
            return 1.0f - std::pow(1.0f - vein, 5.0f);
        }
        case Pattern::Noise:
            return 1.0f - glm::smoothstep(0.25f, 0.75f, fbm(u, v, 8, 31u));
        case Pattern::Timber:
            return 1.0f - 0.12f * timber(u, v).grain;  // the grain lines lie a little lower
        case Pattern::Grass:
            return 1.0f - grass(u, v).y;  // dark between the blades
    }
    return 1.0f;
}

namespace {

// Into the frame whose Y the grain follows, and back: each is its own inverse.
glm::vec3 turned(const glm::vec3& v, int turn) {
    return turn == 1 ? glm::vec3(v.y, v.x, v.z) : turn == 2 ? glm::vec3(v.x, v.z, v.y) : v;
}

}  // namespace

void pattern_axes(const glm::vec3& face_normal, int turn, glm::vec3& along_u, glm::vec3& along_v) {
    const glm::vec3 n = turned(face_normal, turn);
    const glm::vec3 a = glm::abs(n);
    // As pattern_uv, in the (possibly swapped) frame.
    glm::vec3 u, v;
    if (a.x >= a.y && a.x >= a.z) {
        u = {0, 0, 1};
        v = {0, 1, 0};
    } else if (a.y >= a.z) {
        u = {1, 0, 0};
        v = {0, 0, 1};
    } else {
        u = {1, 0, 0};
        v = {0, 1, 0};
    }
    along_u = turned(u, turn);
    along_v = turned(v, turn);
}

PatternImage bake_pattern(const Material& material, int size, bool height_in_alpha) {
    PatternImage image;
    image.size = std::clamp(size, 4, 4096);
    image.rgba.resize(static_cast<std::size_t>(image.size) * static_cast<std::size_t>(image.size) * 4);
    // Hard-edged patterns are supersampled so their edges are not jagged.
    const bool hard = material.pattern == Pattern::Checker || material.pattern == Pattern::Stripes ||
                      material.pattern == Pattern::Bricks || material.pattern == Pattern::Wood ||
                      material.pattern == Pattern::Tiles || material.pattern == Pattern::Timber ||
                      material.pattern == Pattern::Grass;
    const int samples = hard ? 3 : 1;
    const float inv = 1.0f / static_cast<float>(image.size);
    for (int y = 0; y < image.size; ++y) {
        for (int x = 0; x < image.size; ++x) {
            glm::vec3 sum(0.0f);
            for (int sy = 0; sy < samples; ++sy) {
                for (int sx = 0; sx < samples; ++sx) {
                    const float u = (static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) / static_cast<float>(samples)) * inv;
                    const float v = (static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) / static_cast<float>(samples)) * inv;
                    sum += pattern_color(material, u, v);
                }
            }
            sum /= static_cast<float>(samples * samples);
            std::uint8_t* p = &image.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.size) + static_cast<std::size_t>(x)) * 4];
            p[0] = to_srgb8(sum.r);
            p[1] = to_srgb8(sum.g);
            p[2] = to_srgb8(sum.b);
            p[3] = 255;
            if (height_in_alpha) {
                const float u = (static_cast<float>(x) + 0.5f) * inv, v = (static_cast<float>(y) + 0.5f) * inv;
                p[3] = static_cast<std::uint8_t>(std::lround(std::clamp(pattern_height(material, u, v), 0.0f, 1.0f) * 255.0f));
            }
        }
    }
    return image;
}

bool grain_along_x(const Material& material, const glm::vec3& sized_extent) {
    return material.pattern == Pattern::Wood && sized_extent.x > sized_extent.y;
}

MeshParts mesh_parts(const Mesh& mesh) {
    // Vertices split at a sharp edge lie in the same place: they are one point of the piece.
    const std::size_t count = mesh.positions.size();
    std::vector<std::uint32_t> parent(count);
    struct Same {
        std::size_t operator()(const glm::vec3& p) const {
            const std::uint32_t x = std::bit_cast<std::uint32_t>(p.x + 0.0f), y = std::bit_cast<std::uint32_t>(p.y + 0.0f), z = std::bit_cast<std::uint32_t>(p.z + 0.0f);
            return hash(x, y, z);
        }
    };
    std::unordered_map<glm::vec3, std::uint32_t, Same> at;
    at.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) parent[i] = at.emplace(mesh.positions[i], i).first->second;
    const auto root = [&](std::uint32_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t a = root(mesh.indices[t]);
        for (int k = 1; k < 3; ++k) parent[root(mesh.indices[t + static_cast<std::size_t>(k)])] = a;
    }
    std::unordered_map<std::uint32_t, Bounds> pieces;
    for (const std::uint32_t i : mesh.indices) pieces[root(i)].expand(mesh.positions[i]);
    MeshParts out;
    for (const auto& [id, box] : pieces) out.sizes.push_back(box.size());
    if (pieces.size() > 1) {
        out.of_vertex.assign(count, glm::vec3(0.0f));
        for (std::uint32_t i = 0; i < count; ++i) {
            if (const auto it = pieces.find(root(i)); it != pieces.end()) out.of_vertex[i] = it->second.size();
        }
    }
    return out;
}

int timber_turn(const glm::vec3& extent) {
    const glm::vec3 e = glm::abs(extent);
    if (e.z > e.x && e.z > e.y) return 2;
    return e.x > e.y ? 1 : 0;
}

Pattern shown_pattern(Pattern pattern, const MeshParts& parts, const glm::vec3& scale) {
    if (pattern != Pattern::Timber) return pattern;
    constexpr float kBroad = 1.25f;  // meters across the grain
    for (const glm::vec3& size : parts.sizes) {
        const glm::vec3 e = size * glm::abs(scale);
        const float longest = std::max({e.x, e.y, e.z}), thinnest = std::min({e.x, e.y, e.z});
        if (e.x + e.y + e.z - longest - thinnest > kBroad) return Pattern::Wood;
    }
    return pattern;
}

glm::vec2 pattern_uv(const glm::vec3& position, const glm::vec3& normal, float pattern_scale, int turn) {
    const glm::vec3 p = turned(position, turn);
    const glm::vec3 n = turned(normal, turn);
    const glm::vec3 a = glm::abs(n);
    const float s = pattern_scale > 0.0f ? 1.0f / pattern_scale : 1.0f;
    // v follows local Y wherever the face contains it, so wood grain runs along Y.
    if (a.x >= a.y && a.x >= a.z) return glm::vec2(p.z, p.y) * s;
    if (a.y >= a.z) return glm::vec2(p.x, p.z) * s;
    return glm::vec2(p.x, p.y) * s;
}

int pattern_projections(const glm::vec3& position, const glm::vec3& normal, float pattern_scale, int turn, PatternProjection out[3]) {
    const glm::vec3 n = turned(normal, turn);
    const float length = glm::length(n);
    const glm::vec3 a = length > 0.0f && std::isfinite(length) ? glm::abs(n) / length : glm::vec3(0, 0, 1);
    // Sixth powers: a side keeps 96% of the color 30 degrees away from its axis, and two share it
    // evenly at 45 degrees.
    glm::vec3 w = a * a * a;
    w *= w;
    const float total = w.x + w.y + w.z;
    w /= total;
    int count = 0;
    float kept = 0.0f;
    for (int axis = 0; axis < 3; ++axis) {
        if (w[axis] < 0.01f) continue;
        glm::vec3 side(0.0f);
        side[axis] = 1.0f;
        side = turned(side, turn);  // back in the object's frame
        PatternProjection& p = out[count++];
        p.uv = pattern_uv(position, side, pattern_scale, turn);
        pattern_axes(side, turn, p.along_u, p.along_v);
        p.weight = w[axis];
        kept += w[axis];
    }
    for (int k = 0; k < count; ++k) out[k].weight /= kept;
    return count;
}

glm::vec2 image_uv(const glm::vec3& position, const glm::vec3& normal, ImageMapping mapping, float image_scale,
                   float aspect, const Bounds& bounds) {
    const glm::vec3 a = glm::abs(normal), size = bounds.size();
    // across: horizontal coordinate as seen from outside the face; up: vertical one.
    float across = 0.0f, across_min = 0.0f, across_size = 1.0f, up = 0.0f, up_min = 0.0f, up_size = 1.0f;
    if (a.x >= a.y && a.x >= a.z) {
        const float side = normal.x >= 0.0f ? 1.0f : -1.0f;
        across = side * position.y;
        across_min = side > 0.0f ? bounds.min.y : -bounds.max.y;
        across_size = size.y;
        up = position.z;
        up_min = bounds.min.z;
        up_size = size.z;
    } else if (a.y >= a.z) {
        const float side = normal.y >= 0.0f ? -1.0f : 1.0f;
        across = side * position.x;
        across_min = side > 0.0f ? bounds.min.x : -bounds.max.x;
        across_size = size.x;
        up = position.z;
        up_min = bounds.min.z;
        up_size = size.z;
    } else {
        const float side = normal.z >= 0.0f ? 1.0f : -1.0f;
        across = side * position.x;
        across_min = side > 0.0f ? bounds.min.x : -bounds.max.x;
        across_size = size.x;
        up = position.y;
        up_min = bounds.min.y;
        up_size = size.y;
    }
    if (mapping == ImageMapping::Tile) {
        const float scale = std::max(image_scale, 1e-4f);
        return glm::vec2(across / scale, -up / (scale * std::max(aspect, 1e-4f)));
    }
    return glm::vec2((across - across_min) / std::max(across_size, 1e-6f), 1.0f - (up - up_min) / std::max(up_size, 1e-6f));
}

}  // namespace shapeword::ops
