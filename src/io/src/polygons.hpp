#pragma once

// Polygon helpers shared by the importers.

#include <array>
#include <cstddef>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

namespace shapeword::io::detail {

// Splits a polygon into triangles: a fan when it is convex, ear clipping (on its best-fitting
// plane) when it is not.
inline void triangulate_polygon(const std::vector<glm::dvec3>& p, std::vector<std::array<std::size_t, 3>>& out) {
    const std::size_t n = p.size();
    if (n == 3) {
        out.push_back({0, 1, 2});
        return;
    }
    glm::dvec3 normal(0.0);
    for (std::size_t i = 0; i < n; ++i) normal += glm::cross(p[i], p[(i + 1) % n]);
    if (glm::length(normal) == 0.0) {
        for (std::size_t i = 1; i + 1 < n; ++i) out.push_back({0, i, i + 1});
        return;
    }
    normal = glm::normalize(normal);
    bool convex = true;
    for (std::size_t i = 0; i < n && convex; ++i) {
        convex = glm::dot(glm::cross(p[(i + 1) % n] - p[i], p[(i + 2) % n] - p[(i + 1) % n]), normal) >= -1e-12;
    }
    if (convex) {
        for (std::size_t i = 1; i + 1 < n; ++i) out.push_back({0, i, i + 1});
        return;
    }
    std::vector<std::size_t> left(n);
    for (std::size_t i = 0; i < n; ++i) left[i] = i;
    std::size_t guard = 0;
    while (left.size() > 3 && guard++ < 4 * n * n) {
        bool clipped = false;
        for (std::size_t k = 0; k < left.size(); ++k) {
            const std::size_t a = left[(k + left.size() - 1) % left.size()], b = left[k], c = left[(k + 1) % left.size()];
            if (glm::dot(glm::cross(p[b] - p[a], p[c] - p[b]), normal) <= 0.0) continue;
            bool inside = false;
            for (const std::size_t q : left) {
                if (q == a || q == b || q == c) continue;
                const auto side = [&](const glm::dvec3& u, const glm::dvec3& v) { return glm::dot(glm::cross(v - u, p[q] - u), normal); };
                if (side(p[a], p[b]) >= 0.0 && side(p[b], p[c]) >= 0.0 && side(p[c], p[a]) >= 0.0) {
                    inside = true;
                    break;
                }
            }
            if (inside) continue;
            out.push_back({a, b, c});
            left.erase(left.begin() + static_cast<std::ptrdiff_t>(k));
            clipped = true;
            break;
        }
        if (!clipped) break;
    }
    for (std::size_t i = 1; i + 1 < left.size(); ++i) out.push_back({left[0], left[i], left[i + 1]});
}

}  // namespace shapeword::io::detail
