#include "shapeword/ops/sweep.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <manifold/polygon.h>

#include "shapeword/core/path.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

constexpr int kStepsPerSegment = 12;

// Rotates `v` by the smallest rotation taking unit vector `from` to unit vector `to`.
glm::vec3 transport(const glm::vec3& v, const glm::vec3& from, const glm::vec3& to) {
    const float d = glm::dot(from, to);
    if (d > 0.999999f) return v;
    glm::vec3 axis = glm::cross(from, to);
    if (glm::length(axis) < 1e-7f) return -v;  // reversal: no unique rotation
    axis = glm::normalize(axis);
    return glm::angleAxis(std::acos(std::clamp(d, -1.0f, 1.0f)), axis) * v;
}

}  // namespace

std::vector<glm::vec2> circle_profile(float radius, int sides) {
    if (!(radius > 0.0f)) throw std::invalid_argument("radius must be greater than 0");
    if (sides < 3 || sides > 256) throw std::invalid_argument("sides must be between 3 and 256");
    std::vector<glm::vec2> out;
    for (int i = 0; i < sides; ++i) {
        const float a = glm::two_pi<float>() * static_cast<float>(i) / static_cast<float>(sides);
        out.emplace_back(radius * std::cos(a), radius * std::sin(a));
    }
    return out;
}

Mesh make_sweep(const std::vector<glm::vec3>& input, const std::vector<glm::vec2>& profile, bool smooth, bool closed_path,
                const std::vector<float>& input_scales) {
    if (!input_scales.empty() && input_scales.size() != input.size()) throw std::invalid_argument("give one size for each path point");
    for (const float s : input_scales) {
        if (!(s > 0.0f) || !std::isfinite(s)) throw std::invalid_argument("each size along the path must be greater than 0");
    }
    if (profile.size() < 3) throw std::invalid_argument("the profile needs at least 3 points");
    if (profile.size() > 1024 || input.size() > 4096) throw std::invalid_argument("too many points");
    for (const glm::vec3& p : input) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) throw std::invalid_argument("path points must be finite");
    }
    // Drop repeated points (and a repeated first point at the end of a closed path).
    std::vector<glm::vec3> points;
    std::vector<float> point_scales;
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (points.empty() || glm::length(input[i] - points.back()) > 1e-6f) {
            points.push_back(input[i]);
            point_scales.push_back(input_scales.empty() ? 1.0f : input_scales[i]);
        }
    }
    if (closed_path && points.size() > 1 && glm::length(points.front() - points.back()) <= 1e-6f) {
        points.pop_back();
        point_scales.pop_back();
    }
    if (points.size() < (closed_path ? 3u : 2u)) {
        throw std::invalid_argument(closed_path ? "a closed path needs at least 3 distinct points" : "the path needs at least 2 distinct points");
    }

    const bool curved = smooth && points.size() > 2;
    const std::vector<glm::vec3> path = curved ? smooth_path(points, closed_path, kStepsPerSegment) : points;
    const std::size_t n = path.size();
    // The size at each ring: on a curve, eased between the points' sizes (Catmull-Rom on the sizes,
    // never below the smaller neighbor's half).
    std::vector<float> scale(n, 1.0f);
    if (!input_scales.empty()) {
        const std::size_t count = point_scales.size();
        const auto at = [&](long i) {
            if (closed_path) return point_scales[static_cast<std::size_t>((i % static_cast<long>(count) + static_cast<long>(count)) % static_cast<long>(count))];
            return point_scales[static_cast<std::size_t>(std::clamp(i, 0L, static_cast<long>(count) - 1))];
        };
        for (std::size_t i = 0; i < n; ++i) {
            if (!curved) {
                scale[i] = point_scales[i];
                continue;
            }
            const long s = static_cast<long>(i) / kStepsPerSegment;
            const float u = static_cast<float>(static_cast<long>(i) % kStepsPerSegment) / kStepsPerSegment;
            const float p0 = at(s - 1), p1 = at(s), p2 = at(s + 1), p3 = at(s + 2);
            const float u2 = u * u, u3 = u2 * u;
            const float v = 0.5f * (2.0f * p1 + (p2 - p0) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u2 + (3.0f * p1 - p0 - 3.0f * p2 + p3) * u3);
            scale[i] = std::max(v, 0.5f * std::min(p1, p2));
        }
    }

    // Tangents: segment directions, averaged at interior points.
    std::vector<glm::vec3> segment(closed_path ? n : n - 1);
    for (std::size_t i = 0; i < segment.size(); ++i) segment[i] = glm::normalize(path[(i + 1) % n] - path[i]);
    std::vector<glm::vec3> tangent(n);
    std::vector<float> miter(n, 1.0f);  // stretch across the bend so the tube keeps its thickness
    std::vector<glm::vec3> bend(n, glm::vec3(0.0f));
    for (std::size_t i = 0; i < n; ++i) {
        const bool has_in = closed_path || i > 0;
        const bool has_out = closed_path || i + 1 < n;
        const glm::vec3 in = has_in ? segment[(i + segment.size() - 1) % segment.size()] : segment[0];
        const glm::vec3 out = has_out ? segment[i % segment.size()] : segment.back();
        glm::vec3 t = in + out;
        if (glm::length(t) < 1e-5f) throw std::invalid_argument("the path turns back on itself");
        tangent[i] = glm::normalize(t);
        const float c = glm::dot(tangent[i], out);
        if (c < 0.2f) throw std::invalid_argument("the path has a corner sharper than about 160 degrees; round it or add points");
        miter[i] = 1.0f / c;
        const glm::vec3 b = out - in;
        if (glm::length(b) > 1e-6f) bend[i] = glm::normalize(b - tangent[i] * glm::dot(b, tangent[i]));
    }

    // Frames by parallel transport, starting with "up" as close to world +Z as possible.
    std::vector<glm::vec3> up(n);
    glm::vec3 start = glm::vec3(0, 0, 1) - tangent[0] * tangent[0].z;
    if (glm::length(start) < 1e-3f) start = glm::vec3(0, 1, 0) - tangent[0] * tangent[0].y;
    up[0] = glm::normalize(start);
    for (std::size_t i = 1; i < n; ++i) {
        glm::vec3 u = transport(up[i - 1], tangent[i - 1], tangent[i]);
        u = glm::normalize(u - tangent[i] * glm::dot(u, tangent[i]));
        up[i] = u;
    }
    if (closed_path) {
        // Spread the leftover twist evenly so the ring joins without a seam.
        const glm::vec3 back = transport(up[n - 1], tangent[n - 1], tangent[0]);
        const glm::vec3 side0 = glm::cross(tangent[0], up[0]);
        const float twist = std::atan2(glm::dot(back, side0), glm::dot(back, up[0]));
        for (std::size_t i = 0; i < n; ++i) {
            const float a = -twist * static_cast<float>(i) / static_cast<float>(n);
            up[i] = glm::angleAxis(a, tangent[i]) * up[i];
        }
    }

    SharedVertexMesh m;
    const std::size_t k = profile.size();
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3 side = glm::cross(up[i], tangent[i]);
        for (const glm::vec2& q : profile) {
            glm::vec3 offset = (side * q.x + up[i] * q.y) * scale[i];
            const float along_bend = glm::dot(offset, bend[i]);
            offset += bend[i] * along_bend * (miter[i] - 1.0f);
            m.positions.push_back(path[i] + offset);
        }
    }
    const std::size_t rings = closed_path ? n : n - 1;
    for (std::size_t i = 0; i < rings; ++i) {
        const std::uint32_t r0 = static_cast<std::uint32_t>(i * k);
        const std::uint32_t r1 = static_cast<std::uint32_t>(((i + 1) % n) * k);
        for (std::size_t j = 0; j < k; ++j) {
            const std::uint32_t a = r0 + static_cast<std::uint32_t>(j), b = r0 + static_cast<std::uint32_t>((j + 1) % k);
            const std::uint32_t c = r1 + static_cast<std::uint32_t>((j + 1) % k), d = r1 + static_cast<std::uint32_t>(j);
            m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
        }
    }
    if (!closed_path) {
        manifold::PolygonsIdx polygon(1);
        for (std::size_t j = 0; j < k; ++j) polygon[0].push_back({manifold::vec2(profile[j].x, profile[j].y), static_cast<int>(j)});
        double area = 0.0;
        for (std::size_t j = 0; j < k; ++j) {
            const glm::vec2 a = profile[j], b = profile[(j + 1) % k];
            area += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
        }
        if (area < 0.0) std::reverse(polygon[0].begin(), polygon[0].end());
        const std::vector<manifold::ivec3> cap = manifold::TriangulateIdx(polygon);
        if (cap.size() != k - 2) throw std::invalid_argument("the profile must be a simple outline that does not cross itself");
        const std::uint32_t last = static_cast<std::uint32_t>((n - 1) * k);
        for (const manifold::ivec3& t : cap) {
            // Triangles come out counter-clockwise in the profile plane; for a clockwise profile
            // (reversed above) swap two corners so caps keep the same winding as the sides.
            auto x = static_cast<std::uint32_t>(t[0]), y = static_cast<std::uint32_t>(t[1]), z = static_cast<std::uint32_t>(t[2]);
            if (area < 0.0) std::swap(y, z);
            m.indices.insert(m.indices.end(), {x, z, y});                      // start cap, facing back
            m.indices.insert(m.indices.end(), {last + x, last + y, last + z});  // end cap, facing forward
        }
    }

    Mesh result = with_auto_smooth_normals(m);
    if (signed_volume(result) < 0.0) {
        for (std::size_t t = 0; t + 2 < m.indices.size(); t += 3) std::swap(m.indices[t + 1], m.indices[t + 2]);
        result = with_auto_smooth_normals(m);
    }
    return result;
}

}  // namespace shapeword::ops
