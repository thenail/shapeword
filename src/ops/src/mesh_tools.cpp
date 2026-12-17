#include "shapeword/ops/mesh_tools.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec4.hpp>

namespace shapeword::ops {
namespace {

struct CellKey {
    std::int64_t x, y, z;
    bool operator==(const CellKey&) const = default;
};

struct CellHash {
    std::size_t operator()(const CellKey& k) const {
        std::size_t h = static_cast<std::size_t>(k.x) * 73856093u;
        h ^= static_cast<std::size_t>(k.y) * 19349663u;
        h ^= static_cast<std::size_t>(k.z) * 83492791u;
        return h;
    }
};

float weld_tolerance(const Bounds& bounds) {
    const float size = bounds.empty ? 1.0f : glm::length(bounds.size());
    return 1e-6f * std::max(size, 1.0f);
}

// Rounds a normal so nearly identical normals at one position become one vertex.
std::array<std::int32_t, 3> normal_key(const glm::vec3& n) {
    return {static_cast<std::int32_t>(std::lround(n.x * 1e4f)), static_cast<std::int32_t>(std::lround(n.y * 1e4f)),
            static_cast<std::int32_t>(std::lround(n.z * 1e4f))};
}

}  // namespace

SharedVertexMesh weld(const Mesh& mesh) {
    const float tolerance = weld_tolerance(mesh.bounds());
    const float cell = tolerance * 2.0f;
    std::unordered_map<CellKey, std::vector<std::uint32_t>, CellHash> grid;
    SharedVertexMesh result;
    std::vector<std::uint32_t> remap(mesh.positions.size());

    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        const glm::vec3& p = mesh.positions[i];
        const CellKey key{static_cast<std::int64_t>(std::floor(p.x / cell)),
                          static_cast<std::int64_t>(std::floor(p.y / cell)),
                          static_cast<std::int64_t>(std::floor(p.z / cell))};
        std::uint32_t found = UINT32_MAX;
        for (std::int64_t dx = -1; dx <= 1 && found == UINT32_MAX; ++dx) {
            for (std::int64_t dy = -1; dy <= 1 && found == UINT32_MAX; ++dy) {
                for (std::int64_t dz = -1; dz <= 1 && found == UINT32_MAX; ++dz) {
                    const auto it = grid.find({key.x + dx, key.y + dy, key.z + dz});
                    if (it == grid.end()) continue;
                    for (std::uint32_t candidate : it->second) {
                        if (glm::length(result.positions[candidate] - p) <= tolerance) {
                            found = candidate;
                            break;
                        }
                    }
                }
            }
        }
        if (found == UINT32_MAX) {
            found = static_cast<std::uint32_t>(result.positions.size());
            result.positions.push_back(p);
            grid[key].push_back(found);
        }
        remap[i] = found;
    }

    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t a = remap[mesh.indices[t]];
        const std::uint32_t b = remap[mesh.indices[t + 1]];
        const std::uint32_t c = remap[mesh.indices[t + 2]];
        if (a != b && b != c && a != c) {
            result.indices.insert(result.indices.end(), {a, b, c});
        }
    }
    return result;
}

Mesh flat_shaded(const Mesh& mesh) {
    Mesh out;
    const std::size_t corners = mesh.indices.size() / 3 * 3;
    out.positions.reserve(corners);
    out.normals.reserve(corners);
    out.indices.reserve(corners);
    const bool uvs = mesh.uvs.size() == mesh.positions.size() && !mesh.uvs.empty();
    if (uvs) out.uvs.reserve(corners);
    for (std::size_t t = 0; t < corners; t += 3) {
        const glm::vec3 &a = mesh.positions[mesh.indices[t]], &b = mesh.positions[mesh.indices[t + 1]], &c = mesh.positions[mesh.indices[t + 2]];
        glm::vec3 n = glm::cross(b - a, c - a);
        const float length = glm::length(n);
        // A collapsed triangle keeps its smooth normal: it has no face direction of its own.
        n = length > 0.0f ? n / length : (mesh.normals.size() == mesh.positions.size() ? mesh.normals[mesh.indices[t]] : glm::vec3(0, 0, 1));
        for (std::size_t k = 0; k < 3; ++k) {
            out.indices.push_back(static_cast<std::uint32_t>(out.positions.size()));
            out.positions.push_back(mesh.positions[mesh.indices[t + k]]);
            out.normals.push_back(n);
            if (uvs) out.uvs.push_back(mesh.uvs[mesh.indices[t + k]]);
        }
    }
    return out;
}

std::shared_ptr<const Mesh> flat_shaded(const std::shared_ptr<const Mesh>& mesh) {
    struct Cached {
        std::weak_ptr<const Mesh> source;  // expired: the address may belong to another mesh now
        std::shared_ptr<const Mesh> faceted;
    };
    static std::mutex lock;
    static std::map<const Mesh*, Cached> cache;
    {
        const std::lock_guard<std::mutex> guard(lock);
        const auto it = cache.find(mesh.get());
        if (it != cache.end() && !it->second.source.expired()) return it->second.faceted;
    }
    auto faceted = std::make_shared<const Mesh>(flat_shaded(*mesh));
    const std::lock_guard<std::mutex> guard(lock);
    for (auto it = cache.begin(); it != cache.end();) it = it->second.source.expired() ? cache.erase(it) : std::next(it);
    cache[mesh.get()] = {mesh, faceted};
    return faceted;
}

Mesh with_auto_smooth_normals(const SharedVertexMesh& geometry, float smooth_angle_degrees) {
    const std::size_t triangle_count = geometry.indices.size() / 3;
    std::vector<glm::vec3> area_normals(triangle_count);  // length = 2 * area
    std::vector<glm::vec3> unit_normals(triangle_count);
    std::vector<std::vector<std::uint32_t>> faces_of_vertex(geometry.positions.size());
    for (std::size_t t = 0; t < triangle_count; ++t) {
        const glm::vec3& a = geometry.positions[geometry.indices[3 * t]];
        const glm::vec3& b = geometry.positions[geometry.indices[3 * t + 1]];
        const glm::vec3& c = geometry.positions[geometry.indices[3 * t + 2]];
        area_normals[t] = glm::cross(b - a, c - a);
        const float length = glm::length(area_normals[t]);
        unit_normals[t] = length > 0.0f ? area_normals[t] / length : glm::vec3(0.0f);
        for (int k = 0; k < 3; ++k) {
            faces_of_vertex[geometry.indices[3 * t + static_cast<std::size_t>(k)]].push_back(static_cast<std::uint32_t>(t));
        }
    }

    const float cos_limit = std::cos(glm::radians(smooth_angle_degrees));
    Mesh mesh;
    std::map<std::pair<std::uint32_t, std::array<std::int32_t, 3>>, std::uint32_t> vertex_of;
    for (std::size_t t = 0; t < triangle_count; ++t) {
        if (unit_normals[t] == glm::vec3(0.0f)) {
            continue;  // zero-area triangle: nothing to draw
        }
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t v = geometry.indices[3 * t + static_cast<std::size_t>(k)];
            glm::vec3 normal(0.0f);
            for (std::uint32_t f : faces_of_vertex[v]) {
                if (glm::dot(unit_normals[t], unit_normals[f]) >= cos_limit) {
                    normal += area_normals[f];
                }
            }
            normal = glm::length(normal) > 0.0f ? glm::normalize(normal) : unit_normals[t];
            const auto key = std::make_pair(v, normal_key(normal));
            auto it = vertex_of.find(key);
            if (it == vertex_of.end()) {
                it = vertex_of.emplace(key, static_cast<std::uint32_t>(mesh.positions.size())).first;
                mesh.positions.push_back(geometry.positions[v]);
                mesh.normals.push_back(normal);
            }
            mesh.indices.push_back(it->second);
        }
    }
    return mesh;
}

Mesh transformed(const Mesh& mesh, const glm::mat4& matrix) {
    const glm::mat3 linear(matrix);
    const glm::mat3 normal_matrix = glm::transpose(glm::inverse(linear));
    Mesh result;
    result.positions.reserve(mesh.positions.size());
    result.normals.reserve(mesh.normals.size());
    for (const glm::vec3& p : mesh.positions) {
        result.positions.push_back(glm::vec3(matrix * glm::vec4(p, 1.0f)));
    }
    for (const glm::vec3& n : mesh.normals) {
        const glm::vec3 m = normal_matrix * n;
        const float length = glm::length(m);
        result.normals.push_back(length > 0.0f ? m / length : n);
    }
    result.indices = mesh.indices;
    result.uvs = mesh.uvs;
    if (glm::determinant(linear) < 0.0f) {
        for (std::size_t t = 0; t + 2 < result.indices.size(); t += 3) {
            std::swap(result.indices[t + 1], result.indices[t + 2]);
        }
    }
    return result;
}

void append(Mesh& mesh, const Mesh& other) {
    const auto base = static_cast<std::uint32_t>(mesh.positions.size());
    // Texture coordinates survive only if both parts have them.
    if (!other.uvs.empty() && (mesh.positions.empty() || mesh.uvs.size() == mesh.positions.size())) {
        mesh.uvs.insert(mesh.uvs.end(), other.uvs.begin(), other.uvs.end());
    } else {
        mesh.uvs.clear();
    }
    mesh.positions.insert(mesh.positions.end(), other.positions.begin(), other.positions.end());
    mesh.normals.insert(mesh.normals.end(), other.normals.begin(), other.normals.end());
    for (std::uint32_t i : other.indices) {
        mesh.indices.push_back(base + i);
    }
}

bool is_closed(const Mesh& mesh) {
    const SharedVertexMesh geometry = weld(mesh);
    if (geometry.indices.empty()) {
        return false;
    }
    std::unordered_map<std::uint64_t, int> edge_uses;
    for (std::size_t t = 0; t + 2 < geometry.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            std::uint64_t a = geometry.indices[t + static_cast<std::size_t>(k)];
            std::uint64_t b = geometry.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            if (a > b) std::swap(a, b);
            ++edge_uses[(a << 32) | b];
        }
    }
    return std::all_of(edge_uses.begin(), edge_uses.end(), [](const auto& e) { return e.second == 2; });
}

double signed_volume(const Mesh& mesh) {
    double volume = 0.0;
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const glm::dvec3 a(mesh.positions[mesh.indices[t]]);
        const glm::dvec3 b(mesh.positions[mesh.indices[t + 1]]);
        const glm::dvec3 c(mesh.positions[mesh.indices[t + 2]]);
        volume += glm::dot(a, glm::cross(b, c));
    }
    return volume / 6.0;
}

Mesh array(const Mesh& mesh, int count, const glm::vec3& offset) {
    if (count < 1) {
        throw std::invalid_argument("array count must be at least 1");
    }
    Mesh result;
    for (int i = 0; i < count; ++i) {
        Mesh copy = mesh;
        for (glm::vec3& p : copy.positions) {
            p += offset * static_cast<float>(i);
        }
        append(result, copy);
    }
    return result;
}

Mesh mirrored(const Mesh& mesh, int axis) {
    if (axis < 0 || axis > 2) {
        throw std::invalid_argument("mirror axis must be 0 (x), 1 (y) or 2 (z)");
    }
    glm::mat4 flip(1.0f);
    flip[axis][axis] = -1.0f;
    Mesh result = mesh;
    append(result, transformed(mesh, flip));
    return result;
}

}  // namespace shapeword::ops
