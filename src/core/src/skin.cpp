#include "shapeword/core/skin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <thread>

#include "shapeword/core/cores.hpp"
#include "shapeword/core/sse.hpp"
#include <unordered_map>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>

namespace shapeword {
namespace {

// Runs body(begin, end) over 0..count, on several cores when there is enough to do.
template <class Body>
void in_parallel(std::size_t count, const Body& body) {
    const unsigned cores = usable_cores();
    // Below about 64k vertices a chunk the work is mostly memory traffic, which more threads do
    // not speed up.
    const std::size_t chunks = std::min<std::size_t>(std::min(cores, 8u), std::max<std::size_t>(1, count / 65536));
    if (chunks <= 1) {
        body(std::size_t{0}, count);
        return;
    }
    std::vector<std::thread> pool;
    const std::size_t step = (count + chunks - 1) / chunks;
    for (std::size_t c = 1; c < chunks; ++c) {
        const std::size_t begin = c * step, end = std::min(count, begin + step);
        if (begin < end) pool.emplace_back([&body, begin, end] { body(begin, end); });
    }
    body(std::size_t{0}, std::min(count, step));
    for (std::thread& t : pool) t.join();
}

// A bone's matrix as a rigid turn and move (a unit dual quaternion: `real` turns, `dual` carries the
// move) after a stretch `stretch` (identity for the usual bones, which only turn and move).
struct DualQuat {
    glm::quat real{1.0f, 0.0f, 0.0f, 0.0f};
    glm::quat dual{0.0f, 0.0f, 0.0f, 0.0f};
    glm::mat3 stretch{1.0f};
    bool stretched = false;
};

DualQuat dual_quat_of(const glm::mat4& m) {
    DualQuat d;
    glm::mat3 a(m);
    // The nearest rotation by Gram-Schmidt; a mirrored matrix keeps its flip in the stretch.
    glm::vec3 x = a[0], y = a[1];
    const float lx = glm::length(x);
    x = lx > 1e-12f ? x / lx : glm::vec3(1.0f, 0.0f, 0.0f);
    y = y - x * glm::dot(x, y);
    const float ly = glm::length(y);
    y = ly > 1e-12f ? y / ly : glm::normalize(glm::cross(x, std::abs(x.z) < 0.9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0)));
    const glm::mat3 r(x, y, glm::cross(x, y));
    d.real = glm::normalize(glm::quat_cast(r));
    const glm::vec3 t(m[3]);
    d.dual = glm::quat(0.0f, t.x, t.y, t.z) * d.real * 0.5f;
    d.stretch = glm::transpose(r) * a;
    const glm::mat3 identity(1.0f);
    for (int c = 0; c < 3 && !d.stretched; ++c) d.stretched = glm::length(d.stretch[c] - identity[c]) > 1e-5f;
    return d;
}

}  // namespace

std::vector<glm::mat4> skin_matrices(const Skin& skin, const glm::mat4& mesh_world, const std::vector<glm::mat4>& bone_worlds) {
    std::vector<glm::mat4> result(skin.bones.size(), glm::mat4(1.0f));
    const glm::mat4 to_mesh = glm::inverse(mesh_world);
    for (std::size_t j = 0; j < result.size() && j < bone_worlds.size() && j < skin.bind_bones.size(); ++j) {
        result[j] = to_mesh * bone_worlds[j] * glm::inverse(skin.bind_bones[j]) * skin.bind_mesh;
    }
    return result;
}

Mesh skinned(const Mesh& base, const SkinWeights& weights, const std::vector<glm::mat4>& matrices, bool dual_quaternion) {
    Mesh result;
    result.indices = base.indices;
    result.uvs = base.uvs;
    result.uvs2 = base.uvs2;
    const std::size_t n = base.positions.size();
    result.positions.resize(n);
    result.normals.resize(base.normals.size());
    const bool normals = base.normals.size() == n;
    const std::size_t bones = matrices.size();
    const std::size_t weighted = std::min(n, std::min(weights.joints.size(), weights.weights.size()));
    for (std::size_t i = weighted; i < n; ++i) {
        result.positions[i] = base.positions[i];
        if (normals) result.normals[i] = base.normals[i];
    }

    if (!dual_quaternion) {
        // Each bone's matrix as four SSE columns; a vertex blends them by its weights (16
        // multiply-adds) and moves its point and normal with the blend.
        struct Columns {
            __m128 c[4];
        };
        std::vector<Columns> columns(bones);
        for (std::size_t j = 0; j < bones; ++j) {
            for (int c = 0; c < 4; ++c) columns[j].c[c] = _mm_setr_ps(matrices[j][c][0], matrices[j][c][1], matrices[j][c][2], 0.0f);
        }
        const auto store3 = [](glm::vec3& out, __m128 v) {
            alignas(16) float f[4];
            _mm_store_ps(f, v);
            out = glm::vec3(f[0], f[1], f[2]);
        };
        in_parallel(weighted, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                const auto& joint = weights.joints[i];
                const glm::vec4& w = weights.weights[i];
                __m128 c0 = _mm_setzero_ps(), c1 = c0, c2 = c0, c3 = c0;
                float total = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    const std::size_t j = joint[static_cast<std::size_t>(k)];
                    if (!(w[k] > 0.0f) || j >= bones) continue;
                    const __m128 wk = _mm_set1_ps(w[k]);
                    const Columns& m = columns[j];
                    c0 = _mm_add_ps(c0, _mm_mul_ps(m.c[0], wk));
                    c1 = _mm_add_ps(c1, _mm_mul_ps(m.c[1], wk));
                    c2 = _mm_add_ps(c2, _mm_mul_ps(m.c[2], wk));
                    c3 = _mm_add_ps(c3, _mm_mul_ps(m.c[3], wk));
                    total += w[k];
                }
                if (total <= 0.0f) {
                    result.positions[i] = base.positions[i];
                    if (normals) result.normals[i] = base.normals[i];
                    continue;
                }
                const glm::vec3& p = base.positions[i];
                const __m128 moved = _mm_add_ps(_mm_add_ps(_mm_mul_ps(c0, _mm_set1_ps(p.x)), _mm_mul_ps(c1, _mm_set1_ps(p.y))),
                                                _mm_add_ps(_mm_mul_ps(c2, _mm_set1_ps(p.z)), c3));
                store3(result.positions[i], moved);
                if (normals) {
                    // Bones are turned, not stretched, so the blended matrix itself turns normals well.
                    const glm::vec3& nv = base.normals[i];
                    const __m128 turned = _mm_add_ps(_mm_add_ps(_mm_mul_ps(c0, _mm_set1_ps(nv.x)), _mm_mul_ps(c1, _mm_set1_ps(nv.y))),
                                                     _mm_mul_ps(c2, _mm_set1_ps(nv.z)));
                    const __m128 squared = _mm_mul_ps(turned, turned);
                    alignas(16) float f[4];
                    _mm_store_ps(f, squared);
                    const float length2 = f[0] + f[1] + f[2];
                    if (length2 > 1e-24f) {
                        store3(result.normals[i], _mm_mul_ps(turned, _mm_set1_ps(1.0f / std::sqrt(length2))));
                    } else {
                        result.normals[i] = nv;
                    }
                }
            }
        });
        return result;
    }

    std::vector<DualQuat> dq(bones);
    bool any_stretch = false;
    for (std::size_t j = 0; j < bones; ++j) {
        dq[j] = dual_quat_of(matrices[j]);
        any_stretch = any_stretch || dq[j].stretched;
    }
    in_parallel(weighted, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const auto& joint = weights.joints[i];
            const glm::vec4& w = weights.weights[i];
            // Blend in the hemisphere of the strongest bone, so turns past 180 degrees apart do not
            // cancel out.
            int strongest = -1;
            for (int k = 0; k < 4; ++k) {
                if (w[k] > 0.0f && joint[static_cast<std::size_t>(k)] < bones && (strongest < 0 || w[k] > w[strongest])) strongest = k;
            }
            if (strongest < 0) {
                result.positions[i] = base.positions[i];
                if (normals) result.normals[i] = base.normals[i];
                continue;
            }
            const glm::quat& pivot = dq[joint[static_cast<std::size_t>(strongest)]].real;
            glm::quat real(0.0f, 0.0f, 0.0f, 0.0f), dual(0.0f, 0.0f, 0.0f, 0.0f);
            glm::mat3 stretch(0.0f);
            float total = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const std::size_t j = joint[static_cast<std::size_t>(k)];
                if (w[k] <= 0.0f || j >= bones) continue;
                const float s = glm::dot(dq[j].real, pivot) < 0.0f ? -w[k] : w[k];
                real = real + dq[j].real * s;
                dual = dual + dq[j].dual * s;
                if (any_stretch) stretch += dq[j].stretch * w[k];
                total += w[k];
            }
            const float length = glm::length(real);
            if (length < 1e-12f) {
                result.positions[i] = base.positions[i];
                if (normals) result.normals[i] = base.normals[i];
                continue;
            }
            real = real * (1.0f / length);
            dual = dual * (1.0f / length);
            // The move: 2 * dual * conjugate(real), minus its part along the turn (which the
            // normalization of a blend leaves in).
            const glm::quat moved = dual * glm::conjugate(real) * 2.0f;
            const glm::vec3 t(moved.x, moved.y, moved.z);
            glm::vec3 p = base.positions[i];
            if (any_stretch) p = (stretch / total) * p;
            result.positions[i] = real * p + t;
            if (normals) {
                glm::vec3 nv = base.normals[i];
                if (any_stretch) nv = glm::transpose(glm::inverse(stretch / total)) * nv;
                const glm::vec3 turned = real * nv;
                const float l = glm::length(turned);
                result.normals[i] = l > 1e-12f ? turned / l : base.normals[i];
            }
        }
    });
    return result;
}

SkinWeights smoothed_weights(const SkinWeights& weights, const Mesh& mesh, int rounds) {
    SkinWeights result = weights;
    const std::size_t n = std::min(mesh.positions.size(), std::min(weights.joints.size(), weights.weights.size()));
    if (rounds <= 0 || n == 0) return result;
    // Vertices at one place are one point of the surface.
    struct Key {
        float x, y, z;
        bool operator==(const Key& o) const { return x == o.x && y == o.y && z == o.z; }
    };
    struct Hash {
        std::size_t operator()(const Key& k) const {
            const auto bits = [](float f) {
                std::uint32_t u;
                std::memcpy(&u, &f, sizeof u);
                return static_cast<std::size_t>(u);
            };
            return bits(k.x) * 73856093u ^ bits(k.y) * 19349663u ^ bits(k.z) * 83492791u;
        }
    };
    std::unordered_map<Key, std::uint32_t, Hash> ids;
    ids.reserve(n);
    std::vector<std::uint32_t> point(n);
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3& p = mesh.positions[i];
        point[i] = ids.emplace(Key{p.x + 0.0f, p.y + 0.0f, p.z + 0.0f}, static_cast<std::uint32_t>(ids.size())).first->second;
    }
    const std::size_t m = ids.size();
    // Neighbours along the triangles' edges, each once.
    std::vector<std::vector<std::uint32_t>> next(m);
    for (std::size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = mesh.indices[t + static_cast<std::size_t>(e)], b = mesh.indices[t + static_cast<std::size_t>((e + 1) % 3)];
            if (a >= n || b >= n || point[a] == point[b]) continue;
            next[point[a]].push_back(point[b]);
            next[point[b]].push_back(point[a]);
        }
    }
    for (auto& list : next) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    // Each point's weights, as up to four (bone, weight) pairs.
    struct Share {
        std::uint16_t bone[4]{0, 0, 0, 0};
        float weight[4]{0, 0, 0, 0};
    };
    std::vector<Share> now(m);
    std::vector<bool> seen(m, false);
    for (std::size_t i = 0; i < n; ++i) {
        if (seen[point[i]]) continue;
        seen[point[i]] = true;
        Share& s = now[point[i]];
        for (int k = 0; k < 4; ++k) {
            s.bone[k] = weights.joints[i][static_cast<std::size_t>(k)];
            s.weight[k] = std::max(weights.weights[i][k], 0.0f);
        }
    }
    std::vector<Share> after(m);
    for (int round = 0; round < std::min(rounds, 20); ++round) {
        in_parallel(m, [&](std::size_t begin, std::size_t end) {
            std::vector<std::pair<std::uint16_t, float>> sum;
            for (std::size_t v = begin; v < end; ++v) {
                sum.clear();
                const auto add = [&](const Share& s, float scale) {
                    for (int k = 0; k < 4; ++k) {
                        if (s.weight[k] <= 0.0f) continue;
                        bool found = false;
                        for (auto& [bone, w] : sum) {
                            if (bone == s.bone[k]) {
                                w += s.weight[k] * scale;
                                found = true;
                                break;
                            }
                        }
                        if (!found) sum.emplace_back(s.bone[k], s.weight[k] * scale);
                    }
                };
                // Half its own, half its neighbours' average, as Blender's Smooth with factor 0.5.
                const std::vector<std::uint32_t>& around = next[v];
                if (around.empty()) {
                    after[v] = now[v];
                    continue;
                }
                add(now[v], 0.5f);
                const float each = 0.5f / static_cast<float>(around.size());
                for (const std::uint32_t u : around) add(now[u], each);
                std::sort(sum.begin(), sum.end(), [](const auto& a, const auto& b) { return a.second > b.second || (a.second == b.second && a.first < b.first); });
                Share s;
                float total = 0.0f;
                for (std::size_t k = 0; k < 4 && k < sum.size(); ++k) total += sum[k].second;
                for (std::size_t k = 0; k < 4 && k < sum.size(); ++k) {
                    s.bone[k] = sum[k].first;
                    s.weight[k] = total > 0.0f ? sum[k].second / total : 0.0f;
                }
                after[v] = s;
            }
        });
        now.swap(after);
    }
    for (std::size_t i = 0; i < n; ++i) {
        const Share& s = now[point[i]];
        for (int k = 0; k < 4; ++k) {
            result.joints[i][static_cast<std::size_t>(k)] = s.bone[k];
            result.weights[i][k] = s.weight[k];
        }
    }
    return result;
}

}  // namespace shapeword
