#include "shapeword/ops/uv_project.hpp"

#include <algorithm>
#include <atomic>
#include <thread>
#include <cstdio>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

#include "shapeword/core/cores.hpp"
#include "shapeword/ops/pattern.hpp"
#include "sparse_cholesky.hpp"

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

// Turns each patch to the angle where its box is smallest (when that makes it at most `keep` of its
// size as laid out), then packs the boxes in rows, tallest first, into a square as small as they fit
// in, with a small margin. `uv` is in meters with v up; the result is glTF's 0..1 with v down.
void pack(std::vector<std::array<glm::vec2, 3>>& uv, const std::vector<int>& chart, std::size_t charts, float keep) {
    const std::size_t triangles = uv.size();
    std::vector<glm::vec2> low(charts, glm::vec2(std::numeric_limits<float>::max())), high(charts, glm::vec2(-std::numeric_limits<float>::max()));
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::size_t c = static_cast<std::size_t>(chart[t]);
        for (const glm::vec2& p : uv[t]) {
            low[c] = glm::min(low[c], p);
            high[c] = glm::max(high[c], p);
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
            float best_area = upright * keep, best_angle = 0.0f;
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
    float widest = 0.0f, tallest = 0.0f;
    for (std::size_t c = 0; c < charts; ++c) {
        by_height[c] = c;
        const glm::vec2 size = high[c] - low[c];
        total += static_cast<double>(size.x) * size.y;
        widest = std::max(widest, size.x), tallest = std::max(tallest, size.y);
    }
    std::stable_sort(by_height.begin(), by_height.end(), [&](std::size_t a, std::size_t b) { return high[a].y - low[a].y > high[b].y - low[b].y; });
    const float margin = 0.02f * static_cast<float>(std::sqrt(std::max(total, 1e-12)));
    std::vector<glm::vec2> origin(charts);
    float side = std::max(static_cast<float>(std::sqrt(total)) * 1.02f, std::max(widest, tallest) + 2.0f * margin);
    for (int attempt = 0; attempt < 200; ++attempt) {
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
        side *= 1.02f;
    }
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::size_t c = static_cast<std::size_t>(chart[t]);
        for (glm::vec2& p : uv[t]) {
            const glm::vec2 placed = (p - low[c] + origin[c]) / side;
            p = glm::vec2(placed.x, 1.0f - placed.y);
        }
    }
}

// Splits the patches that would cover themselves when laid flat (an animal's front legs lie over its
// belly: both face the front and hang together), so that no two places share a piece of a picture.
// Patches grow over the surface from their first face; a face that would come to lie over, or right
// beside, one of the same patch at another depth is left for a patch of its own. A patch that does
// not cover itself stays as it is.
void split_overlaps(const Mesh& mesh, const std::vector<std::uint32_t>& place, const std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>>& edge_faces,
                    const std::vector<std::array<glm::vec2, 3>>& uv, const std::vector<float>& areas, std::vector<int>& chart, std::vector<glm::vec3>& chart_normal) {
    const std::size_t triangles = chart.size(), whole = chart_normal.size();
    double total = 0.0;
    for (const float a : areas) total += a;
    if (!(total > 0.0)) return;
    const float fine = 1.1f * static_cast<float>(std::sqrt(total)) / 1024.0f;  // about two pixels of a 2048 picture
    std::vector<std::vector<std::uint32_t>> faces_of(whole);
    for (std::size_t t = 0; t < triangles; ++t) faces_of[static_cast<std::size_t>(chart[t])].push_back(static_cast<std::uint32_t>(t));
    std::vector<int> refused(triangles, -1);
    std::vector<float> depths;
    std::vector<std::uint32_t> cells, queue;
    struct Spot {
        std::uint32_t face = UINT32_MAX;
        float depth = 0.0f;
    };
    std::vector<Spot> grid;
    for (std::size_t c = 0; c < whole; ++c) {
        if (faces_of[c].size() < 3) continue;
        const glm::vec3 n = chart_normal[c];
        glm::vec2 low(std::numeric_limits<float>::max()), high(-std::numeric_limits<float>::max());
        for (const std::uint32_t t : faces_of[c]) {
            for (const glm::vec2& p : uv[t]) low = glm::min(low, p), high = glm::max(high, p);
        }
        const glm::vec2 size = high - low;
        constexpr float kMostCells = 1.6e7f;
        const float h = std::max({fine, std::sqrt(size.x * size.y / kMostCells), std::max(size.x, size.y) / kMostCells * 4.0f});
        const int nx = static_cast<int>(size.x / h) + 1, ny = static_cast<int>(size.y / h) + 1;
        grid.assign(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny), {});
        for (const std::uint32_t t : faces_of[c]) chart[t] = -1;
        bool first = true;
        for (const std::uint32_t seed : faces_of[c]) {
            if (chart[seed] >= 0) continue;
            const int id = first ? static_cast<int>(c) : static_cast<int>(chart_normal.size());
            if (!first) chart_normal.push_back(n);
            first = false;
            queue.assign(1, seed);
            chart[seed] = id;
            for (std::size_t at = 0; at < queue.size(); ++at) {
                const std::uint32_t t = queue[at];
                const auto corner = [&](std::uint32_t f, int k) { return mesh.indices[3 * static_cast<std::size_t>(f) + static_cast<std::size_t>(k)]; };
                glm::vec2 q[3];
                glm::vec3 deep;
                for (int k = 0; k < 3; ++k) q[k] = (uv[t][static_cast<std::size_t>(k)] - low) / h, deep[k] = glm::dot(mesh.positions[corner(t, k)], n) / h;
                const float shallow = std::min({deep.x, deep.y, deep.z}), deepest = std::max({deep.x, deep.y, deep.z});
                const glm::vec2 e1 = q[1] - q[0], e2 = q[2] - q[0];
                const float area = e1.x * e2.y - e1.y * e2.x;
                const float slack = 0.71f * std::max({glm::length(e1), glm::length(e2), glm::length(q[2] - q[1])}) / std::max(std::abs(area), 1e-9f);
                const int x0 = std::clamp(static_cast<int>(std::min({q[0].x, q[1].x, q[2].x})), 0, nx - 1), x1 = std::clamp(static_cast<int>(std::max({q[0].x, q[1].x, q[2].x})), 0, nx - 1);
                const int y0 = std::clamp(static_cast<int>(std::min({q[0].y, q[1].y, q[2].y})), 0, ny - 1), y1 = std::clamp(static_cast<int>(std::max({q[0].y, q[1].y, q[2].y})), 0, ny - 1);
                cells.clear();
                bool covers = false;
                depths.clear();
                for (int y = y0; y <= y1 && !covers; ++y) {
                    for (int x = x0; x <= x1 && !covers; ++x) {
                        float depth = 0.5f * (shallow + deepest);
                        if (std::abs(area) > 1e-9f) {
                            const glm::vec2 d = glm::vec2(x, y) + 0.5f - q[0];
                            const float u = (d.x * e2.y - d.y * e2.x) / area, v = (e1.x * d.y - e1.y * d.x) / area;
                            if (u < -slack || v < -slack || u + v > 1.0f + slack) continue;
                            depth = std::clamp(deep.x + (deep.y - deep.x) * u + (deep.z - deep.x) * v, shallow, deepest);
                        }
                        for (int j = std::max(0, y - 2); j <= std::min(ny - 1, y + 2) && !covers; ++j) {
                            for (int i = std::max(0, x - 2); i <= std::min(nx - 1, x + 2); ++i) {
                                const Spot& spot = grid[static_cast<std::size_t>(j) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(i)];
                                if (spot.face == UINT32_MAX || chart[spot.face] != id) continue;
                                // As far as a surface within the angle of the patch can rise over that way.
                                const float rise = 3.5f * (1.0f + glm::length(glm::vec2(i - x, j - y)));
                                if (std::abs(spot.depth - depth) <= rise) continue;
                                bool touches = false;
                                for (int a = 0; a < 3; ++a) {
                                    for (int b = 0; b < 3; ++b) touches = touches || place[corner(t, a)] == place[corner(spot.face, b)];
                                }
                                if (!touches) {
                                    covers = true;
                                    break;
                                }
                            }
                        }
                        cells.push_back(static_cast<std::uint32_t>(y) * static_cast<std::uint32_t>(nx) + static_cast<std::uint32_t>(x));
                        depths.push_back(depth);
                    }
                }
                if (covers) {
                    chart[t] = -1;
                    refused[t] = id;
                    continue;
                }
                for (std::size_t k = 0; k < cells.size(); ++k) {
                    Spot& spot = grid[cells[k]];
                    if (spot.face == UINT32_MAX || chart[spot.face] != id) spot = {t, depths[k]};
                }
                for (int k = 0; k < 3; ++k) {
                    const std::uint32_t a = place[corner(t, k)], b = place[corner(t, (k + 1) % 3)];
                    for (const std::uint32_t other : edge_faces.at({std::min(a, b), std::max(a, b)})) {
                        if (chart[other] >= 0 || refused[other] == id) continue;
                        chart[other] = id;
                        queue.push_back(other);
                    }
                }
            }
        }
    }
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
    // Projection directions, as Blender's smart projection: start with the largest face's, then keep
    // adding the normal of the face worst served until every face is within the angle of one; then
    // turn each direction toward the faces it serves (their area-weighted mean normal), a few
    // times. Faces then lie flat with little stretch, not squashed at a patch's edge.
    constexpr std::size_t kMaxDirections = 256;
    const float limit = std::cos(glm::radians(kSmartAngle));
    std::vector<glm::vec3> directions;
    std::vector<float> best(triangles, -2.0f);
    std::size_t largest = 0;
    for (std::size_t t = 1; t < triangles; ++t) {
        if (areas[t] > areas[largest]) largest = t;
    }
    for (std::size_t next = largest; triangles > 0 && directions.size() < kMaxDirections;) {
        directions.push_back(normals[next]);
        float worst = 2.0f;
        for (std::size_t t = 0; t < triangles; ++t) {
            best[t] = std::max(best[t], glm::dot(normals[t], directions.back()));
            if (areas[t] > 0.0f && best[t] < worst) {
                worst = best[t];
                next = t;
            }
        }
        if (worst >= limit) break;
    }
    std::vector<std::uint32_t> served(triangles, 0);
    const auto assign = [&]() {
        for (std::size_t t = 0; t < triangles; ++t) {
            float most = -2.0f;
            for (std::size_t d = 0; d < directions.size(); ++d) {
                const float c = glm::dot(normals[t], directions[d]);
                if (c > most) {
                    most = c;
                    served[t] = static_cast<std::uint32_t>(d);
                }
            }
        }
    };
    for (int round = 0; round < 3; ++round) {
        assign();
        std::vector<glm::vec3> sum(directions.size(), glm::vec3(0.0f));
        for (std::size_t t = 0; t < triangles; ++t) sum[served[t]] += normals[t] * areas[t];
        for (std::size_t d = 0; d < directions.size(); ++d) {
            if (glm::length(sum[d]) > 1e-20f) directions[d] = glm::normalize(sum[d]);
        }
    }
    assign();
    // Patches: faces joined through edges that share a direction.
    std::vector<int> chart(triangles, -1);
    std::vector<glm::vec3> chart_normal;
    for (std::size_t seed = 0; seed < triangles; ++seed) {
        if (chart[seed] >= 0) continue;
        const int id = static_cast<int>(chart_normal.size());
        chart_normal.push_back(directions[served[seed]]);
        std::vector<std::uint32_t> stack{static_cast<std::uint32_t>(seed)};
        chart[seed] = id;
        while (!stack.empty()) {
            const std::uint32_t t = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t a = place[mesh.indices[3 * t + static_cast<std::size_t>(k)]];
                const std::uint32_t b = place[mesh.indices[3 * t + static_cast<std::size_t>((k + 1) % 3)]];
                for (const std::uint32_t other : edge_faces[{std::min(a, b), std::max(a, b)}]) {
                    if (chart[other] < 0 && served[other] == served[t]) {
                        chart[other] = id;
                        stack.push_back(other);
                    }
                }
            }
        }
    }
    // Lay each patch flat, upright where it can be, and readable from outside.
    std::vector<std::array<glm::vec2, 3>> uv(triangles);
    for (std::size_t t = 0; t < triangles; ++t) {
        const glm::vec3 n = chart_normal[static_cast<std::size_t>(chart[t])];
        glm::vec3 up = std::abs(n.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
        up = glm::normalize(up - n * glm::dot(up, n));
        const glm::vec3 right = glm::cross(up, n);
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 p = mesh.positions[mesh.indices[3 * t + static_cast<std::size_t>(k)]];
            uv[t][static_cast<std::size_t>(k)] = glm::vec2(glm::dot(p, right), glm::dot(p, up));
        }
    }
    split_overlaps(mesh, place, edge_faces, uv, areas, chart, chart_normal);
    pack(uv, chart, chart_normal.size(), 0.85f);
    return uv;
}

// ---- Unwrap: seams, patches that lie flat as discs, least squares conformal maps ----

constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

// Faces joined through edges, with vertices at the same place counted as one.
struct Topology {
    std::vector<std::uint32_t> place;            // per vertex
    std::vector<glm::vec3> place_position;       // per place
    std::vector<std::uint32_t> corner_edge;      // per corner 3t+k: the edge from corner k to k+1
    std::vector<std::array<std::uint32_t, 2>> edge_places;
    std::vector<std::array<std::uint32_t, 2>> edge_faces;  // the first two faces; kNone if fewer
    std::vector<std::uint32_t> edge_count;
    std::vector<std::uint8_t> seam;              // per edge: patches part here
};

Topology build_topology(const Mesh& mesh) {
    Topology top;
    const std::size_t triangles = mesh.indices.size() / 3;
    const Bounds bounds = mesh.bounds();
    const float cell = std::max(1e-6f, 1e-5f * glm::length(bounds.size()));
    std::unordered_map<std::uint64_t, std::uint32_t> places;
    places.reserve(mesh.positions.size());
    top.place.resize(mesh.positions.size());
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        const glm::vec3 q = glm::round(mesh.positions[i] / cell);
        const auto part = [](float v) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(v) & 0x1fffff); };
        const std::uint64_t key = part(q.x) | (part(q.y) << 21) | (part(q.z) << 42);
        const auto [it, inserted] = places.emplace(key, static_cast<std::uint32_t>(top.place_position.size()));
        if (inserted) top.place_position.push_back(mesh.positions[i]);
        top.place[i] = it->second;
    }
    std::unordered_map<std::uint64_t, std::uint32_t> edges;
    edges.reserve(mesh.indices.size());
    top.corner_edge.resize(mesh.indices.size());
    std::vector<std::uint8_t> twisted;  // the two faces run the edge the same way: one is turned over
    for (std::size_t t = 0; t < triangles; ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t a = top.place[mesh.indices[3 * t + k]], b = top.place[mesh.indices[3 * t + (k + 1) % 3]];
            const std::uint64_t key = (static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
            const auto [it, inserted] = edges.emplace(key, static_cast<std::uint32_t>(top.edge_places.size()));
            const std::uint32_t e = it->second;
            if (inserted) {
                top.edge_places.push_back({a, b});
                top.edge_faces.push_back({static_cast<std::uint32_t>(t), kNone});
                top.edge_count.push_back(1);
                twisted.push_back(0);
            } else {
                if (top.edge_count[e] == 1) {
                    top.edge_faces[e][1] = static_cast<std::uint32_t>(t);
                    if (top.edge_places[e][0] == a) twisted[e] = 1;
                }
                ++top.edge_count[e];
            }
            top.corner_edge[3 * t + k] = e;
        }
    }
    top.seam.assign(top.edge_places.size(), 0);
    for (std::size_t e = 0; e < top.seam.size(); ++e) {
        if (top.edge_count[e] != 2 || twisted[e]) top.seam[e] = 1;
    }
    return top;
}

// Marks as seams the shortest runs of edges between the vertices nearest each path's points.
void mark_seam_paths(const Topology& top, const std::vector<std::vector<glm::vec3>>& paths, std::vector<std::uint8_t>& seam) {
    if (paths.empty() || top.place_position.empty()) return;
    const std::size_t places = top.place_position.size();
    std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> around(places);  // (other place, edge)
    for (std::size_t e = 0; e < top.edge_places.size(); ++e) {
        around[top.edge_places[e][0]].emplace_back(top.edge_places[e][1], static_cast<std::uint32_t>(e));
        around[top.edge_places[e][1]].emplace_back(top.edge_places[e][0], static_cast<std::uint32_t>(e));
    }
    const auto nearest = [&](const glm::vec3& p) {
        std::uint32_t best = 0;
        float best_d = std::numeric_limits<float>::max();
        for (std::size_t i = 0; i < places; ++i) {
            const float d = glm::dot(top.place_position[i] - p, top.place_position[i] - p);
            if (d < best_d) best_d = d, best = static_cast<std::uint32_t>(i);
        }
        return best;
    };
    std::vector<double> distance(places);
    std::vector<std::uint32_t> via(places);
    for (const std::vector<glm::vec3>& path : paths) {
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
            const std::uint32_t from = nearest(path[i]), to = nearest(path[i + 1]);
            if (from == to) continue;
            std::fill(distance.begin(), distance.end(), std::numeric_limits<double>::max());
            std::fill(via.begin(), via.end(), kNone);
            using Entry = std::pair<double, std::uint32_t>;
            std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
            distance[from] = 0.0;
            queue.emplace(0.0, from);
            while (!queue.empty()) {
                const auto [d, p] = queue.top();
                queue.pop();
                if (p == to) break;
                if (d > distance[p]) continue;
                for (const auto& [q, e] : around[p]) {
                    const double next = d + glm::length(top.place_position[q] - top.place_position[p]);
                    if (next < distance[q]) {
                        distance[q] = next;
                        via[q] = e;
                        queue.emplace(next, q);
                    }
                }
            }
            for (std::uint32_t p = to; p != from && via[p] != kNone;) {
                const std::uint32_t e = via[p];
                seam[e] = 1;
                p = top.edge_places[e][0] == p ? top.edge_places[e][1] : top.edge_places[e][0];
            }
        }
    }
}

// From this many unknowns on, the LSCM system is solved by FrontalCholesky (see solve_directly).
constexpr std::size_t kFrontalUnknowns = 20000;

class Unwrapper {
public:
    Unwrapper(const Mesh& mesh, const Topology& top) : mesh_(mesh), top_(top), seam_(top.seam), slot_(mesh.indices.size() / 3, -1) {}

    bool joinable(std::uint32_t e) const { return !seam_[e]; }

    std::uint32_t across(std::uint32_t t, std::size_t k) const {
        const std::uint32_t e = top_.corner_edge[3 * t + k];
        if (!joinable(e)) return kNone;
        return top_.edge_faces[e][0] == t ? top_.edge_faces[e][1] : top_.edge_faces[e][0];
    }

    // The pieces of `faces` that hang together through joinable edges.
    std::vector<std::vector<std::uint32_t>> pieces(const std::vector<std::uint32_t>& faces) {
        for (std::size_t i = 0; i < faces.size(); ++i) slot_[faces[i]] = -2;
        std::vector<std::vector<std::uint32_t>> out;
        for (const std::uint32_t seed : faces) {
            if (slot_[seed] != -2) continue;
            out.emplace_back();
            std::vector<std::uint32_t> stack{seed};
            slot_[seed] = -3;
            while (!stack.empty()) {
                const std::uint32_t t = stack.back();
                stack.pop_back();
                out.back().push_back(t);
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t o = across(t, k);
                    if (o != kNone && slot_[o] == -2) {
                        slot_[o] = -3;
                        stack.push_back(o);
                    }
                }
            }
        }
        for (const std::uint32_t t : faces) slot_[t] = -1;
        return out;
    }

    // Splits a piece in two around its two faces farthest apart.
    std::array<std::vector<std::uint32_t>, 2> split(const std::vector<std::uint32_t>& faces) {
        for (std::size_t i = 0; i < faces.size(); ++i) slot_[faces[i]] = static_cast<int>(i);
        std::vector<glm::vec3> center(faces.size());
        for (std::size_t i = 0; i < faces.size(); ++i) {
            const std::size_t t = faces[i];
            center[i] = (mesh_.positions[mesh_.indices[3 * t]] + mesh_.positions[mesh_.indices[3 * t + 1]] + mesh_.positions[mesh_.indices[3 * t + 2]]) / 3.0f;
        }
        const auto distances = [&](std::size_t from) {
            std::vector<double> d(faces.size(), std::numeric_limits<double>::max());
            using Entry = std::pair<double, std::size_t>;
            std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
            d[from] = 0.0;
            queue.emplace(0.0, from);
            while (!queue.empty()) {
                const auto [di, i] = queue.top();
                queue.pop();
                if (di > d[i]) continue;
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t o = across(faces[i], k);
                    if (o == kNone || slot_[o] < 0) continue;
                    const std::size_t j = static_cast<std::size_t>(slot_[o]);
                    const double next = di + glm::length(center[j] - center[i]);
                    if (next < d[j]) {
                        d[j] = next;
                        queue.emplace(next, j);
                    }
                }
            }
            return d;
        };
        const auto farthest = [](const std::vector<double>& d) {
            std::size_t best = 0;
            for (std::size_t i = 0; i < d.size(); ++i) {
                if (d[i] != std::numeric_limits<double>::max() && d[i] > d[best]) best = i;
            }
            return best;
        };
        const std::size_t a = farthest(distances(0));
        const std::vector<double> from_a = distances(a);
        const std::vector<double> from_b = distances(farthest(from_a));
        std::vector<std::uint8_t> half(faces.size());
        for (std::size_t i = 0; i < faces.size(); ++i) half[i] = from_a[i] <= from_b[i] ? 0 : 1;
        // Straighten the cut: a face with two or three neighbors in the other half joins it, so the
        // seam runs along edges instead of zigzagging through the triangles.
        for (int pass = 0; pass < 6; ++pass) {
            std::vector<std::uint8_t> next = half;
            bool changed = false;
            for (std::size_t i = 0; i < faces.size(); ++i) {
                int other = 0;
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t o = across(faces[i], k);
                    if (o != kNone && slot_[o] >= 0 && half[static_cast<std::size_t>(slot_[o])] != half[i]) ++other;
                }
                if (other >= 2) {
                    next[i] = half[i] ^ 1;
                    changed = true;
                }
            }
            half.swap(next);
            if (!changed) break;
        }
        std::array<std::vector<std::uint32_t>, 2> halves;
        for (std::size_t i = 0; i < faces.size(); ++i) halves[half[i]].push_back(faces[i]);
        if (halves[0].empty() || halves[1].empty()) {
            halves[0].assign(faces.begin(), faces.begin() + static_cast<std::ptrdiff_t>(faces.size() / 2));
            halves[1].assign(faces.begin() + static_cast<std::ptrdiff_t>(faces.size() / 2), faces.end());
            std::fill(half.begin(), half.end(), std::uint8_t{0});
            std::fill(half.begin() + static_cast<std::ptrdiff_t>(faces.size() / 2), half.end(), std::uint8_t{1});
        }
        // The cut becomes a seam, so each half is a piece of its own that can be laid flat alongside
        // the others without looking across into them.
        for (std::size_t i = 0; i < faces.size(); ++i) {
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t o = across(faces[i], k);
                if (o != kNone && slot_[o] >= 0 && half[static_cast<std::size_t>(slot_[o])] != half[i]) seam_[top_.corner_edge[3 * faces[i] + k]] = 1;
            }
        }
        for (const std::uint32_t t : faces) slot_[t] = -1;
        return halves;
    }

    // Done: laid flat. Cut: a seam was added to make it more like a disc; try again. NotDisc: closed
    // or with handles; split it. Distorted: it would turn over or stretch too much; split it.
    enum class Flat { Done, Cut, NotDisc, Distorted };

    // Lays a connected piece flat when it is a disc and flattens well; writes its corners' coordinates.
    Flat flatten(const std::vector<std::uint32_t>& faces, std::vector<std::array<glm::vec2, 3>>& uv) {
        const std::size_t f = faces.size();
        for (std::size_t i = 0; i < f; ++i) slot_[faces[i]] = static_cast<int>(i);
        // Corners that are one vertex of the piece: joined across its joinable edges.
        std::vector<std::uint32_t> parent(3 * f);
        for (std::size_t c = 0; c < parent.size(); ++c) parent[c] = static_cast<std::uint32_t>(c);
        const auto root = [&](std::uint32_t c) {
            while (parent[c] != c) c = parent[c] = parent[parent[c]];
            return c;
        };
        double edges = 0.0;
        std::vector<std::uint32_t> open;  // corners 3i+k whose edge is on the border of the piece
        for (std::size_t i = 0; i < f; ++i) {
            const std::uint32_t t = faces[i];
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t o = across(t, k);
                if (o == kNone || slot_[o] < 0) {
                    edges += 1.0;
                    open.push_back(static_cast<std::uint32_t>(3 * i + k));
                    continue;
                }
                edges += 0.5;
                if (o < t) continue;
                const std::size_t j = static_cast<std::size_t>(slot_[o]);
                for (std::size_t end = 0; end < 2; ++end) {
                    const std::uint32_t p = top_.place[mesh_.indices[3 * t + (k + end) % 3]];
                    for (std::size_t m = 0; m < 3; ++m) {
                        if (top_.place[mesh_.indices[3 * o + m]] == p) {
                            const std::uint32_t x = root(static_cast<std::uint32_t>(3 * i + (k + end) % 3)), y = root(static_cast<std::uint32_t>(3 * j + m));
                            if (x != y) parent[x] = y;
                        }
                    }
                }
            }
        }
        std::vector<std::uint32_t> vertex(3 * f);
        std::vector<glm::dvec3> position;
        {
            std::vector<std::uint32_t> id(3 * f, kNone);
            for (std::size_t c = 0; c < 3 * f; ++c) {
                const std::uint32_t r = root(static_cast<std::uint32_t>(c));
                if (id[r] == kNone) {
                    id[r] = static_cast<std::uint32_t>(position.size());
                    position.emplace_back(mesh_.positions[mesh_.indices[3 * faces[c / 3] + c % 3]]);
                }
                vertex[c] = id[r];
            }
        }
        for (const std::uint32_t t : faces) slot_[t] = -1;
        const double euler = static_cast<double>(position.size()) - edges + static_cast<double>(f);
        if (std::abs(euler - 1.0) > 0.25) return cut_between_borders(faces, vertex, position, open) ? Flat::Cut : Flat::NotDisc;

        const std::size_t n = position.size();
        // Start from the piece seen along its average facing.
        glm::dvec3 normal(0.0);
        double area3 = 0.0;
        std::vector<double> face_area3(f);
        for (std::size_t i = 0; i < f; ++i) {
            const glm::dvec3 a = position[vertex[3 * i]], b = position[vertex[3 * i + 1]], c = position[vertex[3 * i + 2]];
            const glm::dvec3 cr = glm::cross(b - a, c - a);
            normal += cr;
            face_area3[i] = 0.5 * glm::length(cr);
            area3 += face_area3[i];
        }
        if (!(area3 > 0.0)) return Flat::Distorted;
        std::size_t p0 = 0, p1 = 0;
        {
            double best = -1.0;
            for (std::size_t v = 0; v < n; ++v) {
                const double d = glm::dot(position[v] - position[0], position[v] - position[0]);
                if (d > best) best = d, p0 = v;
            }
            best = -1.0;
            for (std::size_t v = 0; v < n; ++v) {
                const double d = glm::dot(position[v] - position[p0], position[v] - position[p0]);
                if (d > best) best = d, p1 = v;
            }
        }
        if (glm::length(normal) < 0.2 * 2.0 * area3) {
            // Curling round (a strip of a tube): the plane through its two ends and its middle bulge.
            const glm::dvec3 axis = position[p1] - position[p0];
            double best = -1.0;
            glm::dvec3 side(0.0);
            for (std::size_t v = 0; v < n; ++v) {
                const glm::dvec3 off = glm::cross(axis, position[v] - position[p0]);
                if (glm::dot(off, off) > best) best = glm::dot(off, off), side = position[v] - position[p0];
            }
            const glm::dvec3 cr = glm::cross(axis, side);
            normal = glm::dot(cr, normal) < 0.0 ? -cr : cr;
            if (glm::length(normal) == 0.0) normal = glm::dvec3(0, 0, 1);
        }
        normal = glm::normalize(normal);
        glm::dvec3 right = position[p1] - position[p0];
        right -= normal * glm::dot(right, normal);
        right = glm::length(right) > 0.0 ? glm::normalize(right) : glm::normalize(glm::cross(std::abs(normal.z) < 0.9 ? glm::dvec3(0, 0, 1) : glm::dvec3(1, 0, 0), normal));
        const glm::dvec3 up = glm::cross(normal, right);
        std::vector<double> w(2 * n);
        for (std::size_t v = 0; v < n; ++v) {
            w[2 * v] = glm::dot(position[v], right);
            w[2 * v + 1] = glm::dot(position[v], up);
        }

        // Least squares conformal map: each triangle as nearly as possible a turned and scaled copy
        // of itself, with the two vertices farthest apart held where they started.
        if (f > 1 && p0 != p1) {
            std::vector<std::array<glm::dvec2, 3>> coef(f);
            for (std::size_t i = 0; i < f; ++i) {
                const glm::dvec3 a = position[vertex[3 * i]], b = position[vertex[3 * i + 1]], c = position[vertex[3 * i + 2]];
                const glm::dvec3 x = b - a;
                const double lx = glm::length(x);
                const double twice = 2.0 * face_area3[i];
                if (!(lx > 0.0) || !(twice > 1e-14 * area3)) {
                    coef[i] = {};
                    continue;
                }
                const glm::dvec3 ex = x / lx, ey = glm::normalize(glm::cross(glm::cross(x, c - a), x));
                const std::array<glm::dvec2, 3> q{glm::dvec2(0.0), glm::dvec2(lx, 0.0), glm::dvec2(glm::dot(c - a, ex), glm::dot(c - a, ey))};
                // The gradient of a linear function over the triangle, times the root of its area.
                const double scale = 1.0 / (2.0 * std::sqrt(0.5 * twice));
                for (std::size_t j = 0; j < 3; ++j) {
                    const glm::dvec2& q1 = q[(j + 1) % 3];
                    const glm::dvec2& q2 = q[(j + 2) % 3];
                    coef[i][j] = glm::dvec2(q1.y - q2.y, q2.x - q1.x) * scale;
                }
            }
            const auto apply = [&](const std::vector<double>& in, std::vector<double>& out) {
                for (std::size_t i = 0; i < f; ++i) {
                    double r1 = 0.0, r2 = 0.0;
                    for (std::size_t j = 0; j < 3; ++j) {
                        const std::size_t v = vertex[3 * i + j];
                        r1 += coef[i][j].x * in[2 * v] - coef[i][j].y * in[2 * v + 1];
                        r2 += coef[i][j].y * in[2 * v] + coef[i][j].x * in[2 * v + 1];
                    }
                    out[2 * i] = r1;
                    out[2 * i + 1] = r2;
                }
            };
            const auto apply_transposed = [&](const std::vector<double>& r, std::vector<double>& out) {
                std::fill(out.begin(), out.end(), 0.0);
                for (std::size_t i = 0; i < f; ++i) {
                    for (std::size_t j = 0; j < 3; ++j) {
                        const std::size_t v = vertex[3 * i + j];
                        out[2 * v] += coef[i][j].x * r[2 * i] + coef[i][j].y * r[2 * i + 1];
                        out[2 * v + 1] += -coef[i][j].y * r[2 * i] + coef[i][j].x * r[2 * i + 1];
                    }
                }
                out[2 * p0] = out[2 * p0 + 1] = out[2 * p1] = out[2 * p1 + 1] = 0.0;
            };
            if (!solve_directly(f, n, vertex, coef, p0, p1, position, w)) {
            // Conjugate gradients on the normal equations (CGLS).
            std::vector<double> r(2 * f), s(2 * n), p(2 * n), q(2 * f);
            apply(w, r);
            for (double& x : r) x = -x;
            apply_transposed(r, s);
            p = s;
            double gamma = 0.0;
            for (const double x : s) gamma += x * x;
            const double stop = gamma * 1e-16;
            const int limit = static_cast<int>(std::min<double>(6000.0, 200.0 + 30.0 * std::sqrt(static_cast<double>(n))));
            for (int it = 0; it < limit && gamma > stop && gamma > 0.0; ++it) {
                apply(p, q);
                double qq = 0.0;
                for (const double x : q) qq += x * x;
                if (!(qq > 0.0)) break;
                const double alpha = gamma / qq;
                for (std::size_t k = 0; k < w.size(); ++k) w[k] += alpha * p[k];
                for (std::size_t k = 0; k < r.size(); ++k) r[k] -= alpha * q[k];
                apply_transposed(r, s);
                double next = 0.0;
                for (const double x : s) next += x * x;
                const double beta = next / gamma;
                gamma = next;
                for (std::size_t k = 0; k < p.size(); ++k) p[k] = s[k] + beta * p[k];
            }
            }
        }

        // Check: no triangle turned over, and no part stretched far more than the rest.
        std::vector<double> ratio;
        ratio.reserve(f);
        double area2 = 0.0;
        double flipped = 0.0;
        for (std::size_t i = 0; i < f; ++i) {
            const glm::dvec2 a(w[2 * vertex[3 * i]], w[2 * vertex[3 * i] + 1]);
            const glm::dvec2 b(w[2 * vertex[3 * i + 1]], w[2 * vertex[3 * i + 1] + 1]);
            const glm::dvec2 c(w[2 * vertex[3 * i + 2]], w[2 * vertex[3 * i + 2] + 1]);
            const double signed_area = 0.5 * ((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y));
            area2 += signed_area;
            if (signed_area < 0.0) flipped += face_area3[i];
            if (face_area3[i] > 1e-12 * area3) ratio.push_back(signed_area / face_area3[i]);
        }
        if (!(area2 > 0.0) || flipped > 1e-4 * area3) return Flat::Distorted;
        if (f >= 16 && ratio.size() >= 16) {
            std::sort(ratio.begin(), ratio.end());
            const double low = ratio[ratio.size() / 20], high = ratio[ratio.size() - 1 - ratio.size() / 20];
            if (!(low > 0.0) || high / low > 6.0) return Flat::Distorted;
        }
        // The same scale as the surface, so every patch gets the same detail.
        const double scale = std::sqrt(area3 / area2);
        for (std::size_t i = 0; i < f; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                const std::size_t v = vertex[3 * i + j];
                uv[faces[i]][j] = glm::vec2(static_cast<float>(w[2 * v] * scale), static_cast<float>(w[2 * v + 1] * scale));
            }
        }
        return Flat::Done;
    }

private:
    // Solves the least squares problem exactly with a sparse Cholesky factorization of its normal
    // equations, the vertices ordered by nested dissection so the factor stays sparse.
    static bool solve_directly(std::size_t f, std::size_t n, const std::vector<std::uint32_t>& vertex,
                               const std::vector<std::array<glm::dvec2, 3>>& coef, std::size_t p0, std::size_t p1,
                               const std::vector<glm::dvec3>& position, std::vector<double>& w) {
        std::vector<std::vector<std::uint32_t>> neighbors(n);
        for (std::size_t i = 0; i < f; ++i) {
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t a = vertex[3 * i + k], b = vertex[3 * i + (k + 1) % 3];
                if (a != b) {
                    neighbors[a].push_back(b);
                    neighbors[b].push_back(a);
                }
            }
        }
        std::vector<std::uint32_t> set;
        set.reserve(n);
        for (std::size_t v = 0; v < n; ++v) {
            if (v != p0 && v != p1) set.push_back(static_cast<std::uint32_t>(v));
        }
        std::vector<std::uint32_t> order;
        order.reserve(n);
        std::vector<std::uint8_t> label(n, 0);
        std::vector<detail::FrontalCholesky::Node> tree;
        dissect(set, position, neighbors, label, order, tree);
        std::vector<std::uint32_t> var(n, kNone);
        for (std::size_t r = 0; r < order.size(); ++r) var[order[r]] = static_cast<std::uint32_t>(2 * r);
        const std::size_t unknowns = 2 * order.size();
        if (unknowns == 0) return true;

        std::vector<std::uint32_t> rows, columns;
        std::vector<double> values, rhs(unknowns, 0.0);
        rows.reserve(f * 2 * 21);
        columns.reserve(f * 2 * 21);
        values.reserve(f * 2 * 21);
        std::vector<double> diagonal(unknowns, 0.0);
        for (std::size_t i = 0; i < f; ++i) {
            for (int row = 0; row < 2; ++row) {
                // The row's coefficients by unknown, merged when a vertex repeats.
                std::array<std::pair<std::uint32_t, double>, 6> entry{};
                std::size_t count = 0;
                double pinned = 0.0;
                for (std::size_t j = 0; j < 3; ++j) {
                    const std::size_t v = vertex[3 * i + j];
                    const glm::dvec2 c = coef[i][j];
                    const double cu = row == 0 ? c.x : c.y, cv = row == 0 ? -c.y : c.x;
                    if (var[v] == kNone) {
                        pinned += cu * w[2 * v] + cv * w[2 * v + 1];
                        continue;
                    }
                    for (const auto& [x, value] : {std::pair<std::uint32_t, double>{var[v], cu}, std::pair<std::uint32_t, double>{var[v] + 1, cv}}) {
                        std::size_t e = 0;
                        while (e < count && entry[e].first != x) ++e;
                        if (e == count) entry[count++] = {x, 0.0};
                        entry[e].second += value;
                    }
                }
                for (std::size_t e = 0; e < count; ++e) {
                    rhs[entry[e].first] -= entry[e].second * pinned;
                    for (std::size_t g = 0; g < count; ++g) {
                        if (entry[e].first > entry[g].first) continue;
                        const double value = entry[e].second * entry[g].second;
                        if (entry[e].first == entry[g].first) diagonal[entry[e].first] += value;
                        rows.push_back(entry[e].first);
                        columns.push_back(entry[g].first);
                        values.push_back(value);
                    }
                }
            }
        }
        // A whisper of pull towards the start, so vertices only on degenerate triangles stay put.
        double mean = 0.0;
        for (const double d : diagonal) mean += d;
        mean /= static_cast<double>(unknowns);
        const double hold = std::max(mean, 1e-300) * 1e-9;
        for (std::size_t v = 0; v < n; ++v) {
            if (var[v] == kNone) continue;
            for (std::uint32_t c = 0; c < 2; ++c) {
                rows.push_back(var[v] + c);
                columns.push_back(var[v] + c);
                values.push_back(hold);
                rhs[var[v] + c] += hold * w[2 * v + c];
            }
        }
        // Large systems by dense fronts on several threads; small ones row by row, which costs less to start.
        detail::FrontalCholesky frontal;
        if (unknowns >= kFrontalUnknowns && frontal.factor(unknowns, tree, rows, columns, values)) {
            frontal.solve(rhs);
        } else {
            detail::SparseCholesky cholesky;
            if (!cholesky.factor(unknowns, rows, columns, values)) return false;
            cholesky.solve(rhs);
        }
        for (std::size_t v = 0; v < n; ++v) {
            if (var[v] == kNone) continue;
            if (!std::isfinite(rhs[var[v]]) || !std::isfinite(rhs[var[v] + 1])) return false;
        }
        for (std::size_t v = 0; v < n; ++v) {
            if (var[v] == kNone) continue;
            w[2 * v] = rhs[var[v]];
            w[2 * v + 1] = rhs[var[v] + 1];
        }
        return true;
    }

    // Nested dissection: halve the set across its longest side, eliminate each half, then the
    // vertices along the cut.
    // Each call adds a node to `tree` (its unknowns: two per vertex it orders) and returns its index.
    static std::uint32_t dissect(std::vector<std::uint32_t>& set, const std::vector<glm::dvec3>& position,
                                 const std::vector<std::vector<std::uint32_t>>& neighbors, std::vector<std::uint8_t>& label,
                                 std::vector<std::uint32_t>& order, std::vector<detail::FrontalCholesky::Node>& tree) {
        const auto add_node = [&](const std::vector<std::uint32_t>& own) {
            detail::FrontalCholesky::Node node;
            node.begin = static_cast<std::uint32_t>(2 * order.size());
            order.insert(order.end(), own.begin(), own.end());
            node.end = static_cast<std::uint32_t>(2 * order.size());
            tree.push_back(node);
            return static_cast<std::uint32_t>(tree.size() - 1);
        };
        if (set.size() <= 64) return add_node(set);
        glm::dvec3 low(std::numeric_limits<double>::max()), high(-std::numeric_limits<double>::max());
        for (const std::uint32_t v : set) {
            low = glm::min(low, position[v]);
            high = glm::max(high, position[v]);
        }
        const glm::dvec3 size = high - low;
        const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
        const auto middle = set.begin() + static_cast<std::ptrdiff_t>(set.size() / 2);
        std::nth_element(set.begin(), middle, set.end(), [&](std::uint32_t a, std::uint32_t b) { return position[a][axis] < position[b][axis]; });
        for (auto it = set.begin(); it != set.end(); ++it) label[*it] = it < middle ? 1 : 2;
        std::vector<std::uint32_t> left, right, cut;
        for (auto it = set.begin(); it != set.end(); ++it) {
            const std::uint32_t v = *it;
            if (label[v] == 2) {
                right.push_back(v);
                continue;
            }
            bool on_cut = false;
            for (const std::uint32_t o : neighbors[v]) on_cut = on_cut || label[o] == 2;
            (on_cut ? cut : left).push_back(v);
        }
        for (const std::uint32_t v : set) label[v] = 0;
        std::vector<std::uint32_t>().swap(set);
        const std::uint32_t a = dissect(left, position, neighbors, label, order, tree);
        const std::uint32_t b = dissect(right, position, neighbors, label, order, tree);
        const std::uint32_t x = add_node(cut);
        tree[a].parent = tree[b].parent = x;
        return x;
    }

    // A piece with more than one border (a tube, a ring) is cut along the shortest run of edges from
    // its first border to the nearest other one, which joins the two into one.
    bool cut_between_borders(const std::vector<std::uint32_t>& faces, const std::vector<std::uint32_t>& vertex,
                             const std::vector<glm::dvec3>& position, const std::vector<std::uint32_t>& open) {
        if (open.empty()) return false;
        const std::size_t n = position.size();
        std::vector<std::uint32_t> loop(n, kNone);
        {
            std::vector<std::vector<std::uint32_t>> along(n);
            for (const std::uint32_t c : open) {
                const std::uint32_t a = vertex[c], b = vertex[c - c % 3 + (c % 3 + 1) % 3];
                along[a].push_back(b);
                along[b].push_back(a);
            }
            std::uint32_t loops = 0;
            for (const std::uint32_t c : open) {
                if (loop[vertex[c]] != kNone) continue;
                std::vector<std::uint32_t> stack{vertex[c]};
                loop[vertex[c]] = loops;
                while (!stack.empty()) {
                    const std::uint32_t v = stack.back();
                    stack.pop_back();
                    for (const std::uint32_t w : along[v]) {
                        if (loop[w] == kNone) {
                            loop[w] = loops;
                            stack.push_back(w);
                        }
                    }
                }
                ++loops;
            }
            if (loops < 2) return false;
        }
        std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> around(n);  // (vertex, edge)
        for (std::size_t i = 0; i < faces.size(); ++i) {
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t a = vertex[3 * i + k], b = vertex[3 * i + (k + 1) % 3];
                const std::uint32_t e = top_.corner_edge[3 * static_cast<std::size_t>(faces[i]) + k];
                around[a].emplace_back(b, e);
                around[b].emplace_back(a, e);
            }
        }
        std::vector<double> distance(n, std::numeric_limits<double>::max());
        std::vector<std::pair<std::uint32_t, std::uint32_t>> via(n, {kNone, kNone});
        using Entry = std::pair<double, std::uint32_t>;
        std::priority_queue<Entry, std::vector<Entry>, std::greater<>> queue;
        for (std::uint32_t v = 0; v < n; ++v) {
            if (loop[v] == 0) {
                distance[v] = 0.0;
                queue.emplace(0.0, v);
            }
        }
        std::uint32_t reached = kNone;
        while (!queue.empty()) {
            const auto [d, v] = queue.top();
            queue.pop();
            if (d > distance[v]) continue;
            if (loop[v] != kNone && loop[v] != 0) {
                reached = v;
                break;
            }
            for (const auto& [w, e] : around[v]) {
                const double next = d + glm::length(position[w] - position[v]);
                if (next < distance[w]) {
                    distance[w] = next;
                    via[w] = {v, e};
                    queue.emplace(next, w);
                }
            }
        }
        if (reached == kNone) return false;
        bool cut = false;
        for (std::uint32_t v = reached; via[v].first != kNone; v = via[v].first) {
            if (!seam_[via[v].second]) cut = true;
            seam_[via[v].second] = 1;
        }
        return cut;
    }

    const Mesh& mesh_;
    const Topology& top_;
    std::vector<std::uint8_t> seam_;
    std::vector<int> slot_;
};

std::vector<std::array<glm::vec2, 3>> unwrap_uvs(const Mesh& mesh, const UnwrapOptions& options) {
    const std::size_t triangles = mesh.indices.size() / 3;
    Topology top = build_topology(mesh);
    // Seams: sharp edges, and the paths asked for.
    if (options.seam_angle < 180.0f) {
        const float limit = std::cos(glm::radians(std::max(options.seam_angle, 0.0f)));
        for (std::size_t e = 0; e < top.seam.size(); ++e) {
            if (top.seam[e]) continue;
            const glm::vec3 n1 = face_normal(mesh, 3 * static_cast<std::size_t>(top.edge_faces[e][0]));
            const glm::vec3 n2 = face_normal(mesh, 3 * static_cast<std::size_t>(top.edge_faces[e][1]));
            if (glm::dot(n1, n2) < limit) top.seam[e] = 1;
        }
    }
    mark_seam_paths(top, options.seams, top.seam);

    Unwrapper unwrapper(mesh, top);
    std::vector<std::array<glm::vec2, 3>> uv(triangles);
    std::vector<int> chart(triangles, -1);
    int charts = 0;
    std::vector<std::uint32_t> all(triangles);
    for (std::size_t t = 0; t < triangles; ++t) all[t] = static_cast<std::uint32_t>(t);
    std::vector<std::vector<std::uint32_t>> work = unwrapper.pieces(all);
    const unsigned cores = std::min(16u, usable_cores());
    while (!work.empty()) {
        // Every piece waiting is laid flat at once, on as many threads as there are cores: pieces
        // share no faces and no edges that are not seams, so they do not see each other.
        std::vector<std::vector<std::uint32_t>> batch;
        batch.swap(work);
        std::vector<Unwrapper::Flat> flats(batch.size());
        std::size_t faces_in_batch = 0;
        for (const auto& b : batch) faces_in_batch += b.size();
        if (batch.size() > 1 && cores > 1 && faces_in_batch > 4000) {
            std::atomic<std::size_t> next{0};
            const auto run = [&] {
                for (std::size_t i; (i = next++) < batch.size();) flats[i] = unwrapper.flatten(batch[i], uv);
            };
            std::vector<std::thread> pool;
            for (unsigned t = 1; t < std::min<std::size_t>(cores, batch.size()); ++t) pool.emplace_back(run);
            run();
            for (std::thread& t : pool) t.join();
        } else {
            for (std::size_t i = 0; i < batch.size(); ++i) flats[i] = unwrapper.flatten(batch[i], uv);
        }
        for (std::size_t item = 0; item < batch.size(); ++item) {
            std::vector<std::uint32_t>& faces = batch[item];
            const Unwrapper::Flat flat = flats[item];
            if (flat == Unwrapper::Flat::Cut) {
                work.push_back(std::move(faces));
                continue;
            }
            if (flat == Unwrapper::Flat::Done || faces.size() == 1) {
                if (flat != Unwrapper::Flat::Done) {
                    // A lone sliver: lay it flat as it is.
                    const std::size_t t = faces[0];
                    const glm::vec3 a = mesh.positions[mesh.indices[3 * t]], b = mesh.positions[mesh.indices[3 * t + 1]], c = mesh.positions[mesh.indices[3 * t + 2]];
                    const float lx = glm::length(b - a);
                    const glm::vec3 ex = lx > 0.0f ? (b - a) / lx : glm::vec3(1, 0, 0);
                    const glm::vec3 n = face_normal(mesh, 3 * t);
                    const glm::vec3 ey = glm::cross(n, ex);
                    uv[t] = {glm::vec2(0.0f), glm::vec2(lx, 0.0f), glm::vec2(glm::dot(c - a, ex), glm::dot(c - a, ey))};
                }
                for (const std::uint32_t t : faces) chart[t] = charts;
                ++charts;
                continue;
            }
            for (std::vector<std::uint32_t>& half : unwrapper.split(faces)) {
                for (std::vector<std::uint32_t>& piece : unwrapper.pieces(half)) work.push_back(std::move(piece));
            }
        }
    }
    pack(uv, chart, static_cast<std::size_t>(charts), 0.999f);
    return uv;
}
}  // namespace

Mesh project_uvs(const Mesh& mesh, UvProjection projection, int axis, float tile_size, const UnwrapOptions& unwrap, int set) {
    if (axis < 0 || axis > 2) throw std::invalid_argument("the projection axis must be x, y or z");
    if (set != 1 && set != 2) throw std::invalid_argument("the uv set must be 1 or 2");
    const std::size_t triangles = mesh.indices.size() / 3;
    const Bounds bounds = mesh.bounds();
    const glm::vec3 center = bounds.center(), size = bounds.size();
    int u = 0, v = 0;
    across_axes(axis, u, v);

    std::vector<std::array<glm::vec2, 3>> uv;
    if (projection == UvProjection::Smart) {
        uv = smart_uvs(mesh);
    } else if (projection == UvProjection::Unwrap) {
        uv = unwrap_uvs(mesh, unwrap);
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
                    case UvProjection::Unwrap:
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
    // The other set, kept per original vertex (a vertex already split for it stays split).
    const std::vector<glm::vec2>& other = set == 1 ? mesh.uvs2 : mesh.uvs;
    const bool keep_other = !other.empty() && other.size() == mesh.positions.size();
    std::vector<glm::vec2>& made_set = set == 1 ? out.uvs : out.uvs2;
    std::vector<glm::vec2>& kept_set = set == 1 ? out.uvs2 : out.uvs;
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
                made_set.push_back(c);
                if (keep_other) kept_set.push_back(other[original]);
            }
            out.indices.push_back(it->second);
        }
    }
    // A second set needs a first: a shape without one gets the same coordinates on both.
    if (set == 2 && !keep_other) out.uvs = out.uvs2;
    if (!has_normals) out.normals.assign(out.positions.size(), glm::vec3(0, 0, 1));
    return out;
}

}  // namespace shapeword::ops
