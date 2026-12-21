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
#include <manifold/polygon.h>

namespace shapeword::ops {
namespace {

struct CellKey {
    std::int64_t x, y, z;
    bool operator==(const CellKey&) const = default;
};

// Grid cells to the points in them, in the order the points came: an open-addressing table with a
// chain through `next` per cell.
class CellTable {
public:
    static constexpr std::uint32_t kNone = UINT32_MAX;

    explicit CellTable(std::size_t expected) {
        std::size_t capacity = 64;
        while (capacity < expected * 2) capacity *= 2;
        slots_.resize(capacity);
        mask_ = capacity - 1;
        next_.reserve(expected);
    }

    // The first point in a cell, or kNone; next(point) walks on.
    std::uint32_t first(const CellKey& key) const {
        for (std::size_t i = hash(key) & mask_;; i = (i + 1) & mask_) {
            const Slot& slot = slots_[i];
            if (slot.head == kNone) return kNone;
            if (slot.key == key) return slot.head;
        }
    }
    std::uint32_t next(std::uint32_t point) const { return next_[point]; }

    // Adds a point (numbered in order from 0) to the end of its cell.
    void add(const CellKey& key, std::uint32_t point) {
        if (next_.size() <= point) next_.resize(static_cast<std::size_t>(point) + 1, kNone);
        if (++used_ * 2 > slots_.size()) grow();
        for (std::size_t i = hash(key) & mask_;; i = (i + 1) & mask_) {
            Slot& slot = slots_[i];
            if (slot.head == kNone) {
                slot = {key, point, point};
                return;
            }
            if (slot.key == key) {
                --used_;
                next_[slot.tail] = point;
                slot.tail = point;
                return;
            }
        }
    }

private:
    struct Slot {
        CellKey key{};
        std::uint32_t head = kNone;
        std::uint32_t tail = kNone;
    };

    static std::size_t hash(const CellKey& k) {
        std::uint64_t h = static_cast<std::uint64_t>(k.x) * 0x9E3779B97F4A7C15ull;
        h ^= static_cast<std::uint64_t>(k.y) * 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
        h ^= static_cast<std::uint64_t>(k.z) * 0x165667B19E3779F9ull + (h << 6) + (h >> 2);
        h ^= h >> 31;
        h *= 0xBF58476D1CE4E5B9ull;
        h ^= h >> 29;
        return static_cast<std::size_t>(h);
    }

    void grow() {
        std::vector<Slot> old = std::move(slots_);
        slots_.assign(old.size() * 2, Slot{});
        mask_ = slots_.size() - 1;
        for (const Slot& slot : old) {
            if (slot.head == kNone) continue;
            std::size_t i = hash(slot.key) & mask_;
            while (slots_[i].head != kNone) i = (i + 1) & mask_;
            slots_[i] = slot;
        }
    }

    std::vector<Slot> slots_;
    std::vector<std::uint32_t> next_;
    std::size_t mask_ = 0;
    std::size_t used_ = 0;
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

SharedVertexMesh weld(const Mesh& mesh, std::vector<std::uint32_t>* kept) {
    if (kept) kept->clear();
    const float tolerance = weld_tolerance(mesh.bounds());
    const float cell = tolerance * 2.0f;
    CellTable grid(mesh.positions.size());
    SharedVertexMesh result;
    std::vector<std::uint32_t> remap(mesh.positions.size());

    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        const glm::vec3& p = mesh.positions[i];
        const glm::vec3 scaled = p / cell, floored = glm::floor(scaled);
        const CellKey key{static_cast<std::int64_t>(floored.x), static_cast<std::int64_t>(floored.y), static_cast<std::int64_t>(floored.z)};
        // Cells are twice the tolerance across, so a point within it lies in this cell or, along
        // each axis, the neighbor on the side of the cell's nearer half: 8 cells, not 27.
        const glm::vec3 within = scaled - floored;
        const std::int64_t sx = within.x < 0.5f ? -1 : 1, sy = within.y < 0.5f ? -1 : 1, sz = within.z < 0.5f ? -1 : 1;
        std::uint32_t found = UINT32_MAX;
        for (std::int64_t dx = std::min<std::int64_t>(0, sx); dx <= std::max<std::int64_t>(0, sx) && found == UINT32_MAX; ++dx) {
            for (std::int64_t dy = std::min<std::int64_t>(0, sy); dy <= std::max<std::int64_t>(0, sy) && found == UINT32_MAX; ++dy) {
                for (std::int64_t dz = std::min<std::int64_t>(0, sz); dz <= std::max<std::int64_t>(0, sz) && found == UINT32_MAX; ++dz) {
                    for (std::uint32_t candidate = grid.first({key.x + dx, key.y + dy, key.z + dz}); candidate != CellTable::kNone;
                         candidate = grid.next(candidate)) {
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
            grid.add(key, found);
        }
        remap[i] = found;
    }

    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t a = remap[mesh.indices[t]];
        const std::uint32_t b = remap[mesh.indices[t + 1]];
        const std::uint32_t c = remap[mesh.indices[t + 2]];
        if (a != b && b != c && a != c) {
            result.indices.insert(result.indices.end(), {a, b, c});
            if (kept) kept->push_back(static_cast<std::uint32_t>(t / 3));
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
    const bool uvs2 = mesh.uvs2.size() == mesh.positions.size() && !mesh.uvs2.empty();
    if (uvs) out.uvs.reserve(corners);
    if (uvs2) out.uvs2.reserve(corners);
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
            if (uvs2) out.uvs2.push_back(mesh.uvs2[mesh.indices[t + k]]);
        }
    }
    return out;
}

Mesh smooth_shaded(const Mesh& mesh, float smooth_angle_degrees) {
    const std::size_t corners = mesh.indices.size() / 3 * 3;
    const std::size_t faces = corners / 3;
    // Corners at one place, whatever vertex they use.
    std::vector<std::uint32_t> place(mesh.positions.size());
    {
        std::map<std::array<float, 3>, std::uint32_t> seen;
        for (std::size_t v = 0; v < mesh.positions.size(); ++v) {
            const glm::vec3& p = mesh.positions[v];
            place[v] = seen.emplace(std::array<float, 3>{p.x, p.y, p.z}, static_cast<std::uint32_t>(seen.size())).first->second;
        }
    }
    std::vector<glm::vec3> face_normal(faces);  // length is twice the area
    std::vector<std::vector<std::uint32_t>> faces_at(mesh.positions.empty() ? 0 : *std::max_element(place.begin(), place.end()) + 1);
    for (std::size_t f = 0; f < faces; ++f) {
        const glm::vec3 &a = mesh.positions[mesh.indices[3 * f]], &b = mesh.positions[mesh.indices[3 * f + 1]], &c = mesh.positions[mesh.indices[3 * f + 2]];
        face_normal[f] = glm::cross(b - a, c - a);
        for (std::size_t k = 0; k < 3; ++k) {
            std::vector<std::uint32_t>& list = faces_at[place[mesh.indices[3 * f + k]]];
            if (list.empty() || list.back() != f) list.push_back(static_cast<std::uint32_t>(f));
        }
    }
    const float limit = std::cos(glm::radians(std::clamp(smooth_angle_degrees, 0.0f, 180.0f)));
    const bool uvs = mesh.uvs.size() == mesh.positions.size() && !mesh.uvs.empty();
    const bool uvs2 = mesh.uvs2.size() == mesh.positions.size() && !mesh.uvs2.empty();
    Mesh out;
    out.positions.reserve(mesh.positions.size());
    out.normals.reserve(mesh.positions.size());
    if (uvs) out.uvs.reserve(mesh.positions.size());
    if (uvs2) out.uvs2.reserve(mesh.positions.size());
    out.indices.reserve(corners);
    std::vector<std::vector<std::uint32_t>> copies(mesh.positions.size());  // of each vertex, by normal
    for (std::size_t f = 0; f < faces; ++f) {
        const float own_length = glm::length(face_normal[f]);
        const glm::vec3 own = own_length > 0.0f ? face_normal[f] / own_length : glm::vec3(0.0f);
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t v = mesh.indices[3 * f + k];
            glm::vec3 n(0.0f);
            if (own_length > 0.0f) {
                // Each face by its angle at this corner, so how a side is cut into triangles
                // does not tilt the normal.
                for (std::uint32_t g : faces_at[place[v]]) {
                    const float length = glm::length(face_normal[g]);
                    if (!(length > 0.0f) || glm::dot(face_normal[g] / length, own) < limit - 1e-6f) continue;
                    for (std::size_t j = 0; j < 3; ++j) {
                        if (place[mesh.indices[3 * g + j]] != place[v]) continue;
                        const glm::vec3 p = mesh.positions[mesh.indices[3 * g + j]];
                        const glm::vec3 a = mesh.positions[mesh.indices[3 * g + (j + 1) % 3]] - p;
                        const glm::vec3 b = mesh.positions[mesh.indices[3 * g + (j + 2) % 3]] - p;
                        const float la = glm::length(a), lb = glm::length(b);
                        if (la > 0.0f && lb > 0.0f) n += face_normal[g] / length * std::acos(std::clamp(glm::dot(a, b) / (la * lb), -1.0f, 1.0f));
                        break;
                    }
                }
            }
            const float length = glm::length(n);
            n = length > 0.0f ? n / length : (mesh.normals.size() == mesh.positions.size() ? mesh.normals[v] : glm::vec3(0, 0, 1));
            std::uint32_t index = UINT32_MAX;
            for (std::uint32_t c : copies[v]) {
                if (glm::dot(out.normals[c], n) > 0.99999f) index = c;
            }
            if (index == UINT32_MAX) {
                index = static_cast<std::uint32_t>(out.positions.size());
                out.positions.push_back(mesh.positions[v]);
                out.normals.push_back(n);
                if (uvs) out.uvs.push_back(mesh.uvs[v]);
                if (uvs2) out.uvs2.push_back(mesh.uvs2[v]);
                copies[v].push_back(index);
            }
            out.indices.push_back(index);
        }
    }
    return out;
}

std::shared_ptr<const Mesh> smooth_shaded(const std::shared_ptr<const Mesh>& mesh, float smooth_angle_degrees) {
    struct Cached {
        std::weak_ptr<const Mesh> source;
        std::shared_ptr<const Mesh> shaded;
    };
    static std::mutex lock;
    static std::map<std::pair<const Mesh*, float>, Cached> cache;
    const std::pair<const Mesh*, float> key{mesh.get(), smooth_angle_degrees};
    {
        const std::lock_guard<std::mutex> guard(lock);
        const auto it = cache.find(key);
        if (it != cache.end() && !it->second.source.expired()) return it->second.shaded;
    }
    auto shaded = std::make_shared<const Mesh>(smooth_shaded(*mesh, smooth_angle_degrees));
    const std::lock_guard<std::mutex> guard(lock);
    for (auto it = cache.begin(); it != cache.end();) it = it->second.source.expired() ? cache.erase(it) : std::next(it);
    cache[key] = {mesh, shaded};
    return shaded;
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

Mesh with_auto_smooth_normals(const SharedVertexMesh& geometry, float smooth_angle_degrees, bool by_corner_angle,
                              const std::function<bool(std::uint32_t, std::uint32_t)>& ignore) {
    const std::size_t triangle_count = geometry.indices.size() / 3;
    const std::size_t vertex_count = geometry.positions.size();
    std::vector<glm::vec3> area_normals(triangle_count);  // length = 2 * area
    std::vector<glm::vec3> unit_normals(triangle_count);
    std::vector<float> corner_angles(by_corner_angle ? triangle_count * 3 : 0);
    // Faces around each vertex, as one list cut into runs (first_face[v] .. first_face[v + 1]).
    std::vector<std::uint32_t> first_face(vertex_count + 1, 0);
    for (std::size_t t = 0; t < triangle_count; ++t) {
        const glm::vec3& a = geometry.positions[geometry.indices[3 * t]];
        const glm::vec3& b = geometry.positions[geometry.indices[3 * t + 1]];
        const glm::vec3& c = geometry.positions[geometry.indices[3 * t + 2]];
        area_normals[t] = glm::cross(b - a, c - a);
        const float length = glm::length(area_normals[t]);
        unit_normals[t] = length > 0.0f ? area_normals[t] / length : glm::vec3(0.0f);
        for (int k = 0; k < 3; ++k) ++first_face[geometry.indices[3 * t + static_cast<std::size_t>(k)] + 1];
        if (by_corner_angle) {
            const glm::vec3* corner[3] = {&a, &b, &c};
            for (int k = 0; k < 3; ++k) {
                const glm::vec3 e1 = *corner[(k + 1) % 3] - *corner[k];
                const glm::vec3 e2 = *corner[(k + 2) % 3] - *corner[k];
                const float l = glm::length(e1) * glm::length(e2);
                corner_angles[3 * t + static_cast<std::size_t>(k)] = l > 0.0f ? std::acos(std::clamp(glm::dot(e1, e2) / l, -1.0f, 1.0f)) : 0.0f;
            }
        }
    }
    for (std::size_t v = 0; v < vertex_count; ++v) first_face[v + 1] += first_face[v];
    std::vector<std::uint32_t> faces(first_face[vertex_count]);  // 3 * face + corner
    {
        std::vector<std::uint32_t> fill(first_face.begin(), first_face.end() - 1);
        for (std::size_t i = 0; i < triangle_count * 3; ++i) faces[fill[geometry.indices[i]]++] = static_cast<std::uint32_t>(i);
    }
    // Which faces each vertex leaves out, asked once per face and vertex rather than once per corner.
    std::vector<char> ignored;
    if (ignore) {
        ignored.resize(faces.size());
        for (std::size_t i = 0; i < faces.size(); ++i) ignored[i] = ignore(faces[i] / 3, geometry.indices[faces[i]]) ? 1 : 0;
    }

    const float cos_limit = std::cos(glm::radians(smooth_angle_degrees));
    Mesh mesh;
    // The output vertices made so far for each input vertex, one per distinct normal.
    struct Made {
        std::array<std::int32_t, 3> key;
        std::uint32_t index;
        std::uint32_t next;  // the vertex's previous one, or UINT32_MAX
    };
    std::vector<Made> made;
    made.reserve(vertex_count + vertex_count / 2);
    mesh.positions.reserve(vertex_count + vertex_count / 2);
    mesh.normals.reserve(vertex_count + vertex_count / 2);
    mesh.indices.reserve(geometry.indices.size());
    std::vector<std::uint32_t> last_made(vertex_count, UINT32_MAX);
    // At a vertex with very many faces (the middle of a big fan), corners whose faces share a
    // normal (to the precision that merges vertices) share a smoothed normal: worked out once
    // instead of once per corner, which would take time in the square of the faces.
    constexpr std::uint32_t kManyFaces = 64;
    struct Smoothed {
        std::array<std::int32_t, 3> face;
        glm::vec3 normal;
    };
    std::unordered_map<std::uint32_t, std::vector<Smoothed>> smoothed;
    for (std::size_t t = 0; t < triangle_count; ++t) {
        if (unit_normals[t] == glm::vec3(0.0f)) {
            continue;  // zero-area triangle: nothing to draw
        }
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t v = geometry.indices[3 * t + static_cast<std::size_t>(k)];
            const bool many = first_face[v + 1] - first_face[v] > kManyFaces;
            std::array<std::int32_t, 3> face_key{};
            std::vector<Smoothed>* known = nullptr;
            glm::vec3 normal(0.0f);
            bool found = false;
            if (many) {
                face_key = normal_key(unit_normals[t]);
                known = &smoothed[v];
                for (const Smoothed& s : *known) {
                    if (s.face == face_key) {
                        normal = s.normal;
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                for (std::uint32_t i = first_face[v]; i < first_face[v + 1]; ++i) {
                    const std::uint32_t f = faces[i] / 3;
                    if (glm::dot(unit_normals[t], unit_normals[f]) < cos_limit) continue;
                    if (!ignored.empty() && ignored[i]) continue;
                    normal += by_corner_angle ? unit_normals[f] * corner_angles[faces[i]] : area_normals[f];
                }
                normal = glm::length(normal) > 0.0f ? glm::normalize(normal) : unit_normals[t];
                if (known) known->push_back({face_key, normal});
            }
            const std::array<std::int32_t, 3> key = normal_key(normal);
            std::uint32_t index = UINT32_MAX;
            for (std::uint32_t m = last_made[v]; m != UINT32_MAX; m = made[m].next) {
                if (made[m].key == key) {
                    index = made[m].index;
                    break;
                }
            }
            if (index == UINT32_MAX) {
                index = static_cast<std::uint32_t>(mesh.positions.size());
                made.push_back({key, index, last_made[v]});
                last_made[v] = static_cast<std::uint32_t>(made.size() - 1);
                mesh.positions.push_back(geometry.positions[v]);
                mesh.normals.push_back(normal);
            }
            mesh.indices.push_back(index);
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
    result.uvs2 = mesh.uvs2;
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
    if (!other.uvs2.empty() && (mesh.positions.empty() || mesh.uvs2.size() == mesh.positions.size())) {
        mesh.uvs2.insert(mesh.uvs2.end(), other.uvs2.begin(), other.uvs2.end());
    } else {
        mesh.uvs2.clear();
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
    // Closed: every edge is used by exactly two triangles. Sorted, the uses of one edge sit together.
    std::vector<std::uint64_t> edges;
    edges.reserve(geometry.indices.size());
    for (std::size_t t = 0; t + 2 < geometry.indices.size(); t += 3) {
        for (int k = 0; k < 3; ++k) {
            std::uint64_t a = geometry.indices[t + static_cast<std::size_t>(k)];
            std::uint64_t b = geometry.indices[t + static_cast<std::size_t>((k + 1) % 3)];
            if (a > b) std::swap(a, b);
            edges.push_back((a << 32) | b);
        }
    }
    std::sort(edges.begin(), edges.end());
    for (std::size_t i = 0; i < edges.size();) {
        std::size_t j = i + 1;
        while (j < edges.size() && edges[j] == edges[i]) ++j;
        if (j - i != 2) return false;
        i = j;
    }
    return true;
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
    if (count == 1) return mesh;
    // Each copy written once into storage sized up front (as append would join them, texture
    // coordinates survive only when every vertex has one).
    const std::size_t n = static_cast<std::size_t>(count);
    const auto vertices = static_cast<std::uint32_t>(mesh.positions.size());
    if (static_cast<std::uint64_t>(vertices) * n > 0xffffffffull) {
        throw std::invalid_argument("array result has too many vertices");
    }
    const bool keep_uvs = !mesh.uvs.empty() && mesh.uvs.size() == mesh.positions.size();
    const bool keep_uvs2 = !mesh.uvs2.empty() && mesh.uvs2.size() == mesh.positions.size();
    Mesh result;
    result.positions.resize(mesh.positions.size() * n);
    result.normals.reserve(mesh.normals.size() * n);
    result.indices.resize(mesh.indices.size() * n);
    if (keep_uvs) result.uvs.reserve(mesh.uvs.size() * n);
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3 shift = offset * static_cast<float>(i);
        glm::vec3* out = result.positions.data() + i * mesh.positions.size();
        for (std::size_t v = 0; v < mesh.positions.size(); ++v) out[v] = mesh.positions[v] + shift;
        result.normals.insert(result.normals.end(), mesh.normals.begin(), mesh.normals.end());
        if (keep_uvs) result.uvs.insert(result.uvs.end(), mesh.uvs.begin(), mesh.uvs.end());
        if (keep_uvs2) result.uvs2.insert(result.uvs2.end(), mesh.uvs2.begin(), mesh.uvs2.end());
        const std::uint32_t base = vertices * static_cast<std::uint32_t>(i);
        std::uint32_t* idx = result.indices.data() + i * mesh.indices.size();
        for (std::size_t k = 0; k < mesh.indices.size(); ++k) idx[k] = mesh.indices[k] + base;
    }
    return result;
}

Mesh keep_above(const Mesh& mesh, const std::vector<float>& distance) {
    const bool uvs = mesh.uvs.size() == mesh.positions.size() && !mesh.uvs.empty();
    const bool uvs2 = mesh.uvs2.size() == mesh.positions.size() && !mesh.uvs2.empty();
    const bool normals = mesh.normals.size() == mesh.positions.size();
    Mesh out;
    std::vector<std::uint32_t> kept(mesh.positions.size(), UINT32_MAX);
    auto keep = [&](std::uint32_t v) {
        if (kept[v] == UINT32_MAX) {
            kept[v] = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(mesh.positions[v]);
            if (normals) out.normals.push_back(mesh.normals[v]);
            if (uvs) out.uvs.push_back(mesh.uvs[v]);
            if (uvs2) out.uvs2.push_back(mesh.uvs2[v]);
        }
        return kept[v];
    };
    std::unordered_map<std::uint64_t, std::uint32_t> cut;  // edge -> its new corner
    auto cross = [&](std::uint32_t a, std::uint32_t b) {
        const std::uint64_t key = (static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
        const auto found = cut.find(key);
        if (found != cut.end()) return found->second;
        const std::uint32_t lo = std::min(a, b), hi = std::max(a, b);  // the same point from both sides
        const float t = distance[lo] / (distance[lo] - distance[hi]);
        const std::uint32_t at = static_cast<std::uint32_t>(out.positions.size());
        out.positions.push_back(glm::mix(mesh.positions[lo], mesh.positions[hi], t));
        if (normals) {
            const glm::vec3 n = glm::mix(mesh.normals[lo], mesh.normals[hi], t);
            out.normals.push_back(glm::length(n) > 0.0f ? glm::normalize(n) : mesh.normals[lo]);
        }
        if (uvs) out.uvs.push_back(glm::mix(mesh.uvs[lo], mesh.uvs[hi], t));
        if (uvs2) out.uvs2.push_back(glm::mix(mesh.uvs2[lo], mesh.uvs2[hi], t));
        cut.emplace(key, at);
        return at;
    };
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t v[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const bool above[3] = {distance[v[0]] >= 0.0f, distance[v[1]] >= 0.0f, distance[v[2]] >= 0.0f};
        const int count = above[0] + above[1] + above[2];
        if (count == 0) continue;
        if (count == 3) {
            out.indices.insert(out.indices.end(), {keep(v[0]), keep(v[1]), keep(v[2])});
            continue;
        }
        // Turn the corners so that the odd one out comes first.
        int odd = 0;
        for (int k = 0; k < 3; ++k) {
            if ((count == 1) == above[k]) odd = k;
        }
        const std::uint32_t a = v[odd], b = v[(odd + 1) % 3], c = v[(odd + 2) % 3];
        const std::uint32_t ab = cross(a, b), ca = cross(c, a);
        if (count == 1) {
            out.indices.insert(out.indices.end(), {keep(a), ab, ca});
        } else {
            const std::uint32_t kb = keep(b), kc = keep(c);
            out.indices.insert(out.indices.end(), {ab, kb, kc, ab, kc, ca});
        }
    }
    return out;
}

std::size_t merge_close(Mesh& mesh, float distance) {
    const std::size_t n = mesh.positions.size();
    if (n == 0 || !(distance > 0.0f)) return 0;
    const bool uvs = mesh.uvs.size() == n;
    const bool uvs2 = mesh.uvs2.size() == n;
    const bool normals = mesh.normals.size() == n;
    const float cell = distance;
    auto cell_of = [&](const glm::vec3& p) {
        return glm::ivec3(static_cast<int>(std::floor(p.x / cell)), static_cast<int>(std::floor(p.y / cell)), static_cast<int>(std::floor(p.z / cell)));
    };
    auto hash = [](const glm::ivec3& c) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x)) * 73856093ull) ^
               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.y)) * 19349663ull << 16) ^
               (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.z)) * 83492791ull << 32);
    };
    std::unordered_multimap<std::uint64_t, std::uint32_t> grid;
    grid.reserve(n);
    std::vector<std::uint32_t> into(n);
    std::vector<glm::vec3> normal_sum = normals ? mesh.normals : std::vector<glm::vec3>();
    std::size_t joined = 0;
    for (std::uint32_t v = 0; v < n; ++v) {
        into[v] = v;
        const glm::vec3& p = mesh.positions[v];
        const glm::ivec3 c = cell_of(p);
        std::uint32_t best = UINT32_MAX;
        for (int dx = -1; dx <= 1 && best == UINT32_MAX; ++dx) {
            for (int dy = -1; dy <= 1 && best == UINT32_MAX; ++dy) {
                for (int dz = -1; dz <= 1 && best == UINT32_MAX; ++dz) {
                    const auto range = grid.equal_range(hash(c + glm::ivec3(dx, dy, dz)));
                    for (auto it = range.first; it != range.second; ++it) {
                        const std::uint32_t w = it->second;
                        if (glm::length(mesh.positions[w] - p) > distance) continue;
                        if (uvs && glm::length(mesh.uvs[w] - mesh.uvs[v]) > 1e-5f) continue;
                        if (uvs2 && glm::length(mesh.uvs2[w] - mesh.uvs2[v]) > 1e-5f) continue;
                        if (normals && glm::dot(mesh.normals[w], mesh.normals[v]) < 0.5f) continue;
                        best = w;
                        break;
                    }
                }
            }
        }
        if (best == UINT32_MAX) {
            grid.emplace(hash(c), v);
        } else {
            into[v] = best;
            if (normals) normal_sum[best] += mesh.normals[v];
            ++joined;
        }
    }
    if (joined == 0) return 0;
    Mesh out;
    std::vector<std::uint32_t> renumber(n, UINT32_MAX);
    for (std::uint32_t v = 0; v < n; ++v) {
        if (into[v] != v) continue;
        renumber[v] = static_cast<std::uint32_t>(out.positions.size());
        out.positions.push_back(mesh.positions[v]);
        if (normals) {
            const float length = glm::length(normal_sum[v]);
            out.normals.push_back(length > 0.0f ? normal_sum[v] / length : mesh.normals[v]);
        }
        if (uvs) out.uvs.push_back(mesh.uvs[v]);
        if (uvs2) out.uvs2.push_back(mesh.uvs2[v]);
    }
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::uint32_t a = renumber[into[mesh.indices[t]]], b = renumber[into[mesh.indices[t + 1]]], c = renumber[into[mesh.indices[t + 2]]];
        if (a == b || b == c || c == a) continue;
        out.indices.insert(out.indices.end(), {a, b, c});
    }
    mesh = std::move(out);
    return joined;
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

std::vector<std::array<std::size_t, 3>> triangulate_loops(const std::vector<std::vector<glm::dvec3>>& loops) {
    std::vector<std::array<std::size_t, 3>> out;
    std::vector<std::size_t> first(loops.size());
    std::size_t total = 0;
    for (std::size_t l = 0; l < loops.size(); ++l) {
        first[l] = total;
        total += loops[l].size();
    }
    // The plane: the loop that encloses the most (Newell's normal), as holes run against it.
    glm::dvec3 normal(0.0);
    for (const auto& loop : loops) {
        glm::dvec3 n(0.0);
        for (std::size_t i = 0; i < loop.size(); ++i) n += glm::cross(loop[i], loop[(i + 1) % loop.size()]);
        if (glm::length(n) > glm::length(normal)) normal = n;
    }
    const auto fan = [&]() {
        for (std::size_t l = 0; l < loops.size(); ++l) {
            for (std::size_t i = 1; i + 1 < loops[l].size(); ++i) out.push_back({first[l], first[l] + i, first[l] + i + 1});
        }
        return out;
    };
    if (!(glm::length(normal) > 0.0)) return fan();
    normal = glm::normalize(normal);
    const glm::dvec3 ax = glm::normalize(std::abs(normal.x) < 0.9 ? glm::cross(normal, glm::dvec3(1, 0, 0)) : glm::cross(normal, glm::dvec3(0, 1, 0)));
    const glm::dvec3 ay = glm::cross(normal, ax);
    std::vector<std::vector<manifold::vec2>> flat(loops.size());
    for (std::size_t l = 0; l < loops.size(); ++l) {
        for (const glm::dvec3& p : loops[l]) flat[l].push_back({glm::dot(p, ax), glm::dot(p, ay)});
    }
    const auto area = [](const std::vector<manifold::vec2>& q) {
        double a = 0.0;
        for (std::size_t i = 0; i < q.size(); ++i) a += q[i].x * q[(i + 1) % q.size()].y - q[(i + 1) % q.size()].x * q[i].y;
        return 0.5 * a;
    };
    const auto inside = [](const manifold::vec2& p, const std::vector<manifold::vec2>& q) {
        bool in = false;
        for (std::size_t i = 0, j = q.size() - 1; i < q.size(); j = i++) {
            if ((q[i].y > p.y) != (q[j].y > p.y) && p.x < (q[j].x - q[i].x) * (p.y - q[i].y) / (q[j].y - q[i].y) + q[i].x) in = !in;
        }
        return in;
    };
    manifold::PolygonsIdx polygons;
    for (std::size_t l = 0; l < loops.size(); ++l) {
        // Nesting by the middle of the loop's first edge (a corner can lie on another loop).
        const manifold::vec2 probe = (flat[l][0] + flat[l][1 % flat[l].size()]) * 0.5;
        int depth = 0;
        for (std::size_t o = 0; o < loops.size(); ++o) depth += o != l && inside(probe, flat[o]) ? 1 : 0;
        const bool counter_clockwise = area(flat[l]) > 0.0;
        manifold::SimplePolygonIdx polygon;
        for (std::size_t i = 0; i < flat[l].size(); ++i) polygon.push_back({flat[l][i], static_cast<int>(first[l] + i)});
        if (counter_clockwise != (depth % 2 == 0)) std::reverse(polygon.begin(), polygon.end());
        polygons.push_back(std::move(polygon));
    }
    std::vector<manifold::ivec3> triangles;
    try {
        triangles = manifold::TriangulateIdx(polygons);
    } catch (const std::exception&) {
        return fan();
    }
    if (triangles.empty()) return fan();
    for (const manifold::ivec3& t : triangles) {
        // Wound as the face runs (the normal it was given), not as the 2D fill happened to.
        std::array<std::size_t, 3> tri{static_cast<std::size_t>(t[0]), static_cast<std::size_t>(t[1]), static_cast<std::size_t>(t[2])};
        out.push_back(tri);
    }
    // The 2D fill runs counter-clockwise about `normal`: the face's own direction.
    return out;
}

}  // namespace shapeword::ops
