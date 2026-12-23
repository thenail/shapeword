#include "shapeword/ops/loft.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <manifold/polygon.h>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

constexpr int kStepsPerSpan = 10;
constexpr int kCapRings = 6;
constexpr float kSmallest = 1e-4f;  // a point is a section this wide: the surface stays whole

float cross2(const glm::vec2& a, const glm::vec2& b) { return a.x * b.y - a.y * b.x; }

std::vector<glm::vec2> outline_of(const LoftSection& s) {
    if (!s.outline.empty()) return s.outline;
    // A superellipse: |x|^n + |y|^n = 1, from an ellipse (n = 2) to nearly a rectangle.
    const float n = 2.0f / std::clamp(s.round, 0.05f, 1.0f);
    const glm::vec2 half = glm::max(s.size, glm::vec2(kSmallest)) * 0.5f;
    std::vector<glm::vec2> out;
    constexpr int kFine = 512;
    for (int i = 0; i < kFine; ++i) {
        const float a = glm::two_pi<float>() * static_cast<float>(i) / kFine;
        const float c = std::cos(a), d = std::sin(a);
        out.push_back(half * glm::vec2(std::copysign(std::pow(std::abs(c), 2.0f / n), c), std::copysign(std::pow(std::abs(d), 2.0f / n), d)));
    }
    return out;
}

// `count` points evenly along the outline, counterclockwise from where it crosses the line to the right of its middle.
std::vector<glm::vec2> evenly(std::vector<glm::vec2> outline, int count) {
    float area = 0.0f;
    glm::vec2 low(1e30f), high(-1e30f);
    for (std::size_t i = 0; i < outline.size(); ++i) {
        area += cross2(outline[i], outline[(i + 1) % outline.size()]);
        low = glm::min(low, outline[i]);
        high = glm::max(high, outline[i]);
    }
    if (area < 0.0f) std::reverse(outline.begin(), outline.end());
    const glm::vec2 middle = 0.5f * (low + high);
    const std::size_t n = outline.size();
    std::size_t first = 0;
    glm::vec2 start = outline[0];
    float farthest = -1e30f;
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec2 a = outline[i], b = outline[(i + 1) % n];
        if ((a.y <= middle.y) == (b.y <= middle.y)) continue;
        const glm::vec2 p = a + (b - a) * ((middle.y - a.y) / (b.y - a.y));
        if (p.x > farthest) {
            farthest = p.x;
            first = i;
            start = p;
        }
    }
    std::vector<glm::vec2> line = {start};
    for (std::size_t i = 1; i <= n; ++i) line.push_back(outline[(first + i) % n]);
    line.push_back(start);
    std::vector<float> along(line.size(), 0.0f);
    for (std::size_t i = 1; i < line.size(); ++i) along[i] = along[i - 1] + glm::length(line[i] - line[i - 1]);
    std::vector<glm::vec2> out;
    std::size_t at = 0;
    for (int k = 0; k < count; ++k) {
        const float want = along.back() * static_cast<float>(k) / static_cast<float>(count);
        while (at + 2 < line.size() && along[at + 1] < want) ++at;
        const float span = along[at + 1] - along[at];
        out.push_back(glm::mix(line[at], line[at + 1], span > 0.0f ? std::clamp((want - along[at]) / span, 0.0f, 1.0f) : 0.0f));
    }
    return out;
}

}  // namespace

Mesh make_loft(const std::vector<LoftSection>& sections, bool smooth, LoftEnds ends, int sides) {
    if (sections.size() < 2) throw std::invalid_argument("a loft needs at least 2 sections");
    if (sections.size() > 256) throw std::invalid_argument("a loft takes at most 256 sections");
    if (sides < 8 || sides > 512) throw std::invalid_argument("'sides' must be between 8 and 512");
    const std::size_t n = sections.size();
    const auto k = static_cast<std::size_t>(sides);
    std::vector<std::vector<glm::vec2>> flat(n);
    for (std::size_t i = 0; i < n; ++i) {
        const LoftSection& s = sections[i];
        const std::string which = "section " + std::to_string(i + 1);
        if (!std::isfinite(s.at.x + s.at.y + s.at.z)) throw std::invalid_argument(which + ": 'at' must be finite");
        if (i > 0 && !(glm::length(s.at - sections[i - 1].at) > 1e-5f)) throw std::invalid_argument(which + " is at the same place as the one before it");
        if (s.outline.empty()) {
            if (!(s.size.x >= 0.0f && s.size.y >= 0.0f) || !std::isfinite(s.size.x + s.size.y)) throw std::invalid_argument(which + ": 'size' must not be negative");
        } else {
            if (s.outline.size() < 3 || s.outline.size() > 1024) throw std::invalid_argument(which + ": 'points' needs 3 to 1024 points");
            float area = 0.0f, reach = 0.0f;
            for (std::size_t j = 0; j < s.outline.size(); ++j) {
                if (!std::isfinite(s.outline[j].x + s.outline[j].y)) throw std::invalid_argument(which + ": its points must be finite");
                area += cross2(s.outline[j], s.outline[(j + 1) % s.outline.size()]);
                reach = std::max(reach, glm::length(s.outline[j] - s.outline[0]));
            }
            if (!(std::abs(area) > 1e-6f * reach * reach)) throw std::invalid_argument(which + ": its points enclose no area");
        }
        flat[i] = evenly(outline_of(s), sides);
    }

    // The line through the sections, and each one's frame, carried along it without twisting.
    std::vector<glm::vec3> tangent(n), up(n);
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3 in = i > 0 ? glm::normalize(sections[i].at - sections[i - 1].at) : glm::vec3(0.0f);
        const glm::vec3 out = i + 1 < n ? glm::normalize(sections[i + 1].at - sections[i].at) : glm::vec3(0.0f);
        if (!(glm::length(in + out) > 0.1f)) throw std::invalid_argument("the sections turn back on themselves at section " + std::to_string(i + 1));
        tangent[i] = glm::normalize(in + out);
    }
    const bool upright = std::abs(tangent[0].z) > 0.9f;
    const glm::vec3 toward = upright ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, 1);
    up[0] = glm::normalize(toward - tangent[0] * glm::dot(toward, tangent[0]));
    // Right when looking along the line; for an upright one the world's x, whichever way it goes.
    const float hand = upright && tangent[0].z > 0.0f ? -1.0f : 1.0f;
    for (std::size_t i = 1; i < n; ++i) {
        const glm::vec3 axis = glm::cross(tangent[i - 1], tangent[i]);
        glm::vec3 u = up[i - 1];
        if (glm::length(axis) > 1e-6f) u = glm::angleAxis(std::atan2(glm::length(axis), glm::dot(tangent[i - 1], tangent[i])), glm::normalize(axis)) * u;
        up[i] = glm::normalize(u - tangent[i] * glm::dot(u, tangent[i]));
    }
    std::vector<std::vector<glm::vec3>> ring(n, std::vector<glm::vec3>(k));
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3 right = hand * glm::cross(tangent[i], up[i]);
        for (std::size_t j = 0; j < k; ++j) ring[i][j] = sections[i].at + right * flat[i][j].x + up[i] * flat[i][j].y;
    }

    // Between them a cubic through the matching points, with knots as far apart as the sections are. The
    // line through the middles curves freely; the shape around it never gets wider or narrower than the
    // sections before and after it, however unevenly they are spaced.
    SharedVertexMesh m;
    std::size_t rings = 0;
    const auto add_ring = [&](const std::vector<glm::vec3>& r) {
        m.positions.insert(m.positions.end(), r.begin(), r.end());
        ++rings;
    };
    const auto cap_rings = [&](std::size_t i, const glm::vec3& outward, bool rising) {
        // A dome as deep as a quarter of the section is wide on average.
        glm::vec3 middle(0.0f);
        for (const glm::vec3& p : ring[i]) middle += p;
        middle /= static_cast<float>(k);
        float reach = 1e30f;
        for (const glm::vec3& p : ring[i]) reach = std::min(reach, glm::length(p - middle));
        for (int step = 1; step <= kCapRings; ++step) {
            const float a = glm::half_pi<float>() * static_cast<float>(rising ? kCapRings - step + 1 : step) / (kCapRings + 0.35f);
            std::vector<glm::vec3> r(k);
            for (std::size_t j = 0; j < k; ++j) r[j] = middle + (ring[i][j] - middle) * std::cos(a) + outward * (0.6f * reach * std::sin(a));
            add_ring(r);
        }
    };
    if (ends == LoftEnds::Round) cap_rings(0, -tangent[0], true);
    std::vector<float> knot(n, 0.0f);
    for (std::size_t i = 1; i < n; ++i) knot[i] = knot[i - 1] + glm::length(sections[i].at - sections[i - 1].at);
    const bool curved = smooth && n > 2;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        add_ring(ring[i]);
        if (!curved) continue;
        const float span = knot[i + 1] - knot[i];
        const auto slope = [&](std::size_t s, std::size_t j) {
            // Of the parabola through three neighbors; at the ends, of the one through the last three.
            const std::size_t b = std::clamp<std::size_t>(s, 1, n - 2);
            const float d0 = knot[b] - knot[b - 1], d1 = knot[b + 1] - knot[b];
            const auto parabola = [&](const glm::vec3& v0, const glm::vec3& v1) {
                const glm::vec3 mid = (v0 * d1 + v1 * d0) / (d0 + d1);
                return s == b ? mid : s < b ? 2.0f * v0 - mid : 2.0f * v1 - mid;
            };
            const glm::vec3 c0 = (sections[b].at - sections[b - 1].at) / d0, c1 = (sections[b + 1].at - sections[b].at) / d1;
            const glm::vec3 v0 = (ring[b][j] - ring[b - 1][j]) / d0 - c0, v1 = (ring[b + 1][j] - ring[b][j]) / d1 - c1;
            // Level where it turns around, and at most three times as steep as the way to either neighbor
            // (Fritsch and Carlson): then the cubic stays between them.
            glm::vec3 around = parabola(v0, v1);
            const glm::vec3 before = s > b ? v1 : v0, after = s < b ? v0 : v1;
            for (int c = 0; c < 3; ++c) {
                const float limit = before[c] * after[c] > 0.0f ? 3.0f * std::min(std::abs(before[c]), std::abs(after[c])) : 0.0f;
                around[c] = around[c] * before[c] > 0.0f ? std::clamp(around[c], -limit, limit) : 0.0f;
            }
            return parabola(c0, c1) + around;
        };
        std::vector<glm::vec3> from(k), to(k);
        for (std::size_t j = 0; j < k; ++j) {
            from[j] = slope(i, j) * span;
            to[j] = slope(i + 1, j) * span;
        }
        for (int step = 1; step < kStepsPerSpan; ++step) {
            const float t = static_cast<float>(step) / kStepsPerSpan, t2 = t * t, t3 = t2 * t;
            std::vector<glm::vec3> r(k);
            for (std::size_t j = 0; j < k; ++j) {
                r[j] = ring[i][j] * (2 * t3 - 3 * t2 + 1) + from[j] * (t3 - 2 * t2 + t) + ring[i + 1][j] * (3 * t2 - 2 * t3) + to[j] * (t3 - t2);
            }
            add_ring(r);
        }
    }
    add_ring(ring[n - 1]);
    if (ends == LoftEnds::Round) cap_rings(n - 1, tangent[n - 1], false);

    for (std::size_t i = 0; i + 1 < rings; ++i) {
        for (std::size_t j = 0; j < k; ++j) {
            const auto a = static_cast<std::uint32_t>(i * k + j), b = static_cast<std::uint32_t>(i * k + (j + 1) % k);
            const auto c = a + static_cast<std::uint32_t>(k), d = b + static_cast<std::uint32_t>(k);
            // The shorter diagonal: smoother where the surface twists.
            if (glm::length(m.positions[a] - m.positions[d]) <= glm::length(m.positions[b] - m.positions[c])) {
                m.indices.insert(m.indices.end(), {a, b, d, a, d, c});
            } else {
                m.indices.insert(m.indices.end(), {a, b, c, b, d, c});
            }
        }
    }
    if (ends != LoftEnds::Open) {
        for (const bool last : {false, true}) {
            const std::vector<glm::vec2>& outline = flat[last ? n - 1 : 0];
            manifold::PolygonsIdx polygon(1);
            for (std::size_t j = 0; j < k; ++j) polygon[0].push_back({manifold::vec2(outline[j].x, outline[j].y), static_cast<int>(j)});
            const std::vector<manifold::ivec3> cap = manifold::TriangulateIdx(polygon);
            if (cap.size() != k - 2) throw std::invalid_argument(std::string("the ") + (last ? "last" : "first") + " section must be a simple outline that does not cross itself");
            const auto base = static_cast<std::uint32_t>(last ? (rings - 1) * k : 0);
            for (const manifold::ivec3& t : cap) {
                const auto x = base + static_cast<std::uint32_t>(t[0]), y = base + static_cast<std::uint32_t>(t[1]), z = base + static_cast<std::uint32_t>(t[2]);
                // The sides run (this ring, next point, next ring): the first cap turns the other way.
                if (last) m.indices.insert(m.indices.end(), {x, y, z});
                else m.indices.insert(m.indices.end(), {x, z, y});
            }
        }
    }
    const auto flip = [&] {
        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) std::swap(m.indices[t + 1], m.indices[t + 2]);
    };
    // Counterclockwise with x to the right and y up faces back along the line, unless the hand is the other one.
    if (hand > 0.0f) flip();
    return with_auto_smooth_normals(m);
}

}  // namespace shapeword::ops
