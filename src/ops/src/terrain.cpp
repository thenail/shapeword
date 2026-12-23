#include "shapeword/ops/terrain.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <glm/geometric.hpp>

#include "shapeword/core/job.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

std::uint32_t mix(std::uint32_t h) {
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    return h ^ (h >> 16);
}

// Gradient noise, about -1 to 1.
float noise(float x, float y, std::uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const float u = x - fx, v = y - fy;
    const auto ix = static_cast<std::int32_t>(fx), iy = static_cast<std::int32_t>(fy);
    const auto corner = [&](int a, int b) {
        const std::uint32_t h = mix(static_cast<std::uint32_t>(ix + a) * 0x9E3779B1u ^ mix(static_cast<std::uint32_t>(iy + b) * 0x85EBCA77u ^ seed));
        const float angle = static_cast<float>(h >> 8) * (6.2831853f / 16777216.0f);
        return std::cos(angle) * (u - static_cast<float>(a)) + std::sin(angle) * (v - static_cast<float>(b));
    };
    const auto fade = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float s = fade(u), t = fade(v);
    const float low = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * s, high = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * s;
    return 1.5f * (low + (high - low) * t);
}

float fbm(float x, float y, std::uint32_t seed, int octaves) {
    float sum = 0.0f, size = 1.0f, all = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += size * noise(x, y, seed + static_cast<std::uint32_t>(i) * 101u);
        all += size;
        size *= 0.5f;
        // Turned from octave to octave, so the grid does not show.
        const float a = 1.6f * x + 1.2f * y;
        y = -1.2f * x + 1.6f * y;
        x = a;
    }
    return sum / all;
}

// Sharp crests: 0 in the valleys to 1. Finer ridges grow on the higher ones.
float ridged(float x, float y, std::uint32_t seed, int octaves) {
    float sum = 0.0f, size = 1.0f, all = 0.0f, above = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        float r = 1.0f - std::min(std::abs(noise(x, y, seed + static_cast<std::uint32_t>(i) * 101u)), 1.0f);
        r *= r;
        sum += size * r * above;
        all += size;
        above = std::clamp(r * 1.6f, 0.0f, 1.0f);
        size *= 0.5f;
        const float a = 1.6f * x + 1.2f * y;
        y = -1.2f * x + 1.6f * y;
        x = a;
    }
    return sum / all;
}

float smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

struct Grid {
    int nx = 0, ny = 0;  // points
    std::vector<float> z;
    float& at(int x, int y) { return z[static_cast<std::size_t>(y) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(x)]; }
};

// Heights in cells. Drops start anywhere and run until they stop or leave.
void erode(Grid& g, float amount, std::uint32_t seed) {
    const int cells = g.nx * g.ny;
    const int drops = static_cast<int>(static_cast<float>(cells) * 1.6f * amount);
    constexpr int kSteps = 48;
    std::uint32_t state = mix(seed ^ 0x51ED270Bu);
    const auto random = [&] {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(mix(state) >> 8) * (1.0f / 16777216.0f);
    };
    for (int d = 0; d < drops; ++d) {
        if (d % 4096 == 0) {
            job::check();
            job::progress(static_cast<double>(d) / drops, "wearing down the ground");
        }
        float x = random() * static_cast<float>(g.nx - 2), y = random() * static_cast<float>(g.ny - 2);
        float vx = 0.0f, vy = 0.0f, speed = 1.0f, water = 1.0f, load = 0.0f;
        for (int step = 0; step < kSteps; ++step) {
            const int i = static_cast<int>(x), j = static_cast<int>(y);
            const float u = x - static_cast<float>(i), v = y - static_cast<float>(j);
            const float a = g.at(i, j), b = g.at(i + 1, j), c = g.at(i, j + 1), e = g.at(i + 1, j + 1);
            const float gx = (b - a) * (1 - v) + (e - c) * v, gy = (c - a) * (1 - u) + (e - b) * u;
            const float z = (a * (1 - u) + b * u) * (1 - v) + (c * (1 - u) + e * u) * v;
            vx = vx * 0.15f - gx * 0.85f;
            vy = vy * 0.15f - gy * 0.85f;
            const float l = std::sqrt(vx * vx + vy * vy);
            if (l < 1e-6f) break;
            vx /= l;
            vy /= l;
            const float x2 = x + vx, y2 = y + vy;
            const bool leaves = x2 < 0.0f || y2 < 0.0f || x2 >= static_cast<float>(g.nx - 1) || y2 >= static_cast<float>(g.ny - 1);
            if (leaves) break;
            const int i2 = static_cast<int>(x2), j2 = static_cast<int>(y2);
            const float u2 = x2 - static_cast<float>(i2), v2 = y2 - static_cast<float>(j2);
            const float z2 = (g.at(i2, j2) * (1 - u2) + g.at(i2 + 1, j2) * u2) * (1 - v2) + (g.at(i2, j2 + 1) * (1 - u2) + g.at(i2 + 1, j2 + 1) * u2) * v2;
            const float drop = z - z2;
            const float room = std::clamp(drop, 0.02f, 2.0f) * speed * water * 3.0f;  // what it can carry
            // Uphill it fills the hollow it is in; loaded too much it drops some; else it digs, never deeper than the way down.
            float dz = drop < 0.0f ? std::min(-drop, load) : load > room ? (load - room) * 0.25f : -std::min((room - load) * 0.25f, drop * 0.5f);
            dz = std::clamp(dz, -0.12f, 0.12f);
            load -= dz;
            g.at(i, j) += dz * (1 - u) * (1 - v);
            g.at(i + 1, j) += dz * u * (1 - v);
            g.at(i, j + 1) += dz * (1 - u) * v;
            g.at(i + 1, j + 1) += dz * u * v;
            speed = std::sqrt(std::clamp(speed * speed + drop * 0.6f, 0.01f, 16.0f));
            water *= 0.97f;
            x = x2;
            y = y2;
        }
    }
}

}  // namespace

Mesh make_terrain(const TerrainSettings& s) {
    if (!(s.size.x >= 0.01f && s.size.y >= 0.01f && s.size.x <= 1e5f && s.size.y <= 1e5f)) throw std::invalid_argument("'size' must be from 0.01 to 100000 meters each way");
    if (!(s.height >= 0.0f && s.height <= 1e5f)) throw std::invalid_argument("'height' must be from 0 to 100000 meters");
    if (s.detail < 8 || s.detail > 1000) throw std::invalid_argument("'detail' must be from 8 to 1000");
    if (!(s.erosion >= 0.0f && s.erosion <= 1.0f)) throw std::invalid_argument("'erosion' must be from 0 to 1");
    if (!(s.base >= 0.0f && s.base <= 1e5f)) throw std::invalid_argument("'base' must not be negative");
    if (s.peaks.size() > 200 || s.flats.size() > 200) throw std::invalid_argument("at most 200 peaks and 200 flats");
    for (const auto* list : {&s.peaks, &s.flats}) {
        for (const TerrainSettings::Place& p : *list) {
            if (!(p.radius > 0.0f) || !std::isfinite(p.at.x + p.at.y + p.height + p.radius)) throw std::invalid_argument("each peak and flat needs a place and a radius above 0");
        }
    }
    const float longest = std::max(s.size.x, s.size.y);
    const float cell = longest / static_cast<float>(s.detail);
    Grid g;
    g.nx = std::max(4, static_cast<int>(std::lround(s.size.x / cell))) + 1;
    g.ny = std::max(4, static_cast<int>(std::lround(s.size.y / cell))) + 1;
    g.z.resize(static_cast<std::size_t>(g.nx) * static_cast<std::size_t>(g.ny));
    const auto place = [&](int x, int y) {
        return glm::vec2((static_cast<float>(x) / static_cast<float>(g.nx - 1) - 0.5f) * s.size.x, (static_cast<float>(y) / static_cast<float>(g.ny - 1) - 0.5f) * s.size.y);
    };
    const float feature = s.feature > 0.0f ? std::max(s.feature, 2.0f * cell) : std::min(s.size.x, s.size.y) / 3.0f;
    const int octaves = std::clamp(static_cast<int>(std::log2(feature / cell)), 2, 8);
    const std::uint32_t seed = mix(s.seed + 0x2545F491u);

    float low = 1e30f, high = -1e30f;
    for (int y = 0; y < g.ny; ++y) {
        for (int x = 0; x < g.nx; ++x) {
            const glm::vec2 at = place(x, y);
            // Bent by noise of its own, so that nothing runs straight.
            const float px = at.x / feature + 0.35f * fbm(at.x / feature, at.y / feature, seed + 11u, 3);
            const float py = at.y / feature + 0.35f * fbm(at.x / feature, at.y / feature, seed + 23u, 3);
            float h = 0.0f;
            switch (s.style) {
                case TerrainStyle::Hills:
                    h = 0.5f + 0.5f * fbm(px, py, seed, std::min(octaves, 5));
                    break;
                case TerrainStyle::Mountains:
                    h = ridged(0.6f * px, 0.6f * py, seed, octaves) * (0.55f + 0.45f * fbm(0.4f * px, 0.4f * py, seed + 37u, 3)) + 0.08f * fbm(px * 2.0f, py * 2.0f, seed + 41u, octaves);
                    break;
                case TerrainStyle::Dunes: {
                    // Wind from -x: a long gentle side and a short steep one, crests that wander.
                    const float phase = 1.4f * px + 0.9f * fbm(0.5f * px, 0.35f * py, seed, 3);
                    const float t = phase - std::floor(phase);
                    const float dune = t < 0.72f ? smooth(0.0f, 0.72f, t) : 1.0f - smooth(0.72f, 1.0f, t);
                    h = dune * (0.6f + 0.4f * noise(0.6f * px, 0.9f * py, seed + 59u)) + 0.02f * fbm(px * 8.0f, py * 3.0f, seed + 61u, 2);
                    break;
                }
                case TerrainStyle::Canyon: {
                    // A plateau in steps, cut by a river's bends.
                    const float river = std::abs(noise(0.45f * px, 0.45f * py, seed));
                    float wall = smooth(0.03f, 0.34f, river) * 5.0f;
                    const float whole = std::floor(wall);
                    wall = (whole + smooth(0.55f, 1.0f, wall - whole)) / 5.0f;
                    h = 0.9f * wall + 0.06f * fbm(px * 2.0f, py * 2.0f, seed + 71u, octaves);
                    break;
                }
                case TerrainStyle::Island: {
                    const glm::vec2 out = 2.0f * at / s.size;
                    const float shore = 1.0f - smooth(0.35f, 1.0f, glm::length(out) + 0.22f * fbm(1.5f * px, 1.5f * py, seed + 83u, 4));
                    h = shore * (0.35f + 0.65f * ridged(0.7f * px, 0.7f * py, seed, octaves));
                    break;
                }
            }
            g.at(x, y) = h;
            low = std::min(low, h);
            high = std::max(high, h);
        }
    }
    const float scale = high > low ? s.height / (high - low) : 0.0f;
    for (float& z : g.z) z = (z - low) * scale;
    const auto over = [&](const TerrainSettings::Place& p, const auto& change) {
        for (int y = 0; y < g.ny; ++y) {
            for (int x = 0; x < g.nx; ++x) change(g.at(x, y), glm::length(place(x, y) - p.at) / p.radius);
        }
    };
    for (const TerrainSettings::Place& p : s.peaks) {
        over(p, [&](float& z, float r) {
            if (r < 1.0f) z += p.height * (1.0f - smooth(0.0f, 1.0f, r));
        });
    }
    if (s.erosion > 0.0f && scale > 0.0f) {
        for (float& z : g.z) z /= cell;
        erode(g, s.erosion, seed);
        for (float& z : g.z) z *= cell;
    }
    // After the water, so that they are level. Around them the ground comes to them over half their radius.
    for (const TerrainSettings::Place& p : s.flats) {
        float level = p.height;
        if (!p.level) {
            double sum = 0.0;
            int count = 0;
            over(p, [&](float& z, float r) {
                if (r <= 1.0f) {
                    sum += z;
                    ++count;
                }
            });
            if (count == 0) continue;  // beside the terrain, or smaller than a cell
            level = static_cast<float>(sum / count);
        }
        over(p, [&](float& z, float r) { z += (level - z) * (1.0f - smooth(1.0f, 1.5f, r)); });
    }
    const float bottom = *std::min_element(g.z.begin(), g.z.end());
    const bool levels = std::any_of(s.flats.begin(), s.flats.end(), [](const auto& p) { return p.level; });
    if (!levels) {  // else the levels asked for are kept
        for (float& z : g.z) z -= bottom;
    }
    const float floor = (levels ? bottom : 0.0f) - s.base;

    SharedVertexMesh m;
    for (int y = 0; y < g.ny; ++y) {
        for (int x = 0; x < g.nx; ++x) m.positions.emplace_back(place(x, y), g.at(x, y));
    }
    const auto index = [&](int x, int y) { return static_cast<std::uint32_t>(y * g.nx + x); };
    for (int y = 0; y + 1 < g.ny; ++y) {
        for (int x = 0; x + 1 < g.nx; ++x) {
            const std::uint32_t a = index(x, y), b = index(x + 1, y), c = index(x + 1, y + 1), d = index(x, y + 1);
            // Along the crease rather than across it.
            if (std::abs(g.at(x, y) - g.at(x + 1, y + 1)) <= std::abs(g.at(x + 1, y) - g.at(x, y + 1))) m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
            else m.indices.insert(m.indices.end(), {a, b, d, b, c, d});
        }
    }
    if (s.base > 0.0f) {
        std::vector<std::uint32_t> rim;  // counterclockwise from above
        for (int x = 0; x + 1 < g.nx; ++x) rim.push_back(index(x, 0));
        for (int y = 0; y + 1 < g.ny; ++y) rim.push_back(index(g.nx - 1, y));
        for (int x = g.nx - 1; x > 0; --x) rim.push_back(index(x, g.ny - 1));
        for (int y = g.ny - 1; y > 0; --y) rim.push_back(index(0, y));
        const auto first = static_cast<std::uint32_t>(m.positions.size());
        for (const std::uint32_t v : rim) m.positions.emplace_back(m.positions[v].x, m.positions[v].y, floor);
        const auto middle = static_cast<std::uint32_t>(m.positions.size());
        m.positions.emplace_back(0.0f, 0.0f, floor);
        const auto count = static_cast<std::uint32_t>(rim.size());
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t next = (i + 1) % count;
            m.indices.insert(m.indices.end(), {rim[i], first + i, first + next, rim[i], first + next, rim[next], middle, first + next, first + i});
        }
    }
    Mesh mesh = with_auto_smooth_normals(m, s.style == TerrainStyle::Canyon ? 50.0f : 75.0f);
    return mesh;
}

}  // namespace shapeword::ops
