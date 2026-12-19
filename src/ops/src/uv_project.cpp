#include "shapeword/ops/uv_project.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <tuple>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

#include "shapeword/ops/pattern.hpp"

namespace shapeword::ops {
namespace {

constexpr float kTwoPi = glm::two_pi<float>();
constexpr float kSmartAngle = 66.0f;  // degrees: faces bending more than this from a patch start a new one

// Two axes across `axis` so that (across, up, axis) is right-handed.
void across_axes(int axis, int& u, int& v) {
    u = (axis + 1) % 3;
    v = (axis + 2) % 3;
}

glm::vec3 face_normal(const Mesh& mesh, std::size_t t) {
    const glm::vec3 a = mesh.positions[mesh.indices[t]], b = mesh.positions[mesh.indices[t + 1]], c = mesh.positions[mesh.indices[t + 2]];
    const glm::vec3 n = glm::cross(b - a, c - a);
    return glm::length(n) > 0.0f ? glm::normalize(n) : glm::vec3(0, 0, 1);
}

float face_area(const Mesh& mesh, std::size_t t) {
    const glm::vec3 a = mesh.positions[mesh.indices[t]], b = mesh.positions[mesh.indices[t + 1]], c = mesh.positions[mesh.indices[t + 2]];
    return 0.5f * glm::length(glm::cross(b - a, c - a));
}

// Wrapped coordinates of one triangle must not jump across the seam: shift the low ones by one turn.
void unwrap_seam(std::array<glm::vec2, 3>& uv) {
    const float low = std::min({uv[0].x, uv[1].x, uv[2].x}), high = std::max({uv[0].x, uv[1].x, uv[2].x});
    if (high - low <= 0.5f) return;
    for (glm::vec2& c : uv) {
        if (c.x < 0.5f) c.x += 1.0f;
    }
}

// The angle around the axis as a fraction of a turn: 0.5 faces the front (-v), the seam is at the back.
float turn_of(const glm::vec3& d, int u, int v) {
    float t = (std::atan2(d[v], d[u]) + glm::half_pi<float>()) / kTwoPi + 0.5f;
    t -= std::floor(t);
    return t;
}

// Smart projection: patches of faces that face nearly the same way, each laid flat and packed.
std::vector<std::array<glm::vec2, 3>> smart_uvs(const Mesh& mesh) {
    const std::size_t triangles = mesh.indices.size() / 3;
    // Neighbors through shared edges, by position (vertices split for sharp edges count as one).
    const Bounds bounds = mesh.bounds();
    const float cell = std::max(1e-6f, 1e-5f * glm::length(bounds.size()));
    std::map<std::tuple<long long, long long, long long>, std::uint32_t> places;
    std::vector<std::uint32_t> place(mesh.positions.size());
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        const glm::vec3 q = glm::round(mesh.positions[i] / cell);
        place[i] = places.emplace(std::make_tuple(static_cast<long long>(q.x), static_cast<long long>(q.y), static_cast<long long>(q.z)),
                                  static_cast<std::uint32_t>(places.size()))
                       .first->second;
    }
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> edge_faces;
    for (std::size_t t = 0; t < triangles; ++t) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t a = place[mesh.indices[3 * t + static_cast<std::size_t>(k)]];
            const std::uint32_t b = place[mesh.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)]];
            edge_faces[{std::min(a, b), std::max(a, b)}].push_back(static_cast<std::uint32_t>(t));
        }
    }
    std::vector<glm::vec3> normals(triangles);
    std::vector<float> areas(triangles);
    for (std::size_t t = 0; t < triangles; ++t) {
        normals[t] = face_normal(mesh, 3 * t);
        areas[t] = face_area(mesh, 3 * t);
    }
    // Grow patches from the largest faces.
    std::vector<std::uint32_t> order(triangles);
    for (std::size_t t = 0; t < triangles; ++t) order[t] = static_cast<std::uint32_t>(t);
    std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return areas[a] > areas[b]; });
    const float limit = std::cos(glm::radians(kSmartAngle));
    std::vector<int> chart(triangles, -1);
    std::vector<glm::vec3> chart_normal;
    for (const std::uint32_t seed : order) {
        if (chart[seed] >= 0) continue;
        const int id = static_cast<int>(chart_normal.size());
        chart_normal.push_back(normals[seed]);
        std::vector<std::uint32_t> stack{seed};
        chart[seed] = id;
        while (!stack.empty()) {
            const std::uint32_t t = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t a = place[mesh.indices[3 * t + static_cast<std::size_t>(k)]];
                const std::uint32_t b = place[mesh.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)]];
                for (const std::uint32_t other : edge_faces[{std::min(a, b), std::max(a, b)}]) {
                    if (chart[other] < 0 && glm::dot(normals[other], chart_normal[static_cast<std::size_t>(id)]) >= limit) {
                        chart[other] = id;
                        stack.push_back(other);
                    }
                }
            }
        }
    }
    // Lay each patch flat, upright where it can be, and readable from outside.
    const std::size_t charts = chart_normal.size();
    std::vector<std::array<glm::vec2, 3>> uv(triangles);
    std::vector<glm::vec2> low(charts, glm::vec2(std::numeric_limits<float>::max())), high(charts, glm::vec2(-std::numeric_limits<float>::max()));
    for (std::size_t t = 0; t < triangles; ++t) {
        const glm::vec3 n = chart_normal[static_cast<std::size_t>(chart[t])];
        glm::vec3 up = std::abs(n.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
        up = glm::normalize(up - n * glm::dot(up, n));
        const glm::vec3 right = glm::cross(up, n);
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 p = mesh.positions[mesh.indices[3 * t + static_cast<std::size_t>(k)]];
            uv[t][static_cast<std::size_t>(k)] = glm::vec2(glm::dot(p, right), glm::dot(p, up));
            low[static_cast<std::size_t>(chart[t])] = glm::min(low[static_cast<std::size_t>(chart[t])], uv[t][static_cast<std::size_t>(k)]);
            high[static_cast<std::size_t>(chart[t])] = glm::max(high[static_cast<std::size_t>(chart[t])], uv[t][static_cast<std::size_t>(k)]);
        }
    }
    // A slanted patch (a roof's gable end, a chamfer at an angle) is turned to fill its box when
    // that makes the box at least 15% smaller; upright patches stay upright for the texture.
    {
        std::vector<std::vector<std::size_t>> triangles_of(charts);
        for (std::size_t t = 0; t < triangles; ++t) triangles_of[static_cast<std::size_t>(chart[t])].push_back(t);
        for (std::size_t c = 0; c < charts; ++c) {
            const glm::vec2 size = high[c] - low[c];
            const float upright = size.x * size.y;
            if (!(upright > 0.0f)) continue;
            float best_area = upright * 0.85f, best_angle = 0.0f;
            for (int step = 1; step < 18; ++step) {
                const float angle = glm::radians(5.0f * static_cast<float>(step));
                const float cs = std::cos(angle), sn = std::sin(angle);
                glm::vec2 lo(std::numeric_limits<float>::max()), hi(-std::numeric_limits<float>::max());
                for (const std::size_t t : triangles_of[c]) {
                    for (const glm::vec2& p : uv[t]) {
                        const glm::vec2 q(cs * p.x - sn * p.y, sn * p.x + cs * p.y);
                        lo = glm::min(lo, q);
                        hi = glm::max(hi, q);
                    }
                }
                const float area = (hi.x - lo.x) * (hi.y - lo.y);
                if (area < best_area) {
                    best_area = area;
                    best_angle = angle;
                }
            }
            if (best_angle == 0.0f) continue;
            const float cs = std::cos(best_angle), sn = std::sin(best_angle);
            low[c] = glm::vec2(std::numeric_limits<float>::max());
            high[c] = glm::vec2(-std::numeric_limits<float>::max());
            for (const std::size_t t : triangles_of[c]) {
                for (glm::vec2& p : uv[t]) {
                    p = glm::vec2(cs * p.x - sn * p.y, sn * p.x + cs * p.y);
                    low[c] = glm::min(low[c], p);
                    high[c] = glm::max(high[c], p);
                }
            }
        }
    }
    // Pack the patches' boxes in rows, tallest first, into a square as small as they fit in.
    std::vector<std::size_t> by_height(charts);
    double total = 0.0;
    float widest = 0.0f;
    for (std::size_t c = 0; c < charts; ++c) {
        by_height[c] = c;
        const glm::vec2 size = high[c] - low[c];
        total += static_cast<double>(size.x) * size.y;
        widest = std::max(widest, size.x);
    }
    std::stable_sort(by_height.begin(), by_height.end(), [&](std::size_t a, std::size_t b) { return high[a].y - low[a].y > high[b].y - low[b].y; });
    const float margin = 0.02f * static_cast<float>(std::sqrt(std::max(total, 1e-12)));
    std::vector<glm::vec2> origin(charts);
    float side = std::max(static_cast<float>(std::sqrt(total)) * 1.1f, widest + 2.0f * margin);
    for (int attempt = 0; attempt < 64; ++attempt) {
        float x = margin, y = margin, row = 0.0f;
        for (const std::size_t c : by_height) {
            const glm::vec2 size = high[c] - low[c];
            if (x + size.x + margin > side) {
                x = margin;
                y += row + margin;
                row = 0.0f;
            }
            origin[c] = glm::vec2(x, y);
            x += size.x + margin;
            row = std::max(row, size.y);
        }
        if (y + row + margin <= side) break;
        side *= 1.1f;
    }
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::size_t c = static_cast<std::size_t>(chart[t]);
        for (glm::vec2& p : uv[t]) {
            const glm::vec2 placed = (p - low[c] + origin[c]) / side;
            p = glm::vec2(placed.x, 1.0f - placed.y);
        }
    }
    return uv;
}

}  // namespace

Mesh project_uvs(const Mesh& mesh, UvProjection projection, int axis, float tile_size) {
    if (axis < 0 || axis > 2) throw std::invalid_argument("the projection axis must be x, y or z");
    const std::size_t triangles = mesh.indices.size() / 3;
    const Bounds bounds = mesh.bounds();
    const glm::vec3 center = bounds.center(), size = bounds.size();
    int u = 0, v = 0;
    across_axes(axis, u, v);

    std::vector<std::array<glm::vec2, 3>> uv;
    if (projection == UvProjection::Smart) {
        uv = smart_uvs(mesh);
    } else {
        uv.resize(triangles);
        for (std::size_t t = 0; t < triangles; ++t) {
            const glm::vec3 n = face_normal(mesh, 3 * t);
            for (int k = 0; k < 3; ++k) {
                const glm::vec3 p = mesh.positions[mesh.indices[3 * t + static_cast<std::size_t>(k)]];
                glm::vec2& out = uv[t][static_cast<std::size_t>(k)];
                switch (projection) {
                    case UvProjection::Box:
                        out = image_uv(p, n, tile_size > 0.0f ? ImageMapping::Tile : ImageMapping::Fit, tile_size, 1.0f, bounds);
                        break;
                    case UvProjection::Plane: {
                        // Seen along the axis: z from above (x right, y up), y from the front (x right,
                        // z up), x from the right side (y right, z up).
                        const int across = axis == 2 ? 0 : axis == 1 ? 0 : 1;
                        const int up = axis == 2 ? 1 : 2;
                        const float a = p[across], b = p[up];
                        if (tile_size > 0.0f) {
                            out = glm::vec2(a / tile_size, -b / tile_size);
                        } else {
                            out = glm::vec2((a - bounds.min[across]) / std::max(size[across], 1e-6f),
                                            1.0f - (b - bounds.min[up]) / std::max(size[up], 1e-6f));
                        }
                        break;
                    }
                    case UvProjection::Cylinder:
                    case UvProjection::Sphere: {
                        const glm::vec3 d = p - center;
                        const float turn = turn_of(d, u, v);
                        float height = 0.0f;
                        if (projection == UvProjection::Cylinder) {
                            height = (p[axis] - bounds.min[axis]) / std::max(size[axis], 1e-6f);
                        } else {
                            const float r = glm::length(d);
                            height = r > 0.0f ? 0.5f + std::asin(std::clamp(d[axis] / r, -1.0f, 1.0f)) / glm::pi<float>() : 0.5f;
                        }
                        out = glm::vec2(turn, 1.0f - height);
                        break;
                    }
                    case UvProjection::Smart:
                        break;
                }
            }
            if (projection == UvProjection::Cylinder || projection == UvProjection::Sphere) {
                // Corners on the axis itself (poles, cap centers) take the turn of the others.
                std::array<bool, 3> on_axis{};
                for (int k = 0; k < 3; ++k) {
                    const glm::vec3 d = mesh.positions[mesh.indices[3 * t + static_cast<std::size_t>(k)]] - center;
                    const float off = std::hypot(d[u], d[v]);
                    on_axis[static_cast<std::size_t>(k)] = off < 1e-5f * std::max(1.0f, glm::length(size));
                }
                unwrap_seam(uv[t]);
                float sum = 0.0f;
                int count = 0;
                for (int k = 0; k < 3; ++k) {
                    if (!on_axis[static_cast<std::size_t>(k)]) {
                        sum += uv[t][static_cast<std::size_t>(k)].x;
                        ++count;
                    }
                }
                for (int k = 0; k < 3; ++k) {
                    if (on_axis[static_cast<std::size_t>(k)] && count > 0) uv[t][static_cast<std::size_t>(k)].x = sum / static_cast<float>(count);
                }
            }
        }
    }

    // Rebuild the vertices: one per original vertex and coordinate, so seams split and nothing else does.
    Mesh out;
    out.indices.reserve(mesh.indices.size());
    std::map<std::tuple<std::uint32_t, std::int64_t, std::int64_t>, std::uint32_t> made;
    const bool has_normals = mesh.normals.size() == mesh.positions.size();
    for (std::size_t t = 0; t < triangles; ++t) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t original = mesh.indices[3 * t + static_cast<std::size_t>(k)];
            const glm::vec2 c = uv[t][static_cast<std::size_t>(k)];
            const auto key = std::make_tuple(original, static_cast<std::int64_t>(std::llround(static_cast<double>(c.x) * 1e6)),
                                             static_cast<std::int64_t>(std::llround(static_cast<double>(c.y) * 1e6)));
            auto [it, inserted] = made.emplace(key, static_cast<std::uint32_t>(out.positions.size()));
            if (inserted) {
                out.positions.push_back(mesh.positions[original]);
                if (has_normals) out.normals.push_back(mesh.normals[original]);
                out.uvs.push_back(c);
            }
            out.indices.push_back(it->second);
        }
    }
    if (!has_normals) out.normals.assign(out.positions.size(), glm::vec3(0, 0, 1));
    return out;
}

}  // namespace shapeword::ops
